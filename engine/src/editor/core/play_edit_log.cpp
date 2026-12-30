#include "conjure/editor/play_edit_log.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_snapshot.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <utility>

namespace conjure::editor {

    namespace {
        // The scene component a command of the entity's own state changes, by the command its inverse is.
        constexpr std::string_view RENAME = "entity.rename";
        constexpr std::string_view SET_ENABLED = "entity.set_enabled";
        constexpr std::string_view SET_PARENT = "entity.set_parent";
        constexpr std::string_view SET_TRANSFORM = "entity.set_transform";

        // The members of entity.set_transform's local transform, each its own place in the local transform component.
        constexpr std::array<std::string_view, 3> TRANSFORM_MEMBERS = {"position", "rotation", "scale"};

        /// <summary>
        /// True when 'pointer' is 'prefix' or lies below it ("/position/0" below "/position"; everything below "").
        /// </summary>
        [[nodiscard]] bool play_edit_log_pointer_within(std::string_view pointer, std::string_view prefix) noexcept {
            if (!pointer.starts_with(prefix)) {
                return false;
            }
            return pointer.size() == prefix.size() || pointer[prefix.size()] == '/';
        }

        /// <summary>
        /// True when one place lies inside the other: an edit of a value reaches every value inside it and the
        /// value around it.
        /// </summary>
        [[nodiscard]] bool overlaps(std::string_view left, std::string_view right) noexcept {
            return play_edit_log_pointer_within(left, right) || play_edit_log_pointer_within(right, left);
        }

        // These paths are below a known script entry. Its array index belongs to one moment only.
        [[nodiscard]] std::string_view inside_script(std::string_view pointer) noexcept {
            const auto slash = pointer.find('/', std::string_view("/scripts/").size());
            return slash == pointer.npos ? std::string_view() : pointer.substr(slash);
        }

        void remember_scripts(editor_context &context, ecs::entity entity, play_edit &edit) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            const auto *runtime = context.scripting();
            if (runtime == nullptr || entity.is_null() ||
              (!edit.component.empty() && edit.component != scripting::SCRIPT_COMPONENT_NAME)) {
                return;
            }
            const auto &world = std::as_const(context.scene()).world();
            const auto *component = world.get<scripting::script_component>(entity);
            const auto *set = component != nullptr ? runtime->store().find(component->setHandle) : nullptr;
            if (set == nullptr) {
                return;
            }
            edit.scripts.reserve(set->entries.size());
            for (const auto &entry : set->entries) {
                edit.scripts.push_back(entry.identity);
            }
            constexpr std::string_view PREFIX = "/scripts/";
            if (edit.pointer.starts_with(PREFIX)) {
                const auto slot = std::string_view(edit.pointer).substr(PREFIX.size());
                usize index = 0;
                const auto parsed = std::from_chars(slot.data(), slot.data() + slot.size(), index);
                if (parsed.ec == std::errc{} && index < edit.scripts.size()) {
                    edit.scriptIdentity = edit.scripts[index];
                }
            }
#else
            (void) context;
            (void) entity;
            (void) edit;
#endif
        }

        [[nodiscard]] std::optional<core::uuid> guid_in(const core::json::value &value) noexcept {
            if (!value.is_string()) {
                return std::nullopt;
            }
            const std::optional<core::uuid> guid = core::uuid::parse(value.as_string());
            if (!guid.has_value() || guid->is_null()) {
                return std::nullopt;
            }
            return guid;
        }

        /// <summary>
        /// The component as the entity holds it now, without a running script's runtime state; nullopt when the
        /// entity or the component is gone.
        /// </summary>
        [[nodiscard]] std::optional<core::json::document> current_component(
          editor_context &context,
          const core::uuid &guid,
          ecs::component_id id,
          std::string_view registered
        ) {
            const scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(guid);
            if (entity.is_null() || !id.is_valid() || !scene.world().has_raw(entity, id)) {
                return std::nullopt;
            }
            core::result<core::json::document> read = access::read_component(scene, entity, id);
            if (!read.has_value()) {
                return std::nullopt;
            }
            support::strip_script_runtime_state(registered, read.value());
            return std::move(read).value();
        }

        /// <summary>
        /// The JSON pointer of a member named 'key' followed by 'pointer' ("/conjure.scene.name" and "/value"), its
        /// '~' and '/' escaped as RFC 6901 asks.
        /// </summary>
        [[nodiscard]] std::string member_pointer(std::string_view key, std::string_view pointer) {
            std::string joined = "/";
            for (const char character : key) {
                if (character == '~') {
                    joined += "~0";
                } else if (character == '/') {
                    joined += "~1";
                } else {
                    joined += character;
                }
            }
            joined += pointer;
            return joined;
        }

        /// <summary>
        /// What 'edit' left at 'pointer' ("" = all of it) of the component 'component': its value there, or an invalid
        /// value where it left none (a component it removed, an entity it removed, a component a whole-entity edit
        /// left the entity without).
        /// </summary>
        [[nodiscard]] core::json::value left_by(
          const play_edit &edit,
          std::string_view component,
          std::string_view pointer
        ) {
            if (!edit.after.has_value()) {
                return core::json::value();
            }
            if (!edit.component.empty()) {
                return edit.after->at_pointer(pointer);
            }
            return edit.after->at_pointer(member_pointer(component, pointer));
        }

        /// <summary>
        /// True when the running form of a component holds 'then' (what an edit left) at 'pointer' ("" = all of it):
        /// both lack it, or both hold equal values there.
        /// </summary>
        [[nodiscard]] bool holds_same(
          const std::optional<core::json::document> &now,
          const core::json::value &then,
          std::string_view pointer
        ) {
            const core::json::value left = now.has_value() ? now->at_pointer(pointer) : core::json::value();
            if (!left.is_valid() || !then.is_valid()) {
                return left.is_valid() == then.is_valid();
            }
            return same_json_value(left, then);
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// The class of a script entry, by its hash or else its name; nullptr when the runtime does not know it.
        /// </summary>
        [[nodiscard]] const scripting::script_class_info *class_of(
          editor_context &context,
          const core::json::value &entry
        ) {
            const scripting::script_runtime *runtime = context.scripting();
            if (runtime == nullptr) {
                return nullptr;
            }
            const core::json::value hash = entry["hash"];
            if (hash.is_integer()) {
                return runtime->classes().find(hash.as_u64());
            }
            const core::json::value name = entry["class"];
            return name.is_string() ? runtime->classes().find(name.as_string()) : nullptr;
        }

        /// <summary>
        /// True when a script's field holds 'live' while its edited form holds 'own' for it (invalid: none): the same
        /// value, or the one the script started with, which is the class default where 'own' does not fit the field.
        /// </summary>
        [[nodiscard]] bool same_script_field(
          const scripting::script_field_info *field,
          const core::json::value &live,
          const core::json::value &own
        ) {
            if (own.is_valid() && same_json_value(live, own)) {
                return true;
            }
            return field != nullptr && same_json_value(live, scripting::field_value(*field, own));
        }

        /// <summary>
        /// One script entry of the running component against the same entry of the edited form. The running one carries
        /// its started and created flags (runtime state, not values) and every field of its class; the edited form
        /// holds only the fields set while editing, so a field it leaves out compares with the class default.
        /// </summary>
        [[nodiscard]] bool same_script(
          editor_context &context,
          const core::json::value &live,
          const core::json::value &before
        ) {
            if (!live.is_object() || !before.is_object()) {
                return same_json_value(live, before);
            }
            // Absent means on. A switch changes this entry, not its identity or any field default.
            if (live["enabled"].as_bool(true) != before["enabled"].as_bool(true)) {
                return false;
            }
            for (const core::json::member entry : live.members()) {
                if (support::is_script_runtime_state(entry.key) || entry.key == "fields" || entry.key == "enabled") {
                    continue;
                }
                const core::json::value other = before[entry.key];
                if (!other.is_valid() || !same_json_value(entry.item, other)) {
                    return false;
                }
            }
            for (const core::json::member entry : before.members()) {
                const bool skipped = support::is_script_runtime_state(entry.key) ||
                  entry.key == "fields" || entry.key == "enabled";
                if (!skipped && !live[entry.key].is_valid()) {
                    return false;
                }
            }
            const core::json::value liveFields = live["fields"];
            const core::json::value beforeFields = before["fields"];
            const scripting::script_class_info *type = class_of(context, before);
            if (liveFields.is_object()) {
                for (const core::json::member field : liveFields.members()) {
                    const core::json::value set =
                      beforeFields.is_object() ? beforeFields[field.key] : core::json::value();
                    const scripting::script_field_info *info = type != nullptr ? type->find_field(field.key) : nullptr;
                    // A class the runtime does not know has no running instance to add fields: nothing to compare.
                    if ((set.is_valid() || info != nullptr) && !same_script_field(info, field.item, set)) {
                        return false;
                    }
                }
            }
            if (beforeFields.is_object()) {
                for (const core::json::member field : beforeFields.members()) {
                    if (!liveFields.is_object() || !liveFields[field.key].is_valid()) {
                        return false;
                    }
                }
            }
            return true;
        }

        /// <summary>
        /// True for a pointer to one script entry of the script component ("/scripts/1").
        /// </summary>
        [[nodiscard]] bool script_entry_of(std::string_view pointer) noexcept {
            constexpr std::string_view SCRIPTS = "/scripts/";
            if (!pointer.starts_with(SCRIPTS) || pointer.size() == SCRIPTS.size()) {
                return false;
            }
            for (const char digit : pointer.substr(SCRIPTS.size())) {
                if (digit < '0' || digit > '9') {
                    return false;
                }
            }
            return true;
        }

        /// <summary>
        /// A place in a script's field: "/scripts/1/fields/path/2/0" is 'inside' "/2/0" of the field "path" of
        /// script 1.
        /// </summary>
        struct script_field_pointer {
            usize script = 0;
            std::string_view field = {};
            std::string_view inside = {};       // "" for the field itself
        };

        /// <summary>
        /// The script's field a pointer names or points into; nullopt for any other pointer.
        /// </summary>
        [[nodiscard]] std::optional<script_field_pointer> script_field_of(std::string_view pointer) noexcept {
            constexpr std::string_view SCRIPTS = "/scripts/";
            constexpr std::string_view FIELDS = "/fields/";
            if (!pointer.starts_with(SCRIPTS)) {
                return std::nullopt;
            }
            const std::string_view rest = pointer.substr(SCRIPTS.size());
            const usize slash = rest.find('/');
            if (slash == 0 || slash == std::string_view::npos || !rest.substr(slash).starts_with(FIELDS)) {
                return std::nullopt;
            }
            usize index = 0;
            for (const char digit : rest.substr(0, slash)) {
                if (digit < '0' || digit > '9') {
                    return std::nullopt;
                }
                index = index * 10 + static_cast<usize>(digit - '0');
            }
            const std::string_view tail = rest.substr(slash + FIELDS.size());
            const usize inside = std::min(tail.find('/'), tail.size());
            if (inside == 0) {
                return std::nullopt;
            }
            return script_field_pointer{index, tail.substr(0, inside), tail.substr(inside)};
        }
#endif
    }

    std::string_view to_string(edit_origin origin) noexcept {
        switch (origin) {
            case edit_origin::NONE:
                return "none";
            case edit_origin::EDITOR:
                return "editor";
            case edit_origin::INSPECTOR:
                return "inspector";
            case edit_origin::GIZMO:
                return "gizmo";
            case edit_origin::CLIENT:
                return "client";
            case edit_origin::GAME:
                return "game";
        }
        return "";
    }

    play_edit_log::play_edit_log() {}

    play_edit_log::~play_edit_log() {}

    void play_edit_log::note(
      editor_context &context,
      const command_inverse &inverse,
      const core::json::value &result,
      edit_origin origin
    ) {
        if (!context.has_scene()) {
            return;
        }
        const scene::scene &scene = context.scene();
        const core::json::value args = inverse.args.root();
        // A place in a component: the latest edit there and the component as the command left it.
        const auto component_place = [&](const core::json::value &entity, ecs::component_id id, std::string pointer) {
            const std::optional<core::uuid> guid = guid_in(entity);
            if (!guid.has_value() || !id.is_valid()) {
                return;
            }
            play_edit edit = {};
            edit.entity = *guid;
            edit.component = access::component_name(context.components(), id);
            edit.pointer = std::move(pointer);
            edit.origin = origin;
            edit.after = current_component(context, *guid, id, edit.component);
            remember_scripts(context, scene.find_guid(*guid), edit);
            if (edit.after.has_value() && context.components().info(id).is_switchable()) {
                edit.enabled = scene.world().is_component_enabled(scene.find_guid(*guid), id);
            }
            keep(std::move(edit));
        };
        // A value named by a property path, as component.set resolves it.
        const auto path_place = [&](const core::json::value &entity, const core::json::value &path) {
            if (!path.is_string()) {
                return;
            }
            const core::result<support::resolved_path> resolved = support::resolve_path(context, path.as_string());
            if (resolved.has_value()) {
                component_place(entity, resolved.value().component, resolved.value().reference.pointer);
            }
        };
        // The entity as a whole: a command that changed it in a way no component place says. What it left is every
        // editable component the entity has now, so a later change by the game shows; or that the entity is gone.
        const auto whole_entity = [&](const core::json::value &entity) {
            const std::optional<core::uuid> guid = guid_in(entity);
            if (!guid.has_value()) {
                return;
            }
            play_edit edit = {};
            edit.entity = *guid;
            edit.origin = origin;
            const ecs::entity alive = scene.find_guid(*guid);
            if (alive.is_null()) {
                edit.removed = true;
                keep(std::move(edit));
                return;
            }
            core::json::document components = core::json::document::object();
            for (const ecs::component_info &info : context.components().types()) {
                if (!access::is_editable(info) || !scene.world().has_raw(alive, info.id)) {
                    continue;
                }
                const std::string registered = std::string(info.name.view());
                const std::optional<core::json::document> held =
                  current_component(context, *guid, info.id, registered);
                if (held.has_value()) {
                    components.set(registered, held.value());
                    if (info.is_switchable() && !scene.world().is_component_enabled(alive, info.id)) {
                        edit.switchedOff.push_back(registered);
                    }
                }
            }
            edit.after = std::move(components);
            remember_scripts(context, alive, edit);
            keep(std::move(edit));
        };

        const scene::scene_component_ids &ids = scene.ids();
        // A transform repair stores the old pose as a component when it contains a non-finite field.
        const bool savedPose = inverse.name == "component.set" && result["local"].is_object();
        if (inverse.name == "component.set" && !savedPose) {
            path_place(args["entity"], args["path"]);
        } else if (inverse.name == "component.set_many") {
            for (const core::json::value set : args["sets"]) {
                path_place(set["entity"], set["path"]);
            }
        } else if (inverse.name == "component.add" || inverse.name == "component.remove" ||
                   inverse.name == "component.set_enabled") {
            const core::json::value type = args["type"];
            if (type.is_string()) {
                const core::result<ecs::component_id> id =
                  access::resolve_component_type(context.components(), type.as_string());
                if (id.has_value()) {
                    const auto index = args["script"];
                    component_place(args["entity"], id.value(), index.is_integer() ?
                      std::format("/scripts/{}", index.as_u64()) : std::string());
                }
            }
        } else if (inverse.name == RENAME) {
            component_place(args["entity"], ids.name, std::string());
        } else if (inverse.name == SET_ENABLED) {
            component_place(args["entity"], ids.disabled, std::string());
        } else if (inverse.name == SET_PARENT) {
            component_place(args["entity"], ids.parent, std::string());
        } else if (inverse.name == SET_TRANSFORM || savedPose) {
            // One place per member the command changed: the inverse holds the local transform before it, the result
            // the one after. With no 'local' object to compare (a step of a batch) or no member changed, the whole
            // transform, as a place inside it would claim more than is known.
            const core::json::value original = savedPose ? args["value"] : args;
            const core::json::value local = result["local"];
            bool member = false;
            if (local.is_object()) {
                for (const std::string_view name : TRANSFORM_MEMBERS) {
                    const core::json::value before = original[name];
                    const core::json::value after = local[name];
                    if (before.is_valid() && after.is_valid() && same_json_value(before, after)) {
                        continue;
                    }
                    component_place(args["entity"], ids.localTransform, member_pointer(name, ""));
                    member = true;
                }
            }
            if (!member) {
                component_place(args["entity"], ids.localTransform, std::string());
            }
        } else if (inverse.name == "editor.batch") {
            // Each step of an inverse made of several (a nested batch is refused, so this goes one level deep).
            const core::json::document none = core::json::document::object();
            for (const core::json::value child : args["commands"]) {
                const core::json::value childArgs = child["args"];
                command_inverse step = {};
                step.name = std::string(child["cmd"].as_string());
                step.args = childArgs.is_object() ? core::json::document::from_value(childArgs) :
                  core::json::document::object();
                if (step.name != "editor.batch") {
                    note(context, step, none.root(), origin);
                }
            }
        } else {
            // Any other command: the entities its inverse and its result name, as wholes (a created entity's
            // destroy, a destroyed subtree's restore).
            whole_entity(args["entity"]);
            for (const core::json::value guid : args["entities"]) {
                whole_entity(guid);
            }
            const core::json::value archive = args["archive"].contains("archive") ? args["archive"]["archive"] :
              args["archive"];
            for (const core::json::value restored : archive["entities"]) {
                whole_entity(restored["components"]["conjure.scene.guid"]["value"]);
            }
            whole_entity(result["guid"]);
            for (const core::json::value guid : result["guids"]) {
                whole_entity(guid);
            }
        }
    }

    void play_edit_log::clear() noexcept {
        // The version never goes back: a cache that saw a place of this session must not take the next session's
        // first place for the same state.
        if (!mEdits.empty()) {
            ++mPlacesVersion;
        }
        mEdits.clear();
        mNextOrder = 1;
    }

    edit_origin play_edit_log::changed_by(editor_context &context, const persist_entry &entry) const {
        play_controller &play = context.play();
        if (play.is_editing() || !context.has_scene()) {
            return edit_origin::NONE;
        }
        const scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(entry.entity);
        const bool wholeEntity = entry.scope == persist_scope::ENTITY;
        const std::string_view component = wholeEntity ? std::string_view() : std::string_view(entry.component);
        const std::string_view pointer = entry.scope == persist_scope::FIELD ? std::string_view(entry.pointer) : "";
        const play_edit *last = latest(entry.entity, component, pointer, entry.scriptIdentity);
        if (entity.is_null()) {
            // Destroyed in play: by the command whose edit removed it, when that is the entity's latest edit; a later
            // edit left it alive, so then, as with no edit at all, the game destroyed it.
            const play_edit *newest = latest(entry.entity, "", "");
            return newest != nullptr && newest->removed ? newest->origin : edit_origin::GAME;
        }

        const auto switch_changed = [&](ecs::component_id id, std::string_view name, const play_edit *edit) {
            if (!id.is_valid() || !context.components().info(id).is_switchable() ||
                !scene.world().has_raw(entity, id)) {
                return false;
            }
            auto previous = edit != nullptr ? edit->enabled : play.snapshot_component_enabled(entry.entity, name);
            if (edit != nullptr && edit->component.empty()) {
                const auto &off = edit->switchedOff;
                previous = std::find(off.begin(), off.end(), name) == off.end();
            }
            return previous.has_value() && *previous != scene.world().is_component_enabled(entity, id);
        };
        if (!wholeEntity) {
            const ecs::component_id id = context.components().find(core::string_id(entry.component));
            const std::optional<core::json::document> now = current_component(context, entry.entity, id, component);
            if (entry.scope == persist_scope::COMPONENT && switch_changed(id, component, last)) {
                return edit_origin::GAME;
            }
            std::string priorPath = {};
            std::string_view priorPointer = pointer;
            std::optional<usize> previousSlot = {};
            if (last != nullptr && entry.scriptIdentity != 0) {
                const auto &slots = last->scripts;
                const auto slot = std::find(slots.begin(), slots.end(), entry.scriptIdentity);
                if (slot == slots.end()) {
                    return edit_origin::GAME;
                }
                previousSlot = static_cast<usize>(slot - slots.begin());
                priorPath = std::format("/scripts/{}{}", *previousSlot, inside_script(pointer));
                priorPointer = priorPath;
            }
            if (const auto index = pinned_script(entry); index.has_value() && now.has_value()) {
                const bool current = now->root()["scripts"][*index]["enabled"].as_bool(true);
                const auto prior = last == nullptr ? play.pin_enabled(entry, true) : std::optional<bool>(
                  left_by(*last, component, "")["scripts"][previousSlot.value_or(*index)]["enabled"].as_bool(true)
                );
                if (prior.has_value() && *prior != current) {
                    return edit_origin::GAME;
                }
            }
            if (last != nullptr) {
                // Held against what the edit left there, a whole-entity edit's component included.
                return holds_same(now, left_by(*last, component, priorPointer), pointer) ?
                  last->origin : edit_origin::GAME;
            }
            const core::result<core::json::document> before = play.snapshot_component_json(entry.entity, component);
            if (!before.has_value() || !now.has_value()) {
                // Only one of the two has the component: no command added or removed it, so the game did.
                return before.has_value() == now.has_value() ? edit_origin::NONE : edit_origin::GAME;
            }
            const bool changed = entry.play_only_script() ||
              changed_from_edited(context, component, now.value(), before.value(), pointer, entry.playIndex);
            return changed ? edit_origin::GAME : edit_origin::NONE;
        }

        // A whole entity: every component it has now or had when play started holds what its last edit left, or,
        // with none, what the snapshot held; any other is the game's.
        const scene::scene_snapshot *snapshot = play.snapshot();
        for (const ecs::component_info &info : context.components().types()) {
            if (!access::is_editable(info)) {
                continue;
            }
            const std::string registered = std::string(info.name.view());
            const play_edit *edit = latest(entry.entity, registered, "");
            // A component counts that the entity has, had at play.start, or was left with by its latest edit (the game
            // taking one away from an entity a command made is the game's change).
            if (switch_changed(info.id, registered, edit)) {
                return edit_origin::GAME;
            }
            const bool has = scene.world().has_raw(entity, info.id);
            const bool had = snapshot != nullptr && snapshot->has_component(entry.entity, info.id);
            const bool left = edit != nullptr && left_by(*edit, registered, "").is_valid();
            if (!has && !had && !left) {
                continue;
            }
            const std::optional<core::json::document> now =
              current_component(context, entry.entity, info.id, registered);
            if (edit != nullptr) {
                if (!holds_same(now, left_by(*edit, registered, ""), "")) {
                    return edit_origin::GAME;
                }
                continue;
            }
            const core::result<core::json::document> before = play.snapshot_component_json(entry.entity, registered);
            if (!before.has_value() || !now.has_value()) {
                return edit_origin::GAME;
            }
            if (!same_as_edited(context, registered, now.value().root(), before.value().root())) {
                return edit_origin::GAME;
            }
        }
        return last != nullptr ? last->origin : edit_origin::NONE;
    }

    bool play_edit_log::keep(play_edit edit) {
        // One edit per place: the latest.
        const usize replaced = std::erase_if(mEdits, [&edit](const play_edit &kept) {
            if (kept.scriptIdentity != 0 || edit.scriptIdentity != 0) {
                return kept.scriptIdentity == edit.scriptIdentity &&
                  inside_script(kept.pointer) == inside_script(edit.pointer);
            }
            return kept.entity == edit.entity && kept.component == edit.component && kept.pointer == edit.pointer;
        });
        edit.order = mNextOrder;
        ++mNextOrder;
        mEdits.push_back(std::move(edit));
        if (mEdits.size() > MAX_PLACES) {
            // The oldest first: the edits are kept in the order they were made.
            mEdits.erase(mEdits.begin());
        }
        if (replaced > 0) {
            return false;
        }
        ++mPlacesVersion;
        return true;
    }

    const play_edit *play_edit_log::latest(
      const core::uuid &entity,
      std::string_view component,
      std::string_view pointer,
      u64 scriptIdentity
    ) const noexcept {
        const play_edit *found = nullptr;
        for (const play_edit &edit : mEdits) {
            if (edit.entity != entity) {
                continue;
            }
            // A whole-entity edit reaches every place of the entity; an edit of a component every place inside it
            // that its own place overlaps. Asked for the whole entity, every edit of it counts.
            const bool reaches = scriptIdentity != 0 && edit.scriptIdentity != 0 ?
              scriptIdentity == edit.scriptIdentity && overlaps(inside_script(edit.pointer), inside_script(pointer)) :
              component.empty() || edit.component.empty() ||
                (edit.component == component && overlaps(edit.pointer, pointer));
            if (reaches && (found == nullptr || edit.order > found->order)) {
                found = &edit;
            }
        }
        return found;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Comparisons

    bool same_json_value(const core::json::value &left, const core::json::value &right) {
        if (left.is_number() && right.is_number()) {
            if (left.is_integer() && right.is_integer()) {
                return left == right;
            }
            return left.as_f64() == right.as_f64();
        }
        if (left.is_array() && right.is_array()) {
            if (left.size() != right.size()) {
                return false;
            }
            for (usize index = 0; index < left.size(); ++index) {
                if (!same_json_value(left[index], right[index])) {
                    return false;
                }
            }
            return true;
        }
        if (left.is_object() && right.is_object()) {
            if (left.size() != right.size()) {
                return false;
            }
            for (const core::json::member entry : left.members()) {
                const core::json::value other = right[entry.key];
                if (!other.is_valid() || !same_json_value(entry.item, other)) {
                    return false;
                }
            }
            return true;
        }
        return left == right;
    }

    bool same_as_edited(
      editor_context &context,
      std::string_view component,
      const core::json::value &live,
      const core::json::value &before
    ) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (component == scripting::SCRIPT_COMPONENT_NAME) {
            const core::json::value liveScripts = live["scripts"];
            const core::json::value beforeScripts = before["scripts"];
            if (!liveScripts.is_array() || !beforeScripts.is_array()) {
                return same_json_value(live, before);
            }
            if (liveScripts.size() != beforeScripts.size()) {
                return false;
            }
            for (usize index = 0; index < liveScripts.size(); ++index) {
                if (!same_script(context, liveScripts[index], beforeScripts[index])) {
                    return false;
                }
            }
            return true;
        }
#else
        (void) context;
        (void) component;
#endif
        return live == before;
    }

    bool changed_from_edited(
      editor_context &context,
      std::string_view component,
      const core::json::document &live,
      const core::json::document &before,
      std::string_view pointer,
      std::optional<u8> playIndex
    ) {
        if (pointer.empty()) {
            return !same_as_edited(context, component, live.root(), before.root());
        }
        const core::json::value now = live.at_pointer(pointer);
        std::string original = {};
        if (playIndex) {
            original = std::format("/scripts/{}{}", *playIndex, inside_script(pointer));
            pointer = original;
        }
        const core::json::value then = before.at_pointer(pointer);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (component == scripting::SCRIPT_COMPONENT_NAME && script_entry_of(pointer) && now.is_valid() &&
          then.is_valid()) {
            // One script entry compares as the whole component's scripts do.
            return !same_script(context, now, then);
        }
        if (component == scripting::SCRIPT_COMPONENT_NAME) {
            if (const auto field = script_field_of(pointer); field.has_value()) {
                const core::json::value entry = before.root()["scripts"][field->script];
                const scripting::script_class_info *type = class_of(context, entry);
                const scripting::script_field_info *info = type != nullptr ? type->find_field(field->field) : nullptr;
                if (!now.is_valid()) {
                    return then.is_valid();
                }
                if (field->inside.empty() || info == nullptr) {
                    return (then.is_valid() || info != nullptr) && !same_script_field(info, now, then);
                }
                // Inside the field: against the same place in what the entity holds, or in the whole value the script
                // started with.
                if (then.is_valid() && same_json_value(now, then)) {
                    return false;
                }
                const core::json::document started =
                  core::json::document::from_value(scripting::field_value(*info, entry["fields"][field->field]));
                const core::json::value there = started.at_pointer(field->inside);
                return !there.is_valid() || !same_json_value(now, there);
            }
        }
#else
        (void) context;
        (void) component;
#endif
        if (!then.is_valid()) {
            return now.is_valid();
        }
        return !now.is_valid() || !same_json_value(now, then);
    }
}
