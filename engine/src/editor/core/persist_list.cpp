#include "conjure/editor/persist_list.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/prefab_follow.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/reflection_path.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace conjure::editor {

    namespace {
        constexpr std::string_view REASON_ENTITY_DESTROYED = "ENTITY_DESTROYED";
        constexpr std::string_view REASON_COMPONENT_REMOVED = "COMPONENT_REMOVED";
        constexpr std::string_view REASON_PATH_NOT_FOUND = "PATH_NOT_FOUND";
        constexpr std::string_view REASON_REFERENCE_NOT_PERSISTED = "REFERENCE_NOT_PERSISTED";
        constexpr std::string_view REASON_RESTORE_FAILED = "RESTORE_FAILED";
        constexpr usize NOT_COVERED = std::numeric_limits<usize>::max();

        // Capture appends each root followed by its entire subtree.
        [[nodiscard]] scene::scene_id captured_level(const scene::scene_snapshot &snapshot, u32 entry) {
            const auto &roots = snapshot.rootEntries;
            const auto end = std::upper_bound(roots.begin(), roots.end(), entry);
            if (end == roots.begin()) {
                return {};
            }
            const usize slot = static_cast<usize>(end - roots.begin() - 1);
            return slot < snapshot.rootOwners.size() ? snapshot.rootOwners[slot] : scene::scene_id();
        }

        /*-------------------------------------------------------------------*/
        // Pins

        constexpr std::string_view SCRIPT_PREFIX = "/scripts/";

        [[nodiscard]] std::optional<u32> script_place(const persist_entry &entry) noexcept {
            if (entry.scope != persist_scope::FIELD || entry.component != "conjure.scripting.script_component" ||
              !entry.pointer.starts_with(SCRIPT_PREFIX)) {
                return std::nullopt;
            }
            const auto place = std::string_view(entry.pointer).substr(SCRIPT_PREFIX.size());
            const auto number = place.substr(0, place.find('/'));
            u32 index = 0;
            const auto end = number.data() + number.size();
            const auto read = std::from_chars(number.data(), end, index);
            return read.ec == std::errc{} && read.ptr == end ? std::optional<u32>(index) : std::nullopt;
        }

        void change_place(persist_entry &entry, u32 index) {
            const auto next = std::to_string(index);
            const auto start = SCRIPT_PREFIX.size();
            entry.pointer.replace(start, entry.pointer.find('/', start) - start, next);
            const auto bracket = entry.path.find('[');
            if (bracket != std::string::npos) {
                entry.path.replace(bracket + 1, entry.path.find(']', bracket) - bracket - 1, next);
            }
        }

        /// <summary>
        /// True when 'pointer' is 'prefix' or lies below it ("/position/0" below "/position").
        /// </summary>
        [[nodiscard]] bool pointer_within(std::string_view pointer, std::string_view prefix) noexcept {
            if (prefix.empty()) {
                return true;
            }
            if (!pointer.starts_with(prefix)) {
                return false;
            }
            return pointer.size() == prefix.size() || pointer[prefix.size()] == '/';
        }

        /// <summary>
        /// True when 'ancestor' is a strict ancestor of 'entity' in the live tree.
        /// </summary>
        [[nodiscard]] bool is_below(const scene::scene &scene, ecs::entity entity, ecs::entity ancestor) noexcept {
            ecs::entity current = scene.tree().parent_of(entity);
            for (u32 depth = 0; !current.is_null() && depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                if (current == ancestor) {
                    return true;
                }
                current = scene.tree().parent_of(current);
            }
            return false;
        }

        /// <summary>
        /// True when the pin 'wide' already keeps what 'narrow' asks for.
        /// </summary>
        [[nodiscard]] bool covers(const scene::scene &scene, const persist_entry &wide, const persist_entry &narrow) {
            if (wide.entity != narrow.entity) {
                if (wide.scope != persist_scope::ENTITY || !wide.children) {
                    return false;
                }
                const ecs::entity root = scene.find_guid(wide.entity);
                const ecs::entity inside = scene.find_guid(narrow.entity);
                return !root.is_null() && !inside.is_null() && is_below(scene, inside, root);
            }
            if (wide.scope == persist_scope::ENTITY && narrow.scope == persist_scope::ENTITY) {
                // An entity pin without children does not keep what a children pin of the same entity keeps.
                return wide.children || !narrow.children;
            }
            // Otherwise the narrow pin is a place of the entity: its component and, for FIELD, its pointer.
            const std::string_view component = narrow.scope == persist_scope::ENTITY ? std::string_view() :
              std::string_view(narrow.component);
            const std::string_view pointer = narrow.scope == persist_scope::FIELD ? std::string_view(narrow.pointer) :
              std::string_view();
            return persist_covers(wide, narrow.entity, component, pointer);
        }

        /// <summary>
        /// A FIELD path in its stored spelling: the registered component name, then the field segments.
        /// </summary>
        [[nodiscard]] std::string stored_path(const support::resolved_path &resolved) {
            std::string text = resolved.typeName;
            for (const path_segment &segment : resolved.path.fields()) {
                text += '.';
                text += segment.name;
                if (segment.index.has_value()) {
                    text += std::format("[{}]", *segment.index);
                }
            }
            return text;
        }

        /// <summary>
        /// What a pin names, resolved: its scope, the component and, for FIELD, the path and pointer.
        /// </summary>
        struct pin_target {
            persist_scope scope = persist_scope::ENTITY;
            ecs::component_id component = {};
            std::string componentName = "";
            std::string path = "";
            std::string pointer = "";
        };

        [[nodiscard]] core::result<pin_target> resolve_target(
          editor_context &context,
          std::string_view componentText,
          std::string_view pathText
        ) {
            pin_target target = {};
            if (componentText.empty() && pathText.empty()) {
                return target;
            }
            const ecs::component_registry &registry = context.components();
            if (!pathText.empty()) {
                CONJURE_TRY_ASSIGN(const support::resolved_path resolved, support::resolve_path(context, pathText));
                target.component = resolved.component;
                if (!componentText.empty()) {
                    CONJURE_TRY_ASSIGN(
                      const ecs::component_id named,
                      access::resolve_component_type(registry, componentText)
                    );
                    if (!(named == resolved.component)) {
                        return support::invalid_args(std::format(
                          "args.component: '{}' is not the component args.path names ('{}')",
                          componentText,
                          resolved.typeName
                        ));
                    }
                }
                if (resolved.reference.is_whole_component()) {
                    target.scope = persist_scope::COMPONENT;
                } else {
                    target.scope = persist_scope::FIELD;
                    target.path = stored_path(resolved);
                    target.pointer = resolved.reference.pointer;
                }
            } else {
                CONJURE_TRY_ASSIGN(target.component, access::resolve_component_type(registry, componentText));
                target.scope = persist_scope::COMPONENT;
            }
            target.componentName = access::component_name(registry, target.component);
            return target;
        }

        /// <summary>
        /// INVALID_ARGS for what a COMPONENT or FIELD pin cannot keep: the identity, the parent link and the enabled
        /// flag belong to the entity (an ENTITY pin keeps the last two), the hidden and transient types to nobody.
        /// </summary>
        [[nodiscard]] core::result<void> check_pinnable(const scene::scene &scene, ecs::component_id id) {
            const scene::scene_component_ids &ids = scene.ids();
            const ecs::component_registry &registry = scene.world().registry();
            if (id == ids.guid || id == ids.parent || id == ids.disabled) {
                return support::invalid_args(std::format(
                  "'{}' belongs to the entity: pin the entity (no component, no path) to keep its parent and enabled "
                  "state",
                  access::component_name(registry, id)
                ));
            }
            if (!registry.is_registered(id) || !access::is_editable(registry.info(id))) {
                return support::invalid_args(std::format(
                  "'{}' is not an editable component",
                  access::component_name(registry, id)
                ));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// The JSON read_at() needs to find a stored FIELD inside a component value.
        /// </summary>
        [[nodiscard]] field_ref field_of(const persist_entry &entry) {
            field_ref reference = {};
            reference.pointer = entry.pointer;
            reference.path = entry.path;
            return reference;
        }

        /*-------------------------------------------------------------------*/
        // Capture

        /// <summary>
        /// The play scene at the stop, shared by the reads of one capture.
        /// </summary>
        struct capture_state {
            editor_context *context = nullptr;
            const scene::scene_snapshot *snapshot = nullptr;
            std::unordered_map<u64, usize> order = {};          // entity.to_u64() -> pre-order position
            std::vector<ecs::entity> liveEntities = {};         // every entity of the tree, for the remap table
            ecs::entity_remap liveTable = {};                   // live entity -> archive-local index into liveEntities
            bool liveTableReady = false;
        };

        [[nodiscard]] persist_skip skip_of(const persist_entry &entry, std::string_view reason, std::string message) {
            persist_skip skip = {};
            skip.entity = entry.entity;
            skip.component = entry.component;
            skip.path = entry.path;
            skip.reason = std::string(reason);
            skip.message = std::move(message);
            return skip;
        }

        [[nodiscard]] persist_skip skip_of(const persist_entry &entry, const core::error &failure) {
            return skip_of(entry, to_string(classify_error(failure)), failure.message());
        }

        /// <summary>
        /// Escapes one key for a JSON pointer (RFC 6901).
        /// </summary>
        [[nodiscard]] std::string pointer_token(std::string_view key) {
            std::string token = "";
            for (const char character : key) {
                if (character == '~') {
                    token += "~0";
                } else if (character == '/') {
                    token += "~1";
                } else {
                    token += character;
                }
            }
            return token;
        }

        /// <summary>
        /// Walks the live JSON of a component beside the JSON of a copy whose references the component's own hook
        /// moved into the live table's archive-local form: every integer that became the local form of exactly the
        /// entity it held is an entity reference. Nothing else changes between the two documents, so the walk finds
        /// the references of a form only the serializer knows (the script component's fields).
        /// </summary>
        void collect_moved_references(
          const core::json::value &live,
          const core::json::value &remapped,
          const std::string &pointer,
          const capture_state &state,
          std::vector<persist_reference> &out
        ) {
            if (live.is_object() && remapped.is_object()) {
                for (const core::json::member entry : live.members()) {
                    const core::json::value other = remapped[entry.key];
                    if (other.is_valid()) {
                        const std::string child = pointer + "/" + pointer_token(entry.key);
                        collect_moved_references(entry.item, other, child, state, out);
                    }
                }
                return;
            }
            if (live.is_array() && remapped.is_array()) {
                const usize count = std::min(live.size(), remapped.size());
                for (usize index = 0; index < count; ++index) {
                    const std::string child = std::format("{}/{}", pointer, index);
                    collect_moved_references(live[index], remapped[index], child, state, out);
                }
                return;
            }
            if (!live.is_integer() || !remapped.is_integer()) {
                return;
            }
            const u64 before = live.as_u64();
            const u64 after = remapped.as_u64();
            const ecs::entity local = ecs::entity::from_u64(after);
            if (before == after || !local.is_archive_local()) {
                return;
            }
            const ecs::entity target = state.liveTable.target(local.index);
            if (target.is_null() || target.to_u64() != before) {
                return;
            }
            persist_reference reference = {};
            reference.pointer = pointer;
            reference.guid = state.context->scene().guid_of(target).value_or(core::uuid::null());
            out.push_back(std::move(reference));
        }

        /// <summary>
        /// The entity references of a component whose serializer owns its JSON form: a copy of the component, its
        /// references moved through the component's remapEntities hook into the archive-local form of a table of
        /// every live entity, written and compared with the live JSON.
        /// </summary>
        [[nodiscard]] core::result<std::vector<persist_reference>> serializer_references(
          capture_state &state,
          ecs::entity entity,
          const ecs::component_info &info,
          const core::json::document &live
        ) {
            std::vector<persist_reference> references = {};
            const scene::scene &scene = state.context->scene();
            const void *source = scene.world().get_raw(entity, info.id);
            if (source == nullptr || info.size == 0) {
                return references;
            }
            if (!state.liveTableReady) {
                scene::scene_serializer::collect_hierarchy_order(scene, state.liveEntities);
                state.liveTable = ecs::entity_remap(state.liveEntities);
                state.liveTable.index_targets();
                state.liveTableReady = true;
            }
            // An aligned image of one component, built with the registered copy and destroyed with the registered
            // destructor, as an archive holds it.
            std::vector<std::byte> storage(static_cast<usize>(info.size) + info.alignment, std::byte{0});
            void *aligned = storage.data();
            usize space = storage.size();
            void *image = std::align(info.alignment, info.size, aligned, space);
            if (image == nullptr) {
                return support::internal(std::format("no aligned copy of '{}' could be made", info.name.view()));
            }
            if (info.ops.copy != nullptr) {
                info.ops.copy(image, source, 1);
            } else {
                std::memcpy(image, source, info.size);
            }
            info.serializer.remapEntities(image, state.liveTable);
            core::json::writer out = {};
            const core::result<void> written = ecs::write_component_json(info, image, out);
            if (info.ops.destruct != nullptr) {
                info.ops.destruct(image, 1);
            }
            if (!written.has_value()) {
                return support::internal(written.get_error().message());
            }
            CONJURE_TRY_ASSIGN(const core::json::document remapped, core::json::document::parse(out.finish()));
            collect_moved_references(live.root(), remapped.root(), "", state, references);
            return references;
        }

        [[nodiscard]] core::result<persist_value> capture_value(
          capture_state &state,
          ecs::entity entity,
          ecs::component_id id
        ) {
            const scene::scene &scene = state.context->scene();
            const ecs::component_registry &registry = scene.world().registry();
            const ecs::component_info &info = registry.info(id);
            persist_value value = {};
            value.component = access::component_name(registry, id);
            if (info.is_switchable()) {
                value.enabled = scene.world().is_component_enabled(entity, id);
            }
            CONJURE_TRY_ASSIGN(value.value, access::read_component(scene, entity, id));
            if (info.reflection != nullptr) {
                for (const std::string &pointer : access::entity_field_pointers(info.reflection)) {
                    const core::json::value field = value.value.at_pointer(pointer);
                    if (!field.is_string()) {
                        continue;
                    }
                    persist_reference reference = {};
                    reference.pointer = pointer;
                    reference.guid = core::uuid::parse(field.as_string()).value_or(core::uuid::null());
                    value.references.push_back(std::move(reference));
                }
            } else if (info.serializer.remapEntities != nullptr && !info.is_tag()) {
                CONJURE_TRY_ASSIGN(value.references, serializer_references(state, entity, info, value.value));
                value.retarget = true;
            }
            support::strip_script_runtime_state(value.component, value.value);
            return value;
        }

        /// <summary>
        /// True for the components an ENTITY pin keeps as components: every editable one but the guid (identity),
        /// the parent link (entity.set_parent) and the disabled tag (entity.set_enabled).
        /// </summary>
        [[nodiscard]] bool kept_as_component(const scene::scene &scene, ecs::component_id id) noexcept {
            // The prefab markers stay out with the identity and hierarchy: component.set refuses them (code sweep
            // F087), so a marker play changed keeps its snapshot value instead of failing the whole pin.
            const scene::scene_component_ids &ids = scene.ids();
            return !(id == ids.guid) && !(id == ids.parent) && !(id == ids.disabled) && !(id == ids.prefabInstance) &&
                   !(id == ids.prefabLink);
        }

        [[nodiscard]] core::result<persist_member> capture_member(capture_state &state, ecs::entity entity) {
            scene::scene &scene = state.context->scene();
            persist_member member = {};
            // The play scene is thrown away by the restore, so giving a play-created entity its guid here changes
            // nothing that stays; without one it could not be restored or referred to.
            CONJURE_TRY_ASSIGN(member.guid, entity_ref::guid_of(scene, entity));
            const ecs::entity parent = scene.tree().parent_of(entity);
            if (!parent.is_null()) {
                CONJURE_TRY_ASSIGN(member.parent, entity_ref::guid_of(scene, parent));
            }
            member.index = support::tree_position(scene, entity);
            member.enabled = scene.is_enabled(entity);
            member.inSnapshot = state.snapshot->contains(member.guid);
            // Read first: reading the script component brings its fields up to date from the running instances, and
            // the entity's archive below copies them.
            for (const ecs::component_id id : access::components_of(scene.world(), entity)) {
                if (!kept_as_component(scene, id)) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(persist_value value, capture_value(state, entity, id));
                // A restored entity already holds its other values: only references need writing again.
                if (member.inSnapshot || value.retarget || !value.references.empty()) {
                    member.components.push_back(std::move(value));
                }
            }
            if (!member.inSnapshot) {
                CONJURE_TRY_ASSIGN(member.archive, support::capture_entity(scene, entity));
            }
            return member;
        }

        [[nodiscard]] usize order_of(const capture_state &state, ecs::entity entity) noexcept {
            const auto found = state.order.find(entity.to_u64());
            return found == state.order.end() ? std::numeric_limits<usize>::max() : found->second;
        }

        [[nodiscard]] std::optional<persist_skip> capture_entity_pin(
          capture_state &state,
          const persist_entry &entry,
          persist_captured_entry &out
        ) {
            scene::scene &scene = state.context->scene();
            const ecs::entity root = scene.find_guid(entry.entity);
            if (root.is_null()) {
                return skip_of(entry, REASON_ENTITY_DESTROYED, "the entity was destroyed during play");
            }
            out.order = order_of(state, root);
            std::vector<ecs::entity> entities = {};
            if (entry.children) {
                scene.tree().collect_subtree(root, entities);
            } else {
                entities.push_back(root);
            }
            std::unordered_set<core::uuid> kept = {};
            for (const ecs::entity entity : entities) {
                core::result<persist_member> member = capture_member(state, entity);
                if (!member.has_value()) {
                    return skip_of(entry, member.get_error());
                }
                kept.insert(member.value().guid);
                out.members.push_back(std::move(member).value());
            }
            if (!entry.children) {
                return std::nullopt;
            }
            // The subtree as it is at the stop: what its members had below them before play and lost during play
            // goes, below a member play moved into the subtree as well (the restore gives such a member its snapshot
            // children, and placing it takes them along). What only moved elsewhere is not removed: the restore puts
            // it back in its snapshot place, where a removal takes it along, unless a pin of its own places it first
            // (apply places the entities of every pin before any removal). A member inside a subtree already walked
            // adds nothing: its snapshot descendants were in that walk.
            std::unordered_set<core::uuid> walked = {};
            for (const persist_member &member : out.members) {
                if (!member.inSnapshot || walked.contains(member.guid)) {
                    continue;
                }
                for (const core::uuid &guid : state.snapshot->subtree_guids(member.guid)) {
                    if (!walked.insert(guid).second) {
                        continue;
                    }
                    if (!kept.contains(guid) && scene.find_guid(guid).is_null()) {
                        out.removedDescendants.push_back(guid);
                    }
                }
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<persist_skip> capture_value_pin(
          capture_state &state,
          const persist_entry &entry,
          persist_captured_entry &out
        ) {
            const scene::scene &scene = state.context->scene();
            const ecs::entity entity = scene.find_guid(entry.entity);
            if (entity.is_null()) {
                return skip_of(entry, REASON_ENTITY_DESTROYED, "the entity was destroyed during play");
            }
            out.order = order_of(state, entity);
            const ecs::component_id id = scene.world().registry().find(core::string_id(entry.component));
            if (!id.is_valid() || !scene.world().has_raw(entity, id)) {
                return skip_of(
                  entry,
                  REASON_COMPONENT_REMOVED,
                  std::format("the '{}' component was removed during play", entry.component)
                );
            }
            core::result<persist_value> value = capture_value(state, entity, id);
            if (!value.has_value()) {
                return skip_of(entry, value.get_error());
            }
            if (entry.scope == persist_scope::FIELD) {
                const core::result<core::json::document> field = read_at(value.value().value.root(), field_of(entry));
                if (!field.has_value()) {
                    return skip_of(entry, REASON_PATH_NOT_FOUND, field.get_error().message());
                }
            }
            if (entry.scope == persist_scope::FIELD) {
                value.value().enabled.reset();
                if (const auto index = pinned_script(entry)) {
                    value.value().enabled = value.value().value.root()["scripts"][*index]["enabled"].as_bool(true);
                }
            }
            out.value = std::move(value).value();
            // Capture at the live index. From here on the field and its reference pointers
            // belong to the snapshot, even if its original index is past the current end.
            if (const auto from = script_place(entry); from && entry.playIndex && *from != *entry.playIndex) {
                const auto source = std::format("/scripts/{}", *from);
                const auto destination = std::format("/scripts/{}", *entry.playIndex);
                auto scripts = core::json::document::array();
                for (u32 index = 0; index < *entry.playIndex; ++index) {
                    scripts.push_back(core::json::document::object());
                }
                scripts.push_back(out.value.value.root()["scripts"][*from]);
                out.value.value.set("scripts", scripts);
                std::erase_if(out.value.references, [&](const persist_reference &reference) {
                    return !pointer_within(reference.pointer, source);
                });
                for (auto &reference : out.value.references) {
                    reference.pointer.replace(0, source.size(), destination);
                }
                out.entry = entry.at_start();
            }
            return std::nullopt;
        }

        /// <summary>
        /// The first reference of a value that names an entity the restore will not bring back, or nullopt.
        /// </summary>
        [[nodiscard]] const persist_reference *unresolved_reference(
          const persist_value &value,
          std::string_view within,
          const scene::scene_snapshot &snapshot,
          const std::unordered_set<core::uuid> &restored
        ) {
            for (const persist_reference &reference : value.references) {
                if (!pointer_within(reference.pointer, within)) {
                    continue;
                }
                const bool known = snapshot.contains(reference.guid) || restored.contains(reference.guid);
                if (reference.guid.is_null() || !known) {
                    return &reference;
                }
            }
            return nullptr;
        }

        [[nodiscard]] std::optional<persist_skip> check_references(
          const persist_captured_entry &captured,
          const scene::scene_snapshot &snapshot,
          const std::unordered_set<core::uuid> &restored
        ) {
            const persist_entry &entry = captured.entry;
            const auto refuse = [&entry](std::string_view component, const persist_reference &reference) {
                return skip_of(entry, REASON_REFERENCE_NOT_PERSISTED, std::format(
                  "{}{} names entity {}, which was created during play and is not pinned with ENTITY scope",
                  component,
                  reference.pointer,
                  reference.guid.is_null() ? std::string("without a guid") : reference.guid.to_string()
                ));
            };
            if (entry.scope == persist_scope::ENTITY) {
                for (const persist_member &member : captured.members) {
                    for (const persist_value &value : member.components) {
                        const persist_reference *bad = unresolved_reference(value, "", snapshot, restored);
                        if (bad != nullptr) {
                            return refuse(value.component, *bad);
                        }
                    }
                }
                return std::nullopt;
            }
            const std::string_view within = entry.scope == persist_scope::FIELD ? std::string_view(entry.pointer) : "";
            const persist_reference *bad = unresolved_reference(captured.value, within, snapshot, restored);
            if (bad != nullptr) {
                return refuse(captured.value.component, *bad);
            }
            return std::nullopt;
        }

        [[nodiscard]] u32 scope_rank(persist_scope scope) noexcept {
            switch (scope) {
                case persist_scope::ENTITY:
                    return 0;
                case persist_scope::COMPONENT:
                    return 1;
                case persist_scope::FIELD:
                    return 2;
            }
            return 3;
        }

        void skip_with_covered(
          const persist_captured_entry &captured,
          const persist_skip &skip,
          std::vector<persist_skip> &out
        ) {
            out.push_back(skip);
            for (const persist_entry &covered : captured.covered) {
                std::string message = std::format("kept with {}: {}", skip.entity, skip.message);
                out.push_back(skip_of(covered, skip.reason, std::move(message)));
            }
        }

        /*-------------------------------------------------------------------*/
        // Apply

        /// <summary>
        /// A captured value as it must be written now: the script component's packed entity ids rewritten to the
        /// entities that carry the referenced guids after the restore (NULL_ENTITY when none does).
        /// </summary>
        [[nodiscard]] core::result<core::json::document> current_form(
          const scene::scene &scene,
          const persist_value &value
        ) {
            core::json::document document = value.value;
            if (!value.retarget) {
                return document;
            }
            for (const persist_reference &reference : value.references) {
                const ecs::entity entity =
                  reference.guid.is_null() ? ecs::NULL_ENTITY : scene.find_guid(reference.guid);
                if (!document.set_pointer(reference.pointer, entity.to_u64())) {
                    return support::path_not_found(std::format(
                      "cannot restore the entity reference at '{}'",
                      reference.pointer
                    ));
                }
            }
            return document;
        }

        [[nodiscard]] command_request request_of(std::string_view name, core::json::document args) {
            command_request request = {};
            request.name = std::string(name);
            request.args = std::move(args);
            return request;
        }

        /// <summary>
        /// Adds the entityRefs argument of component.set / component.add for a value whose serializer owns its form:
        /// every reference at or below 'within', its pointer made relative to it, with the guid it names. The command
        /// resolves the guids each time it runs, so the redo of the persist entry writes the ids of the entities the
        /// redo restored, not those of the first apply. A reflected value needs none: its references are guid strings.
        /// </summary>
        void add_entity_refs(const persist_value &value, std::string_view within, core::json::document &args) {
            if (!value.retarget) {
                return;
            }
            core::json::document refs = core::json::document::array();
            for (const persist_reference &reference : value.references) {
                if (!pointer_within(reference.pointer, within)) {
                    continue;
                }
                core::json::document item = core::json::document::object();
                item.set("pointer", std::string_view(reference.pointer).substr(within.size()));
                if (reference.guid.is_null()) {
                    item.set_null("guid");
                } else {
                    item.set("guid", reference.guid.to_string());
                }
                refs.push_back(item);
            }
            if (refs.root().size() > 0) {
                args.set("entityRefs", refs);
            }
        }

        /// <summary>
        /// Writes one whole component when it differs: component.add when the entity lacks it, component.set of the
        /// whole component otherwise.
        /// </summary>
        [[nodiscard]] core::result<void> write_component(
          editor_context &context,
          ecs::entity entity,
          const core::uuid &guid,
          const persist_value &value,
          undo_entry &steps
        ) {
            scene::scene &scene = context.scene();
            const ecs::component_id id = scene.world().registry().find(core::string_id(value.component));
            if (!id.is_valid()) {
                return core::make_error(
                  protocol_error_code::TYPE_NOT_FOUND,
                  std::format("'{}' is no longer registered", value.component)
                );
            }
            CONJURE_TRY_ASSIGN(const core::json::document wanted, current_form(scene, value));
            if (!scene.world().has_raw(entity, id)) {
                core::json::document args = core::json::object({
                  {"entity", guid.to_string()},
                  {"type", std::string_view(value.component)},
                  {"value", wanted},
                });
                if (value.enabled.has_value()) {
                    args.set("enabled", *value.enabled);
                }
                add_entity_refs(value, "", args);
                CONJURE_TRY(context.dispatcher().run_step(request_of("component.add", std::move(args)), steps));
                return core::result<void>::success();
            }
            CONJURE_TRY_ASSIGN(const core::json::document current, access::read_component(scene, entity, id));
            if (value.enabled.has_value() && *value.enabled != scene.world().is_component_enabled(entity, id)) {
                auto change = core::json::object({
                  {"entity", guid.to_string()}, {"type", value.component}, {"enabled", *value.enabled},
                });
                CONJURE_TRY(context.dispatcher().run_step(
                  request_of("component.set_enabled", std::move(change)), steps
                ));
            }
            if (current == wanted) {
                return core::result<void>::success();
            }
            core::json::document args = core::json::object({
              {"entity", guid.to_string()},
              {"path", std::string_view(value.component)},
              {"value", wanted},
            });
            add_entity_refs(value, "", args);
            CONJURE_TRY(context.dispatcher().run_step(request_of("component.set", std::move(args)), steps));
            return core::result<void>::success();
        }

        /// <summary>
        /// Where an entity already under 'parent' (a scene root for NULL_ENTITY) ends up when moved to 'index': the
        /// scene clamps the index to the siblings there are, and play may have left fewer than at the stop. Comparing
        /// with this instead of the stop's index spares a move that would change nothing.
        /// </summary>
        [[nodiscard]] u32 reachable_position(const scene::scene &scene, ecs::entity parent, u32 index) noexcept {
            const usize siblings = parent.is_null() ? scene.roots().size() : scene.tree().children_of(parent).size();
            if (siblings == 0) {
                return 0;
            }
            return static_cast<u32>(std::min<usize>(index, siblings - 1));
        }

        /// <summary>
        /// entity.restore of a member created during play: under its parent of the stop when that exists now, at the
        /// scene root otherwise.
        /// </summary>
        [[nodiscard]] core::result<void> restore_member(
          editor_context &context,
          const persist_member &member,
          undo_entry &steps
        ) {
            core::json::document args = core::json::document::object();
            args.set("archive", member.archive);
            if (!member.parent.is_null() && !context.scene().find_guid(member.parent).is_null()) {
                args.set("parent", member.parent.to_string());
            }
            args.set("index", member.index);
            CONJURE_TRY(context.dispatcher().run_step(request_of("entity.restore", std::move(args)), steps));
            return core::result<void>::success();
        }

        /// <summary>
        /// Puts one member as the stop had it. An entity of the snapshot gets its parent and position (when that
        /// parent exists now; otherwise it keeps the snapshot's), its enabled state and every component it held, added
        /// or removed as play changed them; a restored one only needs its references written again.
        /// </summary>
        [[nodiscard]] core::result<void> apply_member(
          editor_context &context,
          const persist_member &member,
          undo_entry &steps
        ) {
            scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(member.guid);
            if (entity.is_null()) {
                return core::make_error(
                  protocol_error_code::ENTITY_NOT_FOUND,
                  std::format("entity {} does not exist after the restore", member.guid)
                );
            }
            const std::string guid = member.guid.to_string();
            if (!member.inSnapshot) {
                for (const persist_value &value : member.components) {
                    CONJURE_TRY(write_component(context, entity, member.guid, value, steps));
                }
                return core::result<void>::success();
            }

            const ecs::entity parent = member.parent.is_null() ? ecs::NULL_ENTITY : scene.find_guid(member.parent);
            if (member.parent.is_null() || !parent.is_null()) {
                const bool moved = scene.tree().parent_of(entity) != parent;
                if (moved || support::tree_position(scene, entity) != reachable_position(scene, parent, member.index)) {
                    core::json::document args = core::json::object({
                      {"entity", std::string_view(guid)},
                      {"keepWorld", false},
                      {"index", member.index},
                    });
                    if (parent.is_null()) {
                        args.set_null("parent");
                    } else {
                        args.set("parent", member.parent.to_string());
                    }
                    CONJURE_TRY(context.dispatcher().run_step(request_of("entity.set_parent", std::move(args)), steps));
                }
            }
            if (scene.is_enabled(entity) != member.enabled) {
                CONJURE_TRY(context.dispatcher().run_step(
                  request_of("entity.set_enabled", core::json::object({
                    {"entity", std::string_view(guid)},
                    {"enabled", member.enabled},
                  })),
                  steps
                ));
            }
            std::unordered_set<std::string> kept = {};
            for (const persist_value &value : member.components) {
                kept.insert(value.component);
                CONJURE_TRY(write_component(context, entity, member.guid, value, steps));
            }
            const ecs::component_registry &registry = scene.world().registry();
            for (const ecs::component_id id : access::components_of(scene.world(), entity)) {
                const std::string name = access::component_name(registry, id);
                if (!kept_as_component(scene, id) || kept.contains(name)) {
                    continue;
                }
                CONJURE_TRY(context.dispatcher().run_step(
                  request_of("component.remove", core::json::object({
                    {"entity", std::string_view(guid)},
                    {"type", std::string_view(name)},
                  })),
                  steps
                ));
            }
            return core::result<void>::success();
        }

        [[nodiscard]] core::result<void> apply_entity_members(
          editor_context &context,
          const persist_captured_entry &captured,
          undo_entry &steps
        ) {
            for (const persist_member &member : captured.members) {
                CONJURE_TRY(apply_member(context, member, steps));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Destroys what a children pin removes: the snapshot descendants of its members that play destroyed.
        /// </summary>
        [[nodiscard]] core::result<void> remove_descendants(
          editor_context &context,
          const persist_captured_entry &captured,
          undo_entry &steps
        ) {
            for (const core::uuid &guid : captured.removedDescendants) {
                // An ancestor that went first took it along.
                if (context.scene().find_guid(guid).is_null()) {
                    continue;
                }
                CONJURE_TRY(context.dispatcher().run_step(
                  request_of("entity.destroy", core::json::object({{"entity", guid.to_string()}})),
                  steps
                ));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// True when 'pointer' can be written into 'document' by adding its last member alone: every array on its way
        /// holds the element it names, every object on its way holds the member it names but for the last token, and
        /// nothing on its way is a scalar. set_pointer creates each missing member on the way as an object (a list
        /// field the document lacks would come back as an object keyed by the index) and appends an element for an
        /// index one past the end (for a script, an entry without a class).
        /// </summary>
        [[nodiscard]] bool writable_by_members(const core::json::value &document, std::string_view pointer) {
            core::json::value current = document;
            usize start = 0;
            while (start < pointer.size()) {
                const usize end = pointer.find('/', start + 1);
                const std::string_view token =
                  pointer.substr(start + 1, end == std::string_view::npos ? std::string_view::npos : end - start - 1);
                if (current.is_array()) {
                    const char *tokenEnd = token.data() + token.size();
                    usize index = 0;
                    const std::from_chars_result parsed = std::from_chars(token.data(), tokenEnd, index);
                    if (parsed.ec != std::errc() || parsed.ptr != tokenEnd || index >= current.size()) {
                        return false;
                    }
                    current = current[index];
                } else if (current.is_object()) {
                    std::string key = "";
                    for (usize position = 0; position < token.size(); ++position) {
                        if (token[position] == '~' && position + 1 < token.size()) {
                            key += token[position + 1] == '1' ? '/' : '~';
                            ++position;
                        } else {
                            key += token[position];
                        }
                    }
                    const core::json::value child = current[key];
                    if (!child.is_valid()) {
                        // Only a missing last member is added as it is; anything below one would be built of objects.
                        return end == std::string_view::npos;
                    }
                    current = child;
                } else {
                    return false;
                }
                if (end == std::string_view::npos) {
                    break;
                }
                start = end;
            }
            return true;
        }

        [[nodiscard]] core::error missing_place(const persist_entry &entry) {
            return core::make_error(
              protocol_error_code::PATH_NOT_FOUND,
              std::format(
                "'{}' has no place in the '{}' component the restore brought back",
                entry.path,
                entry.component
              )
            );
        }

        /// <summary>
        /// Applies a FIELD pin whose path the restored component does not hold. A script field left at its class
        /// default while editing is absent from the edit form, which a running script fills with every field of its
        /// class, and component.set writes only a path the component holds: the field goes into the restored
        /// component, which is written whole. A path below a member the restored component lacks (an element of a
        /// list or vector field left at its default) has no place there: PATH_NOT_FOUND, and nothing is written. For
        /// a form the serializer owns, entityRefs name every reference of the written value, the restored component's
        /// own (by the guids of the entities they name now) and the field's (by the guids of the stop), so a redo
        /// after the referenced entities came back under new ids still lands.
        /// </summary>
        [[nodiscard]] core::result<void> write_missing_field(
          editor_context &context,
          ecs::entity entity,
          ecs::component_id id,
          const persist_captured_entry &captured,
          core::json::document whole,
          const core::json::document &field,
          undo_entry &steps
        ) {
            const persist_entry &entry = captured.entry;
            std::vector<persist_reference> references = {};
            if (captured.value.retarget) {
                capture_state state = {};
                state.context = &context;
                const ecs::component_info &info = context.scene().world().registry().info(id);
                CONJURE_TRY_ASSIGN(references, serializer_references(state, entity, info, whole));
                std::erase_if(references, [&entry](const persist_reference &reference) {
                    return reference.guid.is_null() || pointer_within(reference.pointer, entry.pointer);
                });
            }
            if (!writable_by_members(whole.root(), entry.pointer) || !whole.set_pointer(entry.pointer, field)) {
                return missing_place(entry);
            }
            core::json::document args = core::json::object({
              {"entity", entry.entity.to_string()},
              {"path", std::string_view(entry.component)},
              {"value", whole},
            });
            if (captured.value.retarget) {
                persist_value written = {};
                written.retarget = true;
                written.references = std::move(references);
                for (const persist_reference &reference : captured.value.references) {
                    if (pointer_within(reference.pointer, entry.pointer)) {
                        written.references.push_back(reference);
                    }
                }
                add_entity_refs(written, "", args);
            }
            CONJURE_TRY(context.dispatcher().run_step(request_of("component.set", std::move(args)), steps));
            return core::result<void>::success();
        }

        /// <summary>
        /// PATH_NOT_FOUND for a FIELD pin below a script entry (/scripts/i/...) when the restored component holds
        /// another class at that index than the one the value was read from (play replaced the script): the fields
        /// of one class are not those of another, even under the same name.
        /// </summary>
        [[nodiscard]] core::result<void> check_same_script(
          const persist_entry &entry,
          const core::json::document &restored,
          const core::json::document &captured
        ) {
            constexpr std::string_view SCRIPTS = "/scripts/";
            const std::string_view pointer = entry.pointer;
            const usize indexEnd = pointer.starts_with(SCRIPTS) ? pointer.find('/', SCRIPTS.size()) : pointer.npos;
            if (indexEnd == std::string_view::npos) {
                // Not below a script entry, or the whole entry, which carries its class along.
                return core::result<void>::success();
            }
            const std::string item = std::string(pointer.substr(0, indexEnd));
            const core::json::value pinnedHash = captured.at_pointer(item + "/hash");
            const core::json::value restoredHash = restored.at_pointer(item + "/hash");
            if (!pinnedHash.is_number() || !restoredHash.is_number() || pinnedHash.as_u64() == restoredHash.as_u64()) {
                return core::result<void>::success();
            }
            return core::make_error(
              protocol_error_code::PATH_NOT_FOUND,
              std::format(
                "'{}' was pinned on a '{}' script, but the restore brought back a '{}' script at that index",
                entry.path,
                captured.at_pointer(item + "/class").as_string(),
                restored.at_pointer(item + "/class").as_string()
              )
            );
        }

        [[nodiscard]] core::result<void> apply_value(
          editor_context &context,
          const persist_captured_entry &captured,
          std::span<const persist_captured_entry> entries,
          std::span<const usize> jointFields,
          undo_entry &steps
        ) {
            scene::scene &scene = context.scene();
            const persist_entry &entry = captured.entry;
            const ecs::entity entity = scene.find_guid(entry.entity);
            if (entity.is_null()) {
                return core::make_error(
                  protocol_error_code::ENTITY_NOT_FOUND,
                  std::format("entity {} does not exist after the restore", entry.entity)
                );
            }
            if (entry.scope == persist_scope::COMPONENT) {
                return write_component(context, entity, entry.entity, captured.value, steps);
            }
            const ecs::component_id id = scene.world().registry().find(core::string_id(entry.component));
            if (!id.is_valid() || !scene.world().has_raw(entity, id)) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  std::format("the entity has no '{}' component after the restore", entry.component)
                );
            }
            CONJURE_TRY_ASSIGN(const core::json::document wanted, current_form(scene, captured.value));
            CONJURE_TRY_ASSIGN(core::json::document current, access::read_component(scene, entity, id));
            CONJURE_TRY(check_same_script(entry, current, wanted));
            if (entry.play_only_script()) {
                return missing_place(entry);
            }
            if (const auto index = pinned_script(entry)) {
                const bool enabled = captured.value.enabled.value_or(true);
                if (current.root()["scripts"][*index]["enabled"].as_bool(true) != enabled) {
                    auto change = core::json::object({
                      {"entity", entry.entity.to_string()}, {"type", entry.component},
                      {"script", *index}, {"enabled", enabled},
                    });
                    CONJURE_TRY(context.dispatcher().run_step(
                      request_of("component.set_enabled", std::move(change)), steps
                    ));
                }
            }
            if (!jointFields.empty()) {
                // Each pin captured the same joint at Stop. Restore only the pinned members,
                // starting a partially pinned vector with the coordinates from the snapshot.
                auto patch = core::json::document::object();
                for (const usize index : jointFields) {
                    const auto field = field_of(entries[index].entry);
                    CONJURE_TRY_ASSIGN(const auto after, read_at(wanted.root(), field));
                    CONJURE_TRY_ASSIGN(const auto before, read_at(current.root(), field));
                    if (field.pointer == "/other") {
                        // Null Other can mean Missing or World. The intent travels with it.
                        if (before != after ||
                          current.root()["toWorld"].as_bool() != wanted.root()["toWorld"].as_bool()) {
                            patch.set("other", after);
                            patch.set("toWorld", wanted.root()["toWorld"]);
                        }
                    } else if (before != after) {
                        const std::string_view path(field.pointer);
                        const auto member = path.substr(1, path.find('/', 1) - 1);
                        if (!patch.root().contains(member)) {
                            patch.set(member, current.root()[member]);
                        }
                        CONJURE_TRY(write_at(patch, field, after.root()));
                    }
                }
                if (patch.root().size() == 0) {
                    return core::result<void>::success();
                }
                auto args = core::json::object({
                  {"entity", entry.entity.to_string()}, {"path", entry.component}, {"value", patch},
                });
                CONJURE_TRY(context.dispatcher().run_step(request_of("component.set", std::move(args)), steps));
                return core::result<void>::success();
            }
            CONJURE_TRY_ASSIGN(const core::json::document field, read_at(wanted.root(), field_of(entry)));
            const core::result<core::json::document> before = read_at(current.root(), field_of(entry));
            if (before.has_value() && before.value() == field) {
                return core::result<void>::success();
            }
            if (!before.has_value()) {
                return write_missing_field(context, entity, id, captured, std::move(current), field, steps);
            }
            core::json::document args = core::json::object({
              {"entity", entry.entity.to_string()},
              {"path", std::string_view(entry.path)},
              {"value", field},
            });
            add_entity_refs(captured.value, entry.pointer, args);
            CONJURE_TRY(context.dispatcher().run_step(request_of("component.set", std::move(args)), steps));
            return core::result<void>::success();
        }

        /// <summary>
        /// True when the pin brings back entities created during play (an ENTITY pin with such members): its failure
        /// takes away entities the values of other pins may name.
        /// </summary>
        [[nodiscard]] bool restores_entities(const persist_captured_entry &captured) noexcept {
            return std::any_of(captured.members.begin(), captured.members.end(), [](const persist_member &member) {
                return !member.inSnapshot;
            });
        }

        /// <summary>
        /// The first reference of a pin's values (only those under its path for a FIELD pin) that names an entity
        /// 'lost' holds, or nullptr.
        /// </summary>
        [[nodiscard]] const persist_reference *lost_reference(
          const persist_captured_entry &captured,
          const std::unordered_set<core::uuid> &lost,
          std::string_view &outComponent
        ) {
            const auto first_in = [&lost](const persist_value &value, std::string_view within) {
                const persist_reference *found = nullptr;
                for (const persist_reference &reference : value.references) {
                    if (pointer_within(reference.pointer, within) && lost.contains(reference.guid)) {
                        found = &reference;
                        break;
                    }
                }
                return found;
            };
            for (const persist_member &member : captured.members) {
                for (const persist_value &value : member.components) {
                    const persist_reference *found = first_in(value, "");
                    if (found != nullptr) {
                        outComponent = value.component;
                        return found;
                    }
                }
            }
            if (captured.entry.scope == persist_scope::ENTITY) {
                return nullptr;
            }
            const std::string_view within =
              captured.entry.scope == persist_scope::FIELD ? std::string_view(captured.entry.pointer) : "";
            outComponent = captured.value.component;
            return first_in(captured.value, within);
        }

        /// <summary>
        /// Marks failed every pin still to apply whose values name an entity created during play that only a failed
        /// pin would have restored (REFERENCE_NOT_PERSISTED), repeated until nothing more drops: a dropped pin can
        /// take its own restored entities away from others, as in capture.
        /// </summary>
        void drop_dependents(
          std::span<const persist_captured_entry> entries,
          std::vector<std::optional<persist_skip>> &failures
        ) {
            bool dropped = true;
            while (dropped) {
                dropped = false;
                std::unordered_set<core::uuid> lost = {};
                for (usize index = 0; index < entries.size(); ++index) {
                    if (!failures[index].has_value()) {
                        continue;
                    }
                    for (const persist_member &member : entries[index].members) {
                        if (!member.inSnapshot) {
                            lost.insert(member.guid);
                        }
                    }
                }
                if (lost.empty()) {
                    return;
                }
                for (usize index = 0; index < entries.size(); ++index) {
                    if (failures[index].has_value()) {
                        continue;
                    }
                    std::string_view component = "";
                    const persist_reference *bad = lost_reference(entries[index], lost, component);
                    if (bad == nullptr) {
                        continue;
                    }
                    failures[index] = skip_of(entries[index].entry, REASON_REFERENCE_NOT_PERSISTED, std::format(
                      "{}{} names entity {}, which was created during play and whose ENTITY pin could not be applied",
                      component,
                      bad->pointer,
                      bad->guid
                    ));
                    dropped = true;
                }
            }
        }

        /// <summary>
        /// The first member of an ENTITY pin that no longer exists, or nullptr.
        /// </summary>
        [[nodiscard]] const persist_member *missing_member(
          const scene::scene &scene,
          const persist_captured_entry &captured
        ) noexcept {
            for (const persist_member &member : captured.members) {
                if (scene.find_guid(member.guid).is_null()) {
                    return &member;
                }
            }
            return nullptr;
        }

        /// <summary>
        /// One pass of apply over the pins not yet failed, appending to 'steps': the play-created entities of every
        /// ENTITY pin first, in hierarchy order (a restored parent then exists before its children, and every entity
        /// before the values that name it); then the entities of every ENTITY pin, placed and written; then what the
        /// children pins remove, once every pin has placed its entities, so an entity another pin keeps has left a
        /// removed descendant by then instead of going with it; then the COMPONENT and FIELD values pin by pin. A pin
        /// whose commands fail is marked failed. When that pin restores entities, when its removal fails, or when a
        /// removal took away an entity it keeps (an entity with no parent of the stop to go to stays at its snapshot
        /// place), the pass stops and answers true: the caller takes every step back and passes again without it,
        /// since values other pins wrote may name its entities and its steps are no longer the last ones. Otherwise
        /// only the pin's own steps are taken back and the pass goes on.
        /// </summary>
        [[nodiscard]] bool apply_pass(
          editor_context &context,
          std::span<const persist_captured_entry> entries,
          std::vector<std::optional<persist_skip>> &failures,
          undo_entry &steps
        ) {
            command_dispatcher &dispatcher = context.dispatcher();
            for (usize index = 0; index < entries.size(); ++index) {
                if (failures[index].has_value()) {
                    continue;
                }
                for (const persist_member &member : entries[index].members) {
                    if (member.inSnapshot) {
                        continue;
                    }
                    const core::result<void> restored = restore_member(context, member, steps);
                    if (!restored.has_value()) {
                        failures[index] = skip_of(entries[index].entry, restored.get_error());
                        return true;
                    }
                }
            }
            // Keep each pin's report and dependency checks, but validate coupled joint fields
            // together. Rebuild these groups after dropping dependents on a retry.
            std::unordered_map<core::uuid, std::vector<usize>> joints = {};
            for (usize index = 0; index < entries.size(); ++index) {
                const auto &pin = entries[index].entry;
                if (!failures[index].has_value() && pin.scope == persist_scope::FIELD &&
                  pin.component == "conjure.physics.joint") {
                    joints[pin.entity].push_back(index);
                }
            }
            // Each pin of one kind all or nothing; true when a failed one restored entities.
            const auto apply_each = [&](bool entityPins) {
                for (usize index = 0; index < entries.size(); ++index) {
                    const persist_captured_entry &one = entries[index];
                    if (failures[index].has_value() || (one.entry.scope == persist_scope::ENTITY) != entityPins) {
                        continue;
                    }
                    std::span<const usize> group = {};
                    if (one.entry.scope == persist_scope::FIELD && one.entry.component == "conjure.physics.joint") {
                        const auto pins = joints.find(one.entry.entity);
                        if (pins != joints.end()) {
                            group = pins->second;
                        }
                        if (!group.empty() && group.front() != index) {
                            continue;
                        }
                    }
                    const usize first = steps.undo.size();
                    const core::result<void> applied =
                      entityPins ? apply_entity_members(context, one, steps) :
                        apply_value(context, one, entries, group, steps);
                    if (applied.has_value()) {
                        continue;
                    }
                    if (group.empty()) {
                        failures[index] = skip_of(one.entry, applied.get_error());
                    }
                    for (const usize member : group) {
                        failures[member] = skip_of(entries[member].entry, applied.get_error());
                    }
                    if (restores_entities(one)) {
                        return true;
                    }
                    dispatcher.rollback_steps(steps, first);
                }
                return false;
            };
            if (apply_each(true)) {
                return true;
            }
            for (usize index = 0; index < entries.size(); ++index) {
                if (failures[index].has_value()) {
                    continue;
                }
                const core::result<void> removed = remove_descendants(context, entries[index], steps);
                if (!removed.has_value()) {
                    failures[index] = skip_of(entries[index].entry, removed.get_error());
                    return true;
                }
            }
            for (usize index = 0; index < entries.size(); ++index) {
                if (failures[index].has_value()) {
                    continue;
                }
                const persist_member *gone = missing_member(context.scene(), entries[index]);
                if (gone != nullptr) {
                    failures[index] = skip_of(
                      entries[index].entry,
                      to_string(protocol_error_code::ENTITY_NOT_FOUND),
                      std::format(
                        "entity {} went with a descendant a children pin removes (it had no parent of the stop)",
                        gone->guid
                      )
                    );
                    return true;
                }
            }
            return apply_each(false);
        }
    }

    /*-----------------------------------------------------------------------*/
    // History spans many generations of an entity. Its first full handle is a session identity.
    // A guid locates a member of one known archive, never a successor on its own.

    struct entity_links {
        struct member {
            core::uuid guid = {};
            ecs::entity identity = {};
        };

        std::vector<member> before = {};
        std::vector<member> after = {};
        // A step that takes entities out of a scene that goes by its text, or puts them back from an archive
        // (support::carry_scene_text): their roots, and what the scene's text said about them when they were last
        // there. The archive holds what the entities show, and this what no entity shows.
        std::vector<core::uuid> textRoots = {};
        std::shared_ptr<carried_scene_text> carried = {};
    };

    namespace {

        /// <summary>
        /// The text kept beside the open scene when the scene goes by it (version 2), and nullptr otherwise.
        /// </summary>
        [[nodiscard]] std::shared_ptr<const scene::scene_text> text_kept(editor_context &context) {
            if (!context.has_scene() || !context.play().is_editing()) {
                return nullptr;
            }
            std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            return kept != nullptr && kept->file.version == scene::NESTED_FORMAT_VERSION ? kept : nullptr;
        }

        // What a record carries of the scene's text, and nullptr without, or once the engine has gone.
        [[nodiscard]] std::shared_ptr<const scene::scene_text> said_by(const entity_links &links) {
            return links.carried != nullptr ? links.carried->said : nullptr;
        }

        [[nodiscard]] std::vector<ecs::entity> text_roots(const scene::scene &scene, const entity_links &links) {
            std::vector<ecs::entity> roots = {};
            for (const core::uuid &guid : links.textRoots) {
                if (const ecs::entity root = scene.find_guid(guid); !root.is_null()) {
                    roots.push_back(root);
                }
            }
            return roots;
        }

    }

    struct link_history {
        std::unordered_map<ecs::entity, ecs::entity> former = {};
        std::unordered_map<ecs::entity, ecs::entity> current = {};
        std::unordered_map<ecs::entity, ecs::entity> active = {};
        std::vector<entity_links::member> snapshot = {};

        [[nodiscard]] static std::shared_ptr<link_history> &of(editor_context &context) {
            return context.undo().mLinks;
        }

        [[nodiscard]] static link_history &acquire(editor_context &context) {
            auto &history = of(context);
            if (history == nullptr) {
                history = std::make_shared<link_history>();
            }
            context.undo().mLinksTrimmed = false;
            return *history;
        }

        [[nodiscard]] ecs::entity identity_of(ecs::entity handle) const {
            const auto found = active.find(handle);
            return found == active.end() ? handle : found->second;
        }

        void publish(const scene::scene &scene, const entity_links::member &member) {
            const auto handle = scene.find_guid(member.guid);
            if (handle.is_null()) {
                return;
            }
            auto [row, inserted] = current.try_emplace(member.identity, member.identity);
            const auto prior = row->second;
            if (scene.contains(prior) && prior != handle) {
                // Its guid was transferred while it was alive. Never redirect the original.
                return;
            }
            if (!inserted) {
                active.erase(prior);
            }
            row->second = handle;
            active[handle] = member.identity;
        }

        [[nodiscard]] ecs::entity replacement(const ecs::world &world, ecs::entity handle) const {
            if (handle.is_null() || world.is_alive(handle)) {
                return ecs::NULL_ENTITY;
            }
            const auto old = former.find(handle);
            if (old == former.end()) {
                return ecs::NULL_ENTITY;
            }
            const auto next = current.find(old->second);
            if (next == current.end() || !world.is_alive(next->second)) {
                return ecs::NULL_ENTITY;
            }
            return next->second;
        }
    };

    namespace {
        [[nodiscard]] ecs::entity read_link(const void *component, u32 offset) noexcept {
            ecs::entity value = {};
            std::memcpy(&value, static_cast<const std::byte *>(component) + offset, sizeof(value));
            return value;
        }

        // A module's serializer can disappear or write an unrelated layout. Trust the built-in
        // joint's reflection hooks only while both its description and its code are the originals.
        [[nodiscard]] bool keeps_link_layout(const ecs::component_info &info) {
            const auto &hooks = info.serializer;
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (info.name == core::string_id("conjure.physics.joint")) {
                const auto standard = ecs::make_default_serializer<physics::joint>();
                return info.reflection == core::reflect::type_info_of<physics::joint>() &&
                  hooks.writeJson == standard.writeJson && hooks.readJson == standard.readJson &&
                  hooks.remapEntities == standard.remapEntities;
            }
#endif
            return hooks.writeJson == nullptr && hooks.readJson == nullptr && hooks.remapEntities == nullptr;
        }

        void keep_archive_links(
          const scene::scene &scene,
          ecs::entity member,
          const core::json::value &row,
          core::json::document &args
        ) {
            const auto components = row["components"];
            const auto &world = scene.world();
            world.mask_of(member).for_each_set([&](ecs::component_id id) {
                const auto &info = world.registry().info(id);
                const auto &ops = info.ops;
                if (info.entityFieldOffsets.empty() || info.is_transient() || id == scene.ids().parent ||
                    info.name == core::string_id("conjure.physics.character_controller") ||
                    ops.constructDefault != nullptr || ops.destruct != nullptr || ops.relocate != nullptr ||
                    ops.copy != nullptr || !world.registry().is_available(id) || !keeps_link_layout(info)) {
                    return;
                }
                const auto paths = access::entity_field_pointers(info.reflection);
                const auto *data = world.get_raw(member, id);
                if (data == nullptr || paths.size() != info.entityFieldOffsets.size()) {
                    return;
                }
                const auto component = components[info.name.view()];
                for (usize index = 0; index < paths.size(); ++index) {
                    const auto value = read_link(data, info.entityFieldOffsets[index]);
                    if (value.is_null()) {
                        continue;
                    }
                    const auto previous = component.at_pointer(paths[index]);
                    if (previous.is_valid() && previous.is_null()) {
                        // A local reference already has an archive index. Keep that mapping intact.
                        const auto saved = core::json::object({
                          {"external", std::format("{}:{}", value.index, value.generation)},
                        });
                        (void) args.replace(previous, saved);
                    }
                }
            });
        }

        template <typename Visit>
        void keep_subtree_links(const scene::scene &scene, ecs::entity root, core::json::document &args, Visit visit) {
            // The archive lists the subtree in the same order. Indexing each row would walk from the start.
            const auto rows = args.at_pointer("/archive/archive/entities");
            auto row = rows.begin();
            scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                visit(member);
                if (row != rows.end()) {
                    keep_archive_links(scene, member, *row, args);
                    ++row;
                }
            });
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        void repair_script_links(
          const link_history &history,
          const ecs::world &world,
          scripting::script_runtime &runtime,
          const scripting::script_component &component
        ) {
            const auto *set = runtime.store().find(component.setHandle);
            if (set == nullptr) {
                return;
            }
            for (usize index = 0; index < set->entries.size(); ++index) {
                const scripting::script_entry_id id = {component.setHandle, static_cast<u8>(index)};
                auto *entry = runtime.store().find_entry(id);
                if (entry == nullptr || (entry->is_live() && !runtime.collect_entry_fields(id).has_value())) {
                    continue;
                }
                const auto *schema = runtime.classes().find(entry->classHash);
                // Defer writes until no iterator or string view into the old document is in use.
                std::vector<std::pair<std::string, core::json::document>> edits = {};
                for (const auto [key, field] : entry->fields.root().members()) {
                    using kind = scripting::script_field_kind;
                    const auto *known = schema == nullptr ? nullptr : schema->find_field(key);
                    if (known != nullptr) {
                        const bool list = known->kind == kind::LIST && known->elementKind == kind::ENTITY;
                        if (field.is_array() ? !list : known->kind != kind::ENTITY) {
                            continue;
                        }
                    } else if (!std::binary_search(entry->entityFields.begin(), entry->entityFields.end(), key)) {
                        continue;
                    }
                    const auto replacement = [&](const core::json::value &value) {
                        return value.is_integer() ? history.replacement(world, ecs::entity::from_u64(value.as_u64())) :
                          ecs::NULL_ENTITY;
                    };
                    if (field.is_array()) {
                        // JSON arrays are linked lists. Walk once to check, once to rebuild only on a hit.
                        if (std::none_of(field.begin(), field.end(), [&](const auto item) {
                                return !replacement(item).is_null();
                            })) {
                            continue;
                        }
                        auto updated = core::json::document::array();
                        for (const auto item : field) {
                            const auto next = replacement(item);
                            if (next.is_null()) {
                                updated.push_back(item);
                            } else {
                                updated.push_back(next.to_u64());
                            }
                        }
                        edits.emplace_back(key, std::move(updated));
                    } else if (const auto next = replacement(field); !next.is_null()) {
                        auto updated = core::json::document();
                        (void) updated.set_pointer("", next.to_u64());
                        edits.emplace_back(key, std::move(updated));
                    }
                }
                for (const auto &[name, value] : edits) {
                    const auto *known = schema == nullptr ? nullptr : schema->find_field(name);
                    if (entry->is_live() && known != nullptr) {
                        const auto applied = runtime.set_field(id, known->hash, value.root());
                        if (!applied.has_value()) {
                            CONJURE_LOG_WARN(LOG_EDITOR, "Restoring a live script link: {}", applied.get_error());
                        }
                    } else {
                        (void) entry->fields.set_pointer("/" + pointer_token(name), value);
                    }
                }
            }
        }
#endif
    }

    void support::keep_replay_links(const scene::scene &scene, ecs::entity root, command_inverse &restore) {
        keep_subtree_links(scene, root, restore.args, [](ecs::entity) {});
    }

    std::shared_ptr<entity_links> support::capture_links(
      editor_context &context,
      std::span<const ecs::entity> roots,
      std::span<command_inverse> archives,
      bool reverting
    ) {
        if (!reverting && context.undo().frozen() && !context.dispatcher().in_batch()) {
            return {};
        }
        const auto &scene = context.scene();
        auto &history = link_history::acquire(context);
        auto links = std::make_shared<entity_links>();
        for (usize index = 0; index < roots.size(); ++index) {
            keep_subtree_links(scene, roots[index], archives[index].args, [&](ecs::entity member) {
                if (const auto guid = scene.guid_of(member)) {
                    const auto identity = history.identity_of(member);
                    history.former.emplace(member, identity);
                    links->before.push_back({*guid, identity});
                }
            });
        }
        return links;
    }

    void support::remember_revert(
      editor_context &context,
      const std::shared_ptr<entity_links> &links,
      ecs::entity root
    ) {
        // Only the root and uniquely matched children retain their guids. A member that was
        // absent before Revert starts a new identity, also used on a later Redo.
        std::unordered_map<core::uuid, ecs::entity> previous = {};
        for (const auto &member : links->before) {
            previous.emplace(member.guid, member.identity);
        }
        const auto &scene = context.scene();
        scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
            if (const auto guid = scene.guid_of(member)) {
                const auto old = previous.find(*guid);
                links->after.push_back({*guid, old == previous.end() ? member : old->second});
            }
        });
        restore_links(context, links, false);
        repair_links(context);
    }

    void support::note_brought(
      editor_context &context,
      std::span<const core::uuid> guids,
      std::span<const ecs::entity> gone,
      std::span<const ecs::entity> created,
      std::shared_ptr<entity_links> *links
    ) {
        if (gone.empty() && (links == nullptr || created.empty())) {
            return;
        }
        auto &history = link_history::acquire(context);
        if (links != nullptr && *links == nullptr) {
            *links = std::make_shared<entity_links>();
        }
        for (usize index = 0; index < gone.size(); ++index) {
            const ecs::entity identity = history.identity_of(gone[index]);
            history.former.emplace(gone[index], identity);
            if (links != nullptr) {
                (*links)->before.push_back({guids[index], identity});
            }
        }
        if (links != nullptr) {
            // An entity that was not there before the step starts a new identity, also used on a later Redo.
            const scene::scene &scene = context.scene();
            for (const ecs::entity made : created) {
                if (const auto guid = scene.guid_of(made)) {
                    (*links)->after.push_back({*guid, made});
                }
            }
        }
    }

    std::shared_ptr<entity_links> support::no_links() {
        return std::make_shared<entity_links>();
    }

    void support::remember_creation(editor_context &context, command_inverse &inverse) {
        if (inverse.links != nullptr || (inverse.name != "entity.destroy" && inverse.name != "entity.destroy_many")) {
            return;
        }
        // Only the members the recorded creation made can be given successors by its replay.
        const auto &scene = context.scene();
        auto links = std::make_shared<entity_links>();
        const auto remember = [&](const core::json::value &value) {
            const auto guid = core::uuid::parse(value.as_string());
            const auto root = guid ? scene.find_guid(*guid) : ecs::NULL_ENTITY;
            if (!root.is_null()) {
                scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                    if (const auto name = scene.guid_of(member)) {
                        links->after.push_back({*name, member});
                    }
                });
            }
        };
        if (inverse.name == "entity.destroy") {
            remember(inverse.args.root()["entity"]);
        } else {
            for (const auto item : inverse.args.root()["entities"]) {
                remember(item);
            }
        }
        inverse.links = std::move(links);
    }

    void support::restore_links(editor_context &context, const std::shared_ptr<entity_links> &links, bool undo) {
        if (links == nullptr) {
            return;
        }
        auto &history = link_history::acquire(context);
        for (const auto &member : undo ? links->before : links->after) {
            history.publish(context.scene(), member);
        }
        // Entities that came back from an archive show the prefabs as they were then. The scene's text holds
        // those versions again (prepare_copies), so all copies follow to today's now, before anything reads them.
        if (said_by(*links) != nullptr && text_kept(context) != nullptr &&
            !text_roots(context.scene(), *links).empty()) {
            const core::result<void> followed = context.prefab_following().follow(context);
            if (!followed.has_value()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "{}", followed.get_error().message());
            }
        }
    }

    void support::carry_scene_text(
      editor_context &context,
      const std::shared_ptr<entity_links> &links,
      std::span<const ecs::entity> roots
    ) {
        const std::shared_ptr<const scene::scene_text> kept = text_kept(context);
        if (links == nullptr || kept == nullptr) {
            return;
        }
        const scene::scene &scene = context.scene();
        links->textRoots.clear();
        for (const ecs::entity root : roots) {
            if (const std::optional<core::uuid> guid = scene.guid_of(root)) {
                links->textRoots.push_back(*guid);
            }
        }
        links->carried = context.prefab_following().carry(scene::said_about(scene, *kept, roots));
    }

    bool support::shows_version(
      editor_context &context,
      const assets::asset_id &prefab,
      const std::shared_ptr<const scene::joined_tree> &tree
    ) {
        const std::shared_ptr<const scene::scene_text> kept = text_kept(context);
        if (kept == nullptr) {
            return true;
        }
        for (const scene::joined_version &version : kept->joinedWith) {
            if (version.prefab == prefab) {
                return version.tree == tree;
            }
        }
        return true;
    }

    bool support::admit_copies(editor_context &context, ecs::entity root) {
        const std::shared_ptr<const scene::scene_text> kept = text_kept(context);
        if (kept == nullptr || !context.scene().contains(root)) {
            return true;
        }
        const scene::scene &scene = context.scene();
        const prefab_follow &following = context.prefab_following();
        std::optional<scene::scene_text> now = {};
        bool same = true;
        scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
            const scene::prefab_instance *marker = scene.world().get<scene::prefab_instance>(member);
            if (marker == nullptr) {
                return;
            }
            const assets::asset_id prefab = marker->prefab.id();
            std::shared_ptr<const scene::joined_tree> tree = following.published(prefab);
            if (tree == nullptr) {
                return;     // a prefab that publishes nothing: its copy shows no version of it
            }
            const scene::scene_text &text = now.has_value() ? *now : *kept;
            for (const scene::joined_version &version : text.joinedWith) {
                if (version.prefab == prefab) {
                    same = same && version.tree == tree;
                    return;
                }
            }
            if (!now.has_value()) {
                now = *kept;
            }
            (void) scene::note_version(*now, prefab, std::move(tree));
        });
        if (now.has_value()) {
            context.keep_scene_text(std::make_shared<const scene::scene_text>(std::move(*now)));
        }
        return same;
    }

    void support::prepare_copies(editor_context &context, const std::shared_ptr<entity_links> &links) {
        if (links == nullptr || links->textRoots.empty()) {
            return;
        }
        const std::shared_ptr<const scene::scene_text> kept = text_kept(context);
        if (kept == nullptr) {
            return;
        }
        // What the record holds was taken with the archive the entities come back from, and stays with it: the
        // step takes them out again as that archive has them.
        const std::shared_ptr<const scene::scene_text> said = said_by(*links);
        if (said == nullptr || !text_roots(context.scene(), *links).empty()) {
            return;
        }
        // They are about to come back. A scene shows one version of each prefab: where its copies show another one
        // than the entities were made from, the scene is led to theirs first, and all follow once they are in.
        if (scene::shows_other_versions(*kept, *said)) {
            const core::result<void> led = context.prefab_following().show(context, *said);
            if (!led.has_value()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "{}", led.get_error().message());
            }
        }
        // The text may be another one by now.
        scene::scene_text now = *context.kept_scene_text();
        scene::say_again(now, *said);
        context.keep_scene_text(std::make_shared<const scene::scene_text>(std::move(now)));
    }

    void support::repair_links(editor_context &context) {
        const auto &history = link_history::of(context);
        if (history == nullptr || history->former.empty() || history->current.empty() || !context.has_scene()) {
            return;
        }
        const auto &scene = context.scene();
        const auto &world = scene.world();
        for (const auto *owner : world.archetypes()) {
            for (const auto id : owner->layout().components) {
                const auto &info = world.registry().info(id);
                if (info.is_transient() || id == scene.ids().parent ||
                    info.name == core::string_id("conjure.physics.character_controller")) {
                    continue;
                }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                auto *runtime = context.scripting();
                if (runtime != nullptr && runtime->world() == &world && id == runtime->script_component_id()) {
                    for (u32 chunk = 0; chunk < owner->chunk_count(); ++chunk) {
                        for (const auto holder : owner->chunk_entities(chunk)) {
                            if (const auto *script = world.get<scripting::script_component>(holder)) {
                                repair_script_links(*history, world, *runtime, *script);
                            }
                        }
                    }
                    continue;
                }
#endif
                if (info.entityFieldOffsets.empty()) {
                    continue;
                }
                for (u32 chunk = 0; chunk < owner->chunk_count(); ++chunk) {
                    for (const auto holder : owner->chunk_entities(chunk)) {
                        const void *component = world.get_raw(holder, id);
                        for (const auto offset : info.entityFieldOffsets) {
                            const auto next = history->replacement(world, read_link(component, offset));
                            if (!next.is_null()) {
                                auto *data = static_cast<std::byte *>(context.world().get_raw(holder, id, true));
                                std::memcpy(data + offset, &next, sizeof(next));
                            }
                        }
                    }
                }
            }
        }
    }

    void support::freeze_links(editor_context &context, bool frozen, bool edited) {
        const auto &scene = context.scene();
        if (!frozen) {
            if (auto &history = link_history::of(context)) {
                for (const auto &member : history->snapshot) {
                    history->publish(scene, member);
                }
                history->snapshot.clear();
            }
            return;
        }
        if (edited) {
            auto &history = link_history::acquire(context);
            for (const auto &root : scene.roots()) {
                scene.tree().for_each_in_subtree(root.entity, [&](ecs::entity member) {
                    if (const auto guid = scene.guid_of(member)) {
                        const auto identity = history.identity_of(member);
                        history.former.emplace(member, identity);
                        history.snapshot.push_back({*guid, identity});
                    }
                });
            }
        } else if (auto &history = link_history::of(context)) {
            // No step can contain the intermediate ids. Refresh current identities only.
            for (const auto &[handle, identity] : history->active) {
                if (const auto guid = scene.guid_of(handle)) {
                    history->snapshot.push_back({*guid, identity});
                }
            }
        }
    }

    usize support::link_bytes(const std::shared_ptr<entity_links> &links) noexcept {
        if (links == nullptr) {
            return 0;
        }
        const usize capacity = links->before.capacity() + links->after.capacity();
        // What the step keeps of the scene's text is in nobody's hands but its own.
        const usize text = links->textRoots.capacity() * sizeof(core::uuid) +
          (links->carried != nullptr ? sizeof(carried_scene_text) + links->carried->bytes : 0);
        return sizeof(entity_links) + sizeof(entity_links::member) * capacity + text;
    }

    usize support::history_bytes(const std::shared_ptr<link_history> &history) noexcept {
        if (history == nullptr) {
            return 0;
        }
        const auto bytes = [](const auto &rows) {
            return rows.size() * (sizeof(ecs::entity) * 2 + sizeof(void *) * 2) + rows.bucket_count() * sizeof(void *);
        };
        return sizeof(link_history) + bytes(history->former) + bytes(history->current) + bytes(history->active) +
          history->snapshot.capacity() * sizeof(entity_links::member);
    }

    // Only on budget pressure or rollback. Rebuild from the surviving operations, including
    // open transactions. A step can name an old handle even if it never replaced an object
    // itself (a script edit or a private subtree archive). Never infer an identity from a guid.
    std::shared_ptr<link_history> undo_stack::retained_links(
      usize first,
      std::span<const command_inverse> inverses,
      std::span<const command_request> replays
    ) const {
        if (mLinks == nullptr || mFrozen || mContext == nullptr || !mContext->has_scene()) {
            return mLinks;
        }
        if (first == mEntries.size() && mTransactions.empty() && inverses.empty() && replays.empty()) {
            return {};
        }
        const auto &source = *mLinks;
        auto kept = std::make_shared<link_history>();
        std::unordered_set<ecs::entity> absent = {};
        const auto retain = [&](ecs::entity identity) {
            const auto current = source.current.find(identity);
            if (current == source.current.end() || !mContext->world().is_alive(current->second)) {
                // The object is gone and can come back. Until then a live field may hold any handle it ever had, as
                // a step taken back or done again writes an older one.
                absent.insert(identity);
                return;
            }
            kept->current.emplace(*current);
            const auto active = source.active.find(current->second);
            if (active != source.active.end() && active->second == identity) {
                kept->active.emplace(*active);
            }
        };
        const auto saved = [&](ecs::entity handle) {
            const auto old = source.former.find(handle);
            if (old != source.former.end()) {
                kept->former.emplace(*old);
                retain(old->second);
            }
        };
        // A coincident number can only retain an existing row. The repair pass still uses
        // reflection, loaded field types and missing-script marks to decide what may be written.
        std::vector<core::json::value> pending = {};
        const auto arguments = [&](const core::json::document &args) {
            if (source.former.empty()) {
                return;
            }
            pending.push_back(args.root());
            while (!pending.empty()) {
                const auto item = pending.back();
                pending.pop_back();
                if (item.is_integer()) {
                    saved(ecs::entity::from_u64(item.as_u64()));
                } else if (item.is_array()) {
                    for (const auto element : item) {
                        pending.push_back(element);
                    }
                } else if (item.is_object()) {
                    for (const auto [key, value] : item.members()) {
                        if (key == "external" && value.is_string()) {
                            const auto text = value.as_string();
                            const auto colon = text.find(':');
                            if (colon != std::string_view::npos) {
                                const auto index = core::str::parse_integer<u32>(text.substr(0, colon));
                                const auto generation = core::str::parse_integer<u32>(text.substr(colon + 1));
                                if (index && generation) {
                                    saved(ecs::entity{*index, *generation});
                                }
                            }
                        }
                        pending.push_back(value);
                    }
                }
            }
        };
        const auto visit = [&](std::span<const command_inverse> undo, std::span<const command_request> redo) {
            for (const auto &part : undo) {
                if (part.links != nullptr) {
                    for (const auto &member : part.links->before) {
                        retain(member.identity);
                    }
                    for (const auto &member : part.links->after) {
                        retain(member.identity);
                    }
                }
                arguments(part.args);
            }
            for (const auto &part : redo) {
                arguments(part.args);
            }
        };
        for (usize index = first; index < mEntries.size(); ++index) {
            visit(mEntries[index]->undo, mEntries[index]->redo);
        }
        for (const auto &transaction : mTransactions) {
            visit(transaction.second.undo, transaction.second.redo);
        }
        visit(inverses, replays);
        if (!absent.empty()) {
            for (const auto &row : source.former) {
                if (absent.contains(row.second)) {
                    kept->former.emplace(row);
                }
            }
        }
        return kept->former.empty() && kept->current.empty() ? nullptr : kept;
    }

    persist_entry persist_entry::at_start() const {
        auto original = *this;
        if (playIndex) {
            change_place(original, *playIndex);
        }
        return original;
    }

    std::optional<u32> pinned_script(const persist_entry &entry) noexcept {
        const auto index = script_place(entry);
        const auto end = entry.pointer.find('/', SCRIPT_PREFIX.size());
        if (index && end != std::string::npos && std::string_view(entry.pointer).substr(end) == "/fields") {
            return index;
        }
        return std::nullopt;
    }

    std::string_view to_string(persist_scope scope) noexcept {
        switch (scope) {
            case persist_scope::FIELD:
                return "field";
            case persist_scope::COMPONENT:
                return "component";
            case persist_scope::ENTITY:
                return "entity";
        }
        return "";
    }

    core::json::document to_json(const persist_entry &entry) {
        return core::json::object({
          {"entity", entry.entity.to_string()},
          {"scope", to_string(entry.scope)},
          {"component", std::string_view(entry.component)},
          {"path", std::string_view(entry.path)},
          {"children", entry.children},
          {"clientId", entry.clientId},
          {"pinnedAtFrame", entry.pinnedAtFrame},
        });
    }

    bool persist_covers(
      const persist_entry &entry,
      const core::uuid &entity,
      std::string_view component,
      std::string_view pointer,
      u64 scriptIdentity
    ) noexcept {
        if (entry.entity != entity) {
            return false;
        }
        switch (entry.scope) {
            case persist_scope::ENTITY:
                return true;
            case persist_scope::COMPONENT:
                return !component.empty() && component == entry.component;
            case persist_scope::FIELD:
                if (scriptIdentity != 0 && entry.scriptIdentity != 0) {
                    // Compare within the same attachment, even across a compaction.
                    const auto inside = [](std::string_view path) {
                        const auto slash = path.find('/', SCRIPT_PREFIX.size());
                        return slash == path.npos ? std::string_view() : path.substr(slash);
                    };
                    return scriptIdentity == entry.scriptIdentity &&
                      pointer_within(inside(pointer), inside(entry.pointer));
                }
                // A FIELD pin's pointer is never empty (a path naming a whole component pins it as COMPONENT), so a
                // whole-component place is never within it.
                return !component.empty() && component == entry.component && !pointer.empty() &&
                  pointer_within(pointer, entry.pointer);
        }
        return false;
    }

    core::json::document persist_report::to_json() const {
        core::json::document skippedList = core::json::document::array();
        for (const persist_skip &skip : skipped) {
            skippedList.push_back(core::json::object({
              {"entity", skip.entity.to_string()},
              {"component", std::string_view(skip.component)},
              {"path", std::string_view(skip.path)},
              {"reason", std::string_view(skip.reason)},
              {"message", std::string_view(skip.message)},
            }));
        }
        return core::json::object({
          {"applied", applied},
          {"skipped", skippedList},
          {"undoLabel", std::string_view(undoLabel)},
        });
    }

    persist_list::persist_list() = default;

    persist_list::~persist_list() = default;

    void persist_list::remember_levels(editor_context &context, const scene::scene_records &records) {
        mLevels.push_back({scene::SCENE_ID_AUTHORED, {}, context.scene_path()});
        for (const auto &record : records.scenes) {
            mLevels.push_back({record.info.id, record.info.asset, record.info.path});
        }
    }

    scene::scene_id persist_list::level_of(editor_context &context, ecs::entity target) {
        const auto &scene = context.scene();
        const auto id = scene.root_owner(scene.tree().root_of(target)).value_or(scene::SCENE_ID_AUTHORED);
        // A kept replacement loses its load record. Authored ownership alone cannot prove it came from home.
        if (id == scene::SCENE_ID_AUTHORED) {
            return {};
        }
        // A scene id is local to one load. Remember the source before the next load retires the record.
        if (std::ranges::find(mLevels, id, &level_source::id) == mLevels.end()) {
            if (auto info = context.scene_manager().info(id)) {
                mLevels.push_back({id, info->asset, std::move(info->path)});
            }
        }
        return id;
    }

    bool persist_list::same_level(editor_context &context, scene::scene_id a, scene::scene_id b) const {
        if (!a.is_valid() || !b.is_valid()) {
            return false;
        }
        if (a == b) {
            return true;
        }
        const auto first = std::ranges::find(mLevels, a, &level_source::id);
        const auto second = std::ranges::find(mLevels, b, &level_source::id);
        if (first == mLevels.end() || second == mLevels.end()) {
            return false;
        }
        // The editor opens a file. Scene.Load can reload the very same level by asset id.
        if (!first->asset.is_null()) {
            return second->asset.is_null() ? context.names_asset(second->path, first->asset) :
              first->asset == second->asset;
        }
        return second->asset.is_null() ? !first->path.empty() && first->path == second->path :
          context.names_asset(first->path, second->asset);
    }

    void persist_list::check_destinations(editor_context &context, const scene::scene_snapshot &snapshot) {
        // A pin made in the second level can still be live at Stop. Never write it into an unrelated
        // object in the Edit snapshot. New objects without a counterpart still follow the creation path.
        std::erase_if(mEntries, [&](const persist_entry &pin) {
            const auto entry = snapshot.find_entry(pin.entity);
            if (!entry) {
                return false;
            }
            const auto owner = captured_level(snapshot, *entry);
            if (!owner.is_valid() || same_level(context, pin.level, owner)) {
                return false;
            }
            mDisplaced.push_back(pin);
            return true;
        });
    }

    void persist_list::follow_pins(editor_context &context) {
        // Check before following script identities. A missing object stays listed until Stop as usual,
        // but its pin cannot appear on a different level's object with the same copied guid.
        if (context.has_scene() && mStructure != context.scene().structure_version()) {
            mStructure = context.scene().structure_version();
            const usize removed = std::erase_if(mEntries, [&](const persist_entry &pin) {
                const auto current = context.scene().find_guid(pin.entity);
                if (current.is_null() || current == pin.pinnedObject ||
                  same_level(context, pin.level, level_of(context, current))) {
                    return false;
                }
                mDisplaced.push_back(pin);
                return true;
            });
            if (removed != 0) {
                ++mVersion;
            }
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const auto *runtime = context.scripting();
        if (runtime == nullptr || mScriptRevision == runtime->asset_revision() || !context.has_scene()) {
            return;
        }
        mScriptRevision = runtime->asset_revision();
        const auto &scene = context.scene();
        for (auto it = mEntries.begin(); it != mEntries.end();) {
            auto &pin = *it;
            if (pin.scriptIdentity == 0) {
                ++it;
                continue;
            }
            const auto entity = scene.find_guid(pin.entity);
            if (entity.is_null()) {
                // The list keeps showing a pin whose object is gone, whatever it pins. Stop skips it.
                ++it;
                continue;
            }
            const auto *component = scene.world().get<scripting::script_component>(entity);
            const auto *set = component != nullptr ? runtime->store().find(component->setHandle) : nullptr;
            std::optional<u32> found = {};
            if (set != nullptr) {
                for (usize index = 0; index < set->entries.size(); ++index) {
                    if (set->entries[index].identity == pin.scriptIdentity) {
                        found = static_cast<u32>(index);
                        break;
                    }
                }
            }
            if (!found) {
                // No longer a visible pin, but Stop must still explain what was skipped.
                mRemovedScripts.push_back(pin.at_start());
                it = mEntries.erase(it);
                ++mVersion;
                continue;
            }
            if (script_place(pin) != found) {
                change_place(pin, *found);
                ++mVersion;
            }
            ++it;
        }
#endif
    }

    core::result<persist_pin_result> persist_list::pin(
      editor_context &context,
      const scene::scene_snapshot *snapshot,
      const persist_request &request
    ) {
        if (context.play().is_editing()) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              "play.persist: pins exist only while playing or paused"
            );
        }
        scene::scene &scene = context.scene();
        if (request.entity.is_null() || !scene.contains(request.entity)) {
            return core::make_error(protocol_error_code::ENTITY_NOT_FOUND, "play.persist: the entity does not exist");
        }
        CONJURE_TRY_ASSIGN(const pin_target target, resolve_target(context, request.component, request.path));
        if (request.children && target.scope != persist_scope::ENTITY) {
            return support::invalid_args("args.children: only an ENTITY pin (no component, no path) keeps a subtree");
        }
        persist_pin_result result = {};
        persist_entry entry = {};
        entry.scope = target.scope;
        entry.children = request.children;
        entry.clientId = request.clientId;
        entry.pinnedAtFrame = context.frame_index();
        if (target.scope != persist_scope::ENTITY) {
            CONJURE_TRY(check_pinnable(scene, target.component));
            if (!scene.world().has_raw(request.entity, target.component)) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  std::format("the entity has no '{}' component", target.componentName)
                );
            }
            entry.component = target.componentName;
            entry.path = target.path;
            entry.pointer = target.pointer;
        }
        if (target.scope == persist_scope::FIELD) {
            // An unreflected component (a script) accepts any field segments; only its JSON proves them.
            CONJURE_TRY_ASSIGN(
              const core::json::document current,
              access::read_component(scene, request.entity, target.component)
            );
            CONJURE_TRY(read_at(current.root(), field_of(entry)));
            // Stop applies one component.set per transform pin. Keep a rotation together so normalising one coordinate
            // cannot change the others before their pins apply.
            if (target.component == scene.ids().localTransform && entry.pointer.starts_with("/rotation/")) {
                entry.path = entry.component + ".rotation";
                entry.pointer = "/rotation";
            } else if (const auto key = access::pin_pointer(entry.component, entry.pointer); key != entry.pointer) {
                // Both pins must check availability of the same referenced entity at Stop.
                entry.path = entry.component + ".other";
                entry.pointer = key;
            }
        }
        CONJURE_TRY_ASSIGN(entry.entity, entity_ref::guid_of(scene, request.entity));
        if (snapshot != nullptr && entry.scope != persist_scope::ENTITY) {
            if (!snapshot->contains(entry.entity)) {
                // Created during play: after the restore there is no entity for the value to land on.
                entry.scope = persist_scope::ENTITY;
                entry.component.clear();
                entry.path.clear();
                entry.pointer.clear();
                result.promoted = true;
            } else if (
              entry.scope == persist_scope::FIELD && !snapshot->has_component(entry.entity, target.component)
            ) {
                // Added during play: after the restore there is no component for the field to land in.
                entry.scope = persist_scope::COMPONENT;
                entry.path.clear();
                entry.pointer.clear();
                result.promoted = true;
            }
        }

        follow_pins(context);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (const auto index = script_place(entry)) {
            const auto *runtime = context.scripting();
            const auto *component = std::as_const(scene).world().get<scripting::script_component>(request.entity);
            if (runtime != nullptr && component != nullptr && *index < scripting::MAX_SCRIPTS_PER_ENTITY) {
                const auto *script = runtime->entry({component->setHandle, static_cast<u8>(*index)});
                if (script != nullptr) {
                    entry.scriptIdentity = script->identity;
                    entry.playIndex = script->playIndex;
                    const auto *type = runtime->classes().find(script->classHash);
                    entry.scriptName = type != nullptr ? type->fullName : script->className;
                    entry.scriptOwner = access::describe_entity(scene, request.entity);
                }
            }
        }
#endif
        for (const persist_entry &existing : mEntries) {
            if (covers(scene, existing, entry)) {
                result.entry = existing;
                return result;
            }
        }
        result.subsumed = std::erase_if(mEntries, [&](const persist_entry &existing) {
            return covers(scene, entry, existing);
        });
        entry.pinnedObject = request.entity;
        // A live original can have changed levels by reparenting or Keep before the first pin.
        const auto original = snapshot != nullptr ? snapshot->find_entry(entry.entity) : std::nullopt;
        const bool atStart = original && *original < snapshot->originals.size() &&
          snapshot->originals[*original] == request.entity;
        entry.level = atStart ? captured_level(*snapshot, *original) : level_of(context, request.entity);
        mEntries.push_back(entry);
        ++mVersion;
        result.entry = std::move(entry);
        result.added = true;
        return result;
    }

    core::result<usize> persist_list::unpin(editor_context &context, const persist_unpin_request &request) {
        follow_pins(context);
        usize removed = 0;
        if (request.all) {
            if (!request.component.empty() || !request.path.empty()) {
                return support::invalid_args(
                  "args.all: removes every pin (of one entity); it takes no component or path"
                );
            }
            if (!request.entity.has_value()) {
                removed = mEntries.size();
                mEntries.clear();
                mRemovedScripts.clear();
                mDisplaced.clear();
            } else {
                std::erase_if(mDisplaced, [&request](const persist_entry &entry) {
                    return entry.entity == *request.entity;
                });
                std::erase_if(mRemovedScripts, [&request](const persist_entry &entry) {
                    return entry.entity == *request.entity;
                });
                removed = std::erase_if(mEntries, [&request](const persist_entry &entry) {
                    return entry.entity == *request.entity;
                });
            }
        } else {
            if (!request.entity.has_value()) {
                return support::invalid_args("args.entity: name the entity to unpin, or pass all: true");
            }
            CONJURE_TRY_ASSIGN(const pin_target target, resolve_target(context, request.component, request.path));
            removed = std::erase_if(mEntries, [&](const persist_entry &entry) {
                if (entry.entity != *request.entity || entry.scope != target.scope) {
                    return false;
                }
                return target.scope == persist_scope::ENTITY ||
                  (entry.component == target.componentName &&
                    entry.pointer == access::pin_pointer(target.componentName, target.pointer));
            });
        }
        if (removed > 0) {
            ++mVersion;
        }
        return removed;
    }

    bool persist_list::clear() noexcept {
        mScriptRevision.reset();
        mStructure.reset();
        mLevels.clear();
        if (mEntries.empty() && mRemovedScripts.empty() && mDisplaced.empty()) {
            return false;
        }
        mEntries.clear();
        mRemovedScripts.clear();
        mDisplaced.clear();
        ++mVersion;
        return true;
    }

    bool persist_list::is_pinned(const core::uuid &entity) const noexcept {
        return std::any_of(mEntries.begin(), mEntries.end(), [&entity](const persist_entry &entry) {
            return entry.entity == entity;
        });
    }

    persist_capture persist_list::capture(editor_context &context, const scene::scene_snapshot &snapshot) const {
        persist_capture captured = {};
        for (const auto &pin : mDisplaced) {
            captured.skipped.push_back(skip_of(pin, REASON_ENTITY_DESTROYED, "the entity was destroyed during play"));
        }
        std::unordered_set<u64> reported = {};
        for (const auto &pin : mRemovedScripts) {
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(pin.entity);
            const auto owner = entity.is_null() ? pin.scriptOwner : access::describe_entity(scene, entity);
            const auto message = std::format("Skipped pins for {} on {}. The script was removed during Play.",
              pin.scriptName, owner);
            if (reported.insert(pin.scriptIdentity).second) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
            }
            const auto id = scene.world().registry().find(core::string_id(pin.component));
            auto reason = REASON_PATH_NOT_FOUND;
            if (entity.is_null()) {
                reason = REASON_ENTITY_DESTROYED;
            } else if (!id.is_valid() || !scene.world().has_raw(entity, id)) {
                reason = REASON_COMPONENT_REMOVED;
            }
            captured.skipped.push_back(skip_of(pin, reason, message));
        }
        if (mEntries.empty()) {
            return captured;
        }
        scene::scene &scene = context.scene();
        capture_state state = {};
        state.context = &context;
        state.snapshot = &snapshot;
        {
            std::vector<ecs::entity> ordered = {};
            scene::scene_serializer::collect_hierarchy_order(scene, ordered);
            state.order.reserve(ordered.size());
            for (usize index = 0; index < ordered.size(); ++index) {
                state.order.emplace(ordered[index].to_u64(), index);
            }
        }

        // A children pin keeps its subtree as it is at the stop, which play may have changed since the pins were
        // made: the pins inside it now go with it, the outermost children pin first.
        std::vector<usize> coveredBy(mEntries.size(), NOT_COVERED);
        std::vector<usize> childrenPins = {};
        for (usize index = 0; index < mEntries.size(); ++index) {
            const persist_entry &entry = mEntries[index];
            if (entry.scope == persist_scope::ENTITY && entry.children && !scene.find_guid(entry.entity).is_null()) {
                childrenPins.push_back(index);
            }
        }
        std::stable_sort(childrenPins.begin(), childrenPins.end(), [&](usize left, usize right) {
            return order_of(state, scene.find_guid(mEntries[left].entity)) <
              order_of(state, scene.find_guid(mEntries[right].entity));
        });
        std::unordered_map<core::uuid, usize> keptBy = {};
        for (const usize index : childrenPins) {
            const auto owner = keptBy.find(mEntries[index].entity);
            if (owner != keptBy.end()) {
                coveredBy[index] = owner->second;
                continue;
            }
            std::vector<ecs::entity> subtree = {};
            scene.tree().collect_subtree(scene.find_guid(mEntries[index].entity), subtree);
            for (const ecs::entity member : subtree) {
                const std::optional<core::uuid> guid = scene.guid_of(member);
                if (guid.has_value()) {
                    keptBy.emplace(*guid, index);
                }
            }
        }
        for (usize index = 0; index < mEntries.size(); ++index) {
            const auto owner = keptBy.find(mEntries[index].entity);
            if (coveredBy[index] == NOT_COVERED && owner != keptBy.end() && owner->second != index) {
                coveredBy[index] = owner->second;
            }
        }

        std::vector<persist_captured_entry> entries = {};
        std::vector<usize> slotOf(mEntries.size(), NOT_COVERED);
        std::vector<std::optional<persist_skip>> skips(mEntries.size(), std::nullopt);
        for (usize index = 0; index < mEntries.size(); ++index) {
            if (coveredBy[index] != NOT_COVERED) {
                continue;
            }
            const persist_entry &entry = mEntries[index];
            persist_captured_entry one = {};
            one.entry = entry;
            skips[index] = entry.scope == persist_scope::ENTITY ?
              capture_entity_pin(state, entry, one) :
              capture_value_pin(state, entry, one);
            if (skips[index].has_value()) {
                captured.skipped.push_back(*skips[index]);
                continue;
            }
            slotOf[index] = entries.size();
            entries.push_back(std::move(one));
        }
        for (usize index = 0; index < mEntries.size(); ++index) {
            const usize owner = coveredBy[index];
            if (owner == NOT_COVERED) {
                continue;
            }
            if (slotOf[owner] != NOT_COVERED) {
                entries[slotOf[owner]].covered.push_back(mEntries[index]);
            } else if (skips[owner].has_value()) {
                // The children pin that keeps this one could not be read: neither is applied, both are reported.
                std::string message = std::format("kept with {}: {}", skips[owner]->entity, skips[owner]->message);
                captured.skipped.push_back(skip_of(mEntries[index], skips[owner]->reason, std::move(message)));
            }
        }

        // A value may name an entity created during play only when an ENTITY pin brings that entity back. Dropping a
        // pin can take such an entity away from the others, so this repeats until nothing more is dropped.
        bool dropped = true;
        while (dropped) {
            dropped = false;
            std::unordered_set<core::uuid> restored = {};
            for (const persist_captured_entry &one : entries) {
                for (const persist_member &member : one.members) {
                    if (!member.inSnapshot) {
                        restored.insert(member.guid);
                    }
                }
            }
            for (usize index = 0; index < entries.size(); ++index) {
                const std::optional<persist_skip> bad = check_references(entries[index], snapshot, restored);
                if (!bad.has_value()) {
                    continue;
                }
                skip_with_covered(entries[index], *bad, captured.skipped);
                entries.erase(entries.begin() + static_cast<isize>(index));
                dropped = true;
                break;
            }
        }

        const auto applyOrder = [](const persist_captured_entry &left, const persist_captured_entry &right) {
            const u32 leftRank = scope_rank(left.entry.scope);
            const u32 rightRank = scope_rank(right.entry.scope);
            if (leftRank != rightRank) {
                return leftRank < rightRank;
            }
            return left.entry.scope == persist_scope::ENTITY && left.order < right.order;
        };
        std::stable_sort(entries.begin(), entries.end(), applyOrder);
        captured.entries = std::move(entries);
        return captured;
    }

    persist_report persist_list::apply(editor_context &context, const persist_capture &captured) {
        persist_report report = {};
        report.skipped = captured.skipped;
        if (captured.entries.empty()) {
            return report;
        }
        undo_entry steps = {};
        std::vector<std::optional<persist_skip>> failures(captured.entries.size(), std::nullopt);
        // Each pass that ends early marks one more pin failed, so this ends after at most one pass per pin.
        bool again = true;
        while (again) {
            drop_dependents(captured.entries, failures);
            again = apply_pass(context, captured.entries, failures, steps);
            if (again) {
                context.dispatcher().rollback_steps(steps, 0);
            }
        }

        std::unordered_set<u64> warned = {};
        for (usize index = 0; index < captured.entries.size(); ++index) {
            const persist_captured_entry &one = captured.entries[index];
            if (!failures[index].has_value()) {
                report.applied += 1 + one.covered.size();
                continue;
            }
            if (one.entry.play_only_script() && warned.insert(one.entry.scriptIdentity).second) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", failures[index]->message);
            }
            skip_with_covered(one, *failures[index], report.skipped);
        }
        if (!steps.undo.empty()) {
            steps.label = std::format(UNDO_LABEL_FORMAT, report.applied);
            report.undoLabel = steps.label;
            // Pushed past any open transaction: a gizmo drag the stop interrupted keeps its own entry and label.
            (void) context.push_undo_step(std::move(steps));
        }
        return report;
    }

    persist_report persist_list::drop(const persist_capture &captured, std::string_view message) {
        persist_report report = {};
        report.skipped = captured.skipped;
        for (const persist_captured_entry &one : captured.entries) {
            skip_with_covered(one, skip_of(one.entry, REASON_RESTORE_FAILED, std::string(message)), report.skipped);
        }
        return report;
    }
}
