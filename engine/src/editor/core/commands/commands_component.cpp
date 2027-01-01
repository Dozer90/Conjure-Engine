#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/ui/display_text.h"

#include "conjure/editor/play_controller.h"
#include "conjure/editor/reflection_path.h"

#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/components.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/document_scripts.h"
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// component.* (docs/design/04_editor.md 3.5, 4.4): add, remove, set (one path or the whole component),
// set_many, get and list. Values move through JSON only (R40). component.set and component.add take entityRefs, the
// guids behind the packed entity ids of a form the component's serializer owns (3.13).

namespace conjure::editor::support {

    namespace {
        /// <summary>
        /// args.value with every pointer args.entityRefs lists ([{pointer, guid}], pointers relative to the value)
        /// replaced by the packed id of the entity that carries the guid when the command runs, or by the null
        /// entity for a null guid. A form the component's serializer owns (the script component's fields) names
        /// entities by packed id, which goes stale when an undo destroys the entity and a redo restores it under a
        /// new id; resolved on every run, the replay of a redo included, the guid lands on the entity that exists
        /// then. INVALID_ARGS for a pointer the value does not hold and for a malformed guid, ENTITY_NOT_FOUND for a
        /// guid no entity carries.
        /// </summary>
        core::result<core::json::document> with_entity_refs(
          command_invocation &invocation,
          const core::json::value &value
        ) {
            core::json::document resolved = core::json::document::from_value(value);
            const core::json::value refs = invocation.args["entityRefs"];
            if (!refs.is_valid()) {
                return resolved;
            }
            const scene::scene &scene = invocation.context.scene();
            usize index = 0;
            for (const core::json::value ref : refs) {
                const std::string_view pointer = ref["pointer"].as_string();
                if (!resolved.at_pointer(pointer).is_valid()) {
                    return invalid_args(std::format(
                      "args.entityRefs[{}].pointer: '{}' is not a member of args.value",
                      index,
                      pointer
                    ));
                }
                ecs::entity entity = ecs::NULL_ENTITY;
                const core::json::value guidText = ref["guid"];
                if (guidText.is_string()) {
                    const std::optional<core::uuid> guid = core::uuid::parse(guidText.as_string());
                    if (!guid.has_value() || guid->is_null()) {
                        return invalid_args(std::format(
                          "args.entityRefs[{}].guid: '{}' is not a guid",
                          index,
                          guidText.as_string()
                        ));
                    }
                    entity = scene.find_guid(*guid);
                    if (entity.is_null()) {
                        return core::make_error(
                          protocol_error_code::ENTITY_NOT_FOUND,
                          std::format("args.entityRefs[{}].guid: no entity has the guid {}", index, *guid)
                        );
                    }
                }
                if (!resolved.set_pointer(pointer, entity.to_u64())) {
                    return internal(std::format("could not write the entity reference at '{}'", pointer));
                }
                ++index;
            }
            return resolved;
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A missing class leaves the scene writer only the marks. Match the actual field paths in the
        // patched component, including for a set of a single field whose relative pointer is empty.
        core::result<bool> mark_script_references(
          command_invocation &invocation,
          ecs::component_id id,
          std::string_view prefix,
          core::json::document &component
        ) {
            const auto refs = invocation.args["entityRefs"];
            const auto *runtime = invocation.context.scripting();
            if (refs.size() == 0 || runtime == nullptr || id != runtime->script_component_id()) {
                return false;
            }
            std::unordered_set<std::string> pointers = {};
            for (const auto ref : refs) {
                pointers.insert(std::format("{}{}", prefix, ref["pointer"].as_string()));
            }
            bool changed = false;
            const usize count = component.root()["scripts"].size();
            for (usize index = 0; index < count; ++index) {
                const auto entry = component.root()["scripts"][index];
                const auto hash = entry["hash"];
                const u64 key = hash.is_number() ? hash.as_u64() :
                  scripting::script_name_hash(entry["class"].as_string());
                if (runtime->classes().find(key) != nullptr) {
                    continue;
                }
                const auto names = entry["entityFields"];
                if (names.is_valid() && !names.is_array()) {
                    continue;   // Leave malformed marks for the serializer to refuse.
                }
                auto marked = names.is_array() ? core::json::document::from_value(names) :
                  core::json::document::array();
                const auto scriptPath = std::format("/scripts/{}/", index);
                const auto fieldsPath = scriptPath + "fields/";
                for (const auto [name, field] : entry["fields"].members()) {
                    if (name.empty()) {
                        continue;
                    }
                    const bool known = std::any_of(names.begin(), names.end(), [name](const auto item) {
                        return item.as_string() == name;
                    });
                    const auto escaped = core::str::replace_all(core::str::replace_all(name, "~", "~0"), "/", "~1");
                    const auto path = fieldsPath + escaped;
                    bool named = field.is_integer() && pointers.erase(path) != 0;
                    if (field.is_array()) {
                        // A new mark covers the entire list. A negative integer fails the unsigned
                        // conversion, so use a nonzero fallback to distinguish it from a null link.
                        bool other = false;
                        usize element = 0;
                        for (const auto item : field) {
                            if (item.is_integer() && pointers.erase(std::format("{}/{}", path, element)) != 0) {
                                named = true;
                            } else if (!item.is_integer() || item.as_u64(1) != ecs::NULL_ENTITY.to_u64()) {
                                other = true;
                            }
                            ++element;
                        }
                        if (named && other && !known) {
                            return invalid_args(std::format("args.entityRefs: name all non-null elements of {}", path));
                        }
                    }
                    if (named && !known) {
                        marked.push_back(name);
                    }
                }
                // A valid JSON pointer can still be impossible to mark, e.g. a numeric map key.
                // Only references into this missing entry must have matched a field or list slot.
                for (const auto &pointer : pointers) {
                    if (pointer == fieldsPath || pointer.starts_with(fieldsPath + "/")) {
                        return invalid_args(std::format("args.entityRefs: empty field name at '{}'", pointer));
                    }
                    if (pointer.starts_with(scriptPath)) {
                        return invalid_args(std::format("args.entityRefs: cannot mark script field at '{}'", pointer));
                    }
                }
                if (marked.root().size() > names.size()) {
                    if (!component.set_pointer(std::format("/scripts/{}/entityFields", index), marked)) {
                        return internal("could not mark the script's entity references");
                    }
                    changed = true;
                }
            }
            return changed;
        }
#endif

        /// <summary>
        /// Reads the current value at the path, writes the new one and returns the previous value. 'restoring'
        /// marks a write that puts back a value the entity held before (a rollback), which skips the name rule.
        /// </summary>
        core::result<core::json::document> apply_set(
          command_invocation &invocation,
          ecs::entity entity,
          const resolved_path &resolved,
          const core::json::value &value,
          bool restoring,
          core::json::document *previousRotation = nullptr,
          std::optional<core::json::document> *previousScript = nullptr
        ) {
            scene::scene &scene = invocation.context.scene();
            if (!scene.world().has_raw(entity, resolved.component)) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  std::format("{} has no '{}' component", access::describe_entity(scene, entity), resolved.typeName)
                );
            }
            CONJURE_TRY_ASSIGN(core::json::document current, access::read_component(scene, entity, resolved.component));
            CONJURE_TRY_ASSIGN(core::json::document previous, read_at(current.root(), resolved.reference));
            if (previousRotation != nullptr) {
                *previousRotation = core::json::document::from_value(current.root()["rotation"]);
            }
            if (resolved.reference.is_whole_component() && !value.is_object()) {
                return invalid_args(std::format(
                  "args.value: '{}' names a whole component; expected an object",
                  resolved.path.to_string()
                ));
            }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (previousScript != nullptr && !resolved.reference.is_whole_component() &&
                invocation.args["entityRefs"].size() != 0 && invocation.context.scripting() != nullptr &&
                resolved.component == invocation.context.scripting()->script_component_id()) {
                *previousScript = current;
            }
#else
            (void) previousScript;
#endif
            CONJURE_TRY(write_at(current, resolved.reference, value));
            // A missing partner reads as null. Writing that null on a different edit destroys
            // the old handle that Undo uses when the partner returns. Omission keeps it intact.
            const field_ref &edited = resolved.reference;
            if (!edited.is_whole_component() && edited.type != nullptr) {
                for (const auto &field : edited.type->fields) {
                    if (field.kind == core::reflect::field_kind::ENTITY && &field != edited.field &&
                      current.root()[field.name].is_null()) {
                        if (resolved.typeName == "conjure.physics.joint" && edited.pointer == "/toWorld" &&
                          value.as_bool()) {
                            continue; // Explicitly attaching to the world also clears a missing partner.
                        }
                        current.erase(field.name);
                    }
                }
            }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (previousScript != nullptr) {
                CONJURE_TRY_ASSIGN(
                  const bool marked,
                  mark_script_references(invocation, resolved.component, resolved.reference.pointer, current)
                );
                if (!marked) {
                    previousScript->reset();
                }
            }
#endif
            // Setting the name component renames the entity: entity.rename's rule applies, except while undo puts
            // back a name the entity already had.
            const core::json::value written = current.root()["value"];
            const bool renames = resolved.component == scene.ids().name && written.is_string();
            const bool snapshot = restoring || invocation.context.dispatcher().replaying();
            if (renames && !snapshot) {
                CONJURE_TRY(check_entity_name(written.as_string(), "args.value"));
            }
            auto source = snapshot ? access::write_source::SNAPSHOT : access::write_source::EDIT;
            if (!snapshot && resolved.component == scene.ids().localTransform &&
                resolved.reference.pointer.starts_with("/rotation")) {
                source = access::write_source::ROTATION_FIELD;
            }
            CONJURE_TRY(access::write_component(scene, entity, resolved.component, current.root(), source));
            return previous;
        }

        core::result<command_outcome> component_set_enabled(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            auto &world = scene.world();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "type"));
            CONJURE_TRY_ASSIGN(
              const auto id, access::resolve_component_type(context.components(), name, &invocation.errorDetails)
            );
            const auto index = invocation.args["script"];
            const auto value = invocation.args["enabled"];
            const std::string registered = access::component_name(context.components(), id);
            const bool script = registered == "conjure.scripting.script_component";
            if (!value.is_bool() || index.is_valid() != script) {
                return invalid_args("expected enabled and, only for scripts, a zero-based script index");
            }
            if (!world.has_raw(entity, id)) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  std::format("{} has no '{}' component", access::describe_entity(scene, entity), name)
                );
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            const bool enabled = value.as_bool();
            std::string title = ui::display::component_title(registered);
            bool previous = true;
            if (script) {
                CONJURE_TRY_ASSIGN(previous, switch_script(context, entity, index, enabled));
                title = std::format("Script {}", index.as_u64() + 1);
            } else {
                if (!context.components().info(id).is_switchable()) {
                    return invalid_args(std::format("{} can't be switched off", title));
                }
                previous = world.is_component_enabled(entity, id);
                if (previous != enabled) {
                    CONJURE_TRY(world.set_component_enabled(entity, id, enabled));
                }
            }
            command_outcome outcome = {};
            outcome.label = std::format("{} {}", enabled ? "Enable" : "Disable", title);
            outcome.result = core::json::object({{"guid", guid}, {"type", registered}, {"enabled", enabled}});
            if (previous == enabled) {
                outcome.skipRecording = true;
                return outcome;
            }
            auto args = core::json::object({{"entity", guid}, {"type", registered}, {"enabled", previous}});
            if (script) {
                args.set("script", index);
            }
            outcome.inverse = command_inverse{"component.set_enabled", args};
            args.set("enabled", enabled);
            outcome.replay = command_request{"component.set_enabled", std::move(args)};
            return outcome;
        }

        core::result<command_outcome> component_add(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view typeName, require_string(invocation.args, "type"));
            CONJURE_TRY_ASSIGN(
              const ecs::component_id id,
              access::resolve_component_type(context.components(), typeName, &invocation.errorDetails)
            );
            ecs::entity linkOwner = ecs::NULL_ENTITY;
            if (invocation.takingBack && id == scene.ids().prefabLink && invocation.args.contains("prefabOwner") &&
              !scene.world().has_raw(entity, id)) {
                const auto guid = core::uuid::parse(invocation.args["prefabOwner"].as_string()).value_or(core::uuid{});
                const auto owner = restored_prefab_owner(scene, entity, guid);
                if (!owner) {
                    return command_outcome{.skipRecording = true};
                }
                linkOwner = *owner;
            }
            const auto state = invocation.args["enabled"];
            const bool switchable = context.components().info(id).is_switchable();
            if (state.is_valid() && (!switchable || !state.is_bool())) {
                return invalid_args("enabled is a boolean for switchable components only");
            }
            const core::json::value given = invocation.args["value"];
            if (!context.dispatcher().replaying()) {
                if (auto bad = access::unknown_member(context.components().info(id), given)) {
                    return invalid_args("args.value" + *bad);
                }
            }
            const std::string registered = access::component_name(context.components(), id);
            const core::json::document empty = core::json::document::object();
            // A rendering-settings component that comes without a value (absent, null or not an object) starts as the
            // settings in effect, so adding it never changes the picture; an object, even {}, is taken as given.
            std::optional<core::json::document> seeded = std::nullopt;
            if (!given.is_object()) {
                seeded = seed_render_settings_value(context, registered);
            }
            const core::json::document &fallback = seeded.has_value() ? *seeded : empty;
            const core::json::value value = given.is_object() ? given : fallback.root();
            CONJURE_TRY_ASSIGN(core::json::document written, with_entity_refs(invocation, value));
            bool fitted = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (!invocation.takingBack && !context.dispatcher().replaying()) {
                CONJURE_TRY(fit_model_collider(context, entity, registered, written));
                fitted = written.root().size() != value.size();
            }
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            CONJURE_TRY(mark_script_references(invocation, id, "", written));
#endif
            // Settings in effect can carry an old enum number. A client patch through entityRefs is still an edit.
            const bool snapshot = context.dispatcher().replaying() ||
              (seeded.has_value() && invocation.args["entityRefs"].size() == 0);
            CONJURE_TRY(access::add_component(
              scene,
              entity,
              id,
              written.root().is_object() ? written.root() : empty.root(),
              snapshot ? access::write_source::SNAPSHOT : access::write_source::EDIT,
              state.as_bool(true),
              invocation.args["entity"].as_string()
            ));
            if (!linkOwner.is_null()) {
                scene.world().get<scene::prefab_link>(entity)->owner = linkOwner;
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            CONJURE_TRY_ASSIGN(const core::json::document stored, access::read_component(scene, entity, id));
            command_outcome outcome = {};
            outcome.label = std::format("Add {}", registered);
            outcome.result = core::json::object({{"guid", guid}, {"type", registered}, {"value", stored}});
            outcome.inverse = command_inverse{"component.remove", core::json::object({
              {"entity", guid},
              {"type", registered},
            })};
            command_request replay = {};
            replay.name = "component.add";
            const core::json::value refs = invocation.args["entityRefs"];
            if (refs.is_valid() && !fitted && id != scene.ids().localTransform) {
                // The stored value holds the ids of now: the redo resolves the guids again.
                replay.args = core::json::object({{"entity", guid}, {"type", registered}, {"value", value}});
                replay.args.set("entityRefs", refs);
            } else {
                replay.args = core::json::object({{"entity", guid}, {"type", registered}, {"value", stored}});
            }
            if (switchable) {
                outcome.result.set("enabled", state.as_bool(true));
                replay.args.set("enabled", state.as_bool(true));
            }
            outcome.replay = std::move(replay);
            return outcome;
        }

        core::result<command_outcome> component_remove(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view typeName, require_string(invocation.args, "type"));
            CONJURE_TRY_ASSIGN(
              const ecs::component_id id,
              access::resolve_component_type(context.components(), typeName, &invocation.errorDetails)
            );
            if (id == scene.ids().localTransform) {
                return invalid_args("the transform cannot be removed: every scene entity carries one");
            }
            // Only the paired replay may pass over a link its inverse could not restore.
            if (invocation.takingBack && id == scene.ids().prefabLink &&
              invocation.args.contains("removedPrefabOwner") && !scene.world().has_raw(entity, id)) {
                const auto guid = core::uuid::parse(invocation.args["removedPrefabOwner"].as_string());
                if (!restored_prefab_owner(scene, entity, guid.value_or(core::uuid{}))) {
                    return command_outcome{.skipRecording = true};
                }
            }
            CONJURE_TRY_ASSIGN(const core::json::document previous, access::read_component(scene, entity, id));
            const bool enabled = scene.world().is_component_enabled(entity, id);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (auto *remove = invocation.removeScript) {
                auto *runtime = context.scripting();
                if (runtime == nullptr || context.play().is_editing() || runtime->script_component_id() != id) {
                    return invalid_args("Cannot remove a running script here.");
                }
                // The preceding object's OnDestroy may have changed both the order and the values.
                // Its neighbour must still be the attachment chosen before any OnDestroy ran.
                const usize step = remove->removed.size();
                if (step >= remove->targets.size() || remove->targets[step].object != entity) {
                    return invalid_args("The script has gone away.");
                }
                const auto entries = runtime->scripts_of(entity);
                script_removal::prior_set before{.object = entity};
                scripting::script_entry_id target = {};
                for (const auto entry : entries) {
                    const auto *current = runtime->entry(entry);
                    if (current == nullptr) {
                        return invalid_args("The script has gone away.");
                    }
                    before.origins.push_back(current->playIndex);
                    before.identities.push_back(current->identity);
                    if (current->identity == remove->targets[step].identity) {
                        target = entry;
                    }
                }
                if (!target.is_valid()) {
                    return invalid_args("The script has gone away.");
                }
                CONJURE_TRY_ASSIGN(const std::string owner, guid_string(scene, entity));
                before.handle = target.setHandle;
                before.place = target.entryIndex;
                remove->removed.push_back(std::move(before));
                // Destroy even the last instance here. Removing the component first would
                // defer its OnDestroy until after the other objects had been processed.
                runtime->remove_script(entity, target);
                const auto type = access::component_name(context.components(), id);
                command_outcome removed = {};
                removed.label = "Remove script";
                removed.result = core::json::object({{"guid", owner}, {"type", type}});
                if (!runtime->scripts_of(entity).empty()) {
                    removed.inverse = command_inverse{"component.set", core::json::object({
                      {"entity", owner}, {"path", type}, {"value", previous},
                    })};
                } else {
                    if (scene.world().is_alive(entity) && scene.world().has_raw(entity, id)) {
                        CONJURE_TRY(access::remove_component(scene, entity, id));
                    }
                    removed.inverse = command_inverse{"component.add", core::json::object({
                      {"entity", owner}, {"type", type}, {"value", previous},
                    })};
                }
                return removed;
            }
#endif
            const auto owner = id == scene.ids().prefabLink ?
              scene.world().get<scene::prefab_link>(entity)->owner : ecs::NULL_ENTITY;
            CONJURE_TRY(access::remove_component(scene, entity, id));
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            const std::string registered = access::component_name(context.components(), id);
            command_outcome outcome = {};
            outcome.label = std::format("Remove {}", registered);
            outcome.result = core::json::object({{"guid", guid}, {"type", registered}});
            outcome.inverse = command_inverse{
              "component.add",
              core::json::object({{"entity", guid}, {"type", registered}, {"value", previous}}),
            };
            if (!owner.is_null()) {
                const auto recorded = guid_or_empty(scene, owner);
                outcome.inverse->args.set("prefabOwner", recorded);
                outcome.replay = command_request{"component.remove", core::json::object({
                  {"entity", guid}, {"type", registered}, {"removedPrefabOwner", recorded},
                })};
            }
            if (context.components().info(id).is_switchable()) {
                outcome.inverse->args.set("enabled", enabled);
            }
            return outcome;
        }

        // An explicit enum edit must be valid even if it re-sends an old, unknown number. A whole
        // Inspector document, on the other hand, can carry that number while changing another field.
        core::status check_number(const field_ref &field, const core::json::value &value) {
            if (field.kind == core::reflect::field_kind::ENUM && field.field != nullptr &&
                field.field->enumType != nullptr) {
                return access::check_enum_number(*field.field->enumType, value, field.path);
            }
            return core::status::success();
        }

        // Other is a reference and an intent. An explicit clear attaches to the world but
        // an archived missing object must remain Missing when an edit is undone.
        [[nodiscard]] bool joint_partner(const resolved_path &path) {
            return path.typeName == "conjure.physics.joint" && path.reference.pointer == "/other";
        }

        // A sparse patch never touched Other. Its inverse must leave a missing handle alone too.
        void keep_missing_partner(
          const resolved_path &path,
          const core::json::value &patch,
          core::json::document &inverse
        ) {
            if (path.typeName == "conjure.physics.joint" && path.reference.is_whole_component() &&
              !patch.contains("other") && inverse.root()["other"].is_null()) {
                inverse.erase("other");
            }
        }

        core::result<command_outcome> component_set(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            const core::json::value value = invocation.args["value"];
            if (!value.is_valid()) {
                return invalid_args("args.value: a value is required");
            }
            CONJURE_TRY_ASSIGN(const resolved_path resolved, resolve_path(invocation, pathText));
            // Normalisation can change all four coordinates of a rotation even for a one-coordinate edit.
            const scene::scene &scene = invocation.context.scene();
            const bool pose = resolved.component == scene.ids().localTransform;
            const bool rotation = pose && resolved.reference.pointer.starts_with("/rotation");
            const bool partner = joint_partner(resolved);
            core::json::document prior = {};
            CONJURE_TRY_ASSIGN(const core::json::document written, with_entity_refs(invocation, value));
            if (!invocation.context.dispatcher().replaying()) {
                const auto &info = invocation.context.components().info(resolved.component);
                if (auto bad = access::unknown_member(info, written.root(), resolved.reference)) {
                    return invalid_args("args.value" + *bad);
                }
                CONJURE_TRY(check_number(resolved.reference, written.root()));
            }
            // A newly marked leaf changed its entry's metadata too. Undo both together, keeping
            // the command's reported previous value and the replay relative to the original path.
            std::optional<core::json::document> previousScript = {};
            core::json::document previous = {};
            if (partner) {
                CONJURE_TRY_ASSIGN(const auto whole, resolve_path(invocation, resolved.typeName));
                const auto patch = core::json::object({{"other", written}});
                CONJURE_TRY_ASSIGN(const auto before, apply_set(invocation, entity, whole, patch.root(), false));
                previous = core::json::document::from_value(before.root()["other"]);
                prior = core::json::object({{"other", previous}, {"toWorld", before.root()["toWorld"]}});
            } else {
                CONJURE_TRY_ASSIGN(
                  previous,
                  apply_set(
                    invocation, entity, resolved, written.root(), false, rotation ? &prior : nullptr, &previousScript
                  )
                );
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(invocation.context.scene(), entity));
            const std::string path = resolved.path.to_string();
            command_outcome outcome = {};
            outcome.label = std::format("Set {}", path);
            outcome.result = core::json::object({{"guid", guid}, {"path", path}, {"previous", previous}});
            keep_missing_partner(resolved, written.root(), previous);
            const std::string savedPath = rotation ? std::format("{}.rotation", resolved.path.component()) : path;
            outcome.inverse = command_inverse{"component.set", core::json::object({
              {"entity", guid}, {"path", partner ? resolved.typeName : savedPath},
              {"value", partner || rotation ? prior : previous},
            })};
            if (previousScript.has_value()) {
                outcome.inverse->args.set("path", std::string_view(resolved.typeName));
                outcome.inverse->args.set("value", *previousScript);
            }
            if (rotation || (pose && resolved.reference.is_whole_component())) {
                CONJURE_TRY_ASSIGN(const auto actual, access::read_component(scene, entity, resolved.component));
                CONJURE_TRY_ASSIGN(const auto field, read_at(actual.root(), resolved.reference));
                outcome.result.set("value", field);
                outcome.result.set("rotation", actual.root()["rotation"]);
                outcome.replay = command_request{"component.set", core::json::object({
                  {"entity", guid},
                  {"path", savedPath},
                  {"value", rotation ? actual.root()["rotation"] : actual.root()},
                })};
            }
            return outcome;
        }

        struct planned {
            ecs::entity entity = {};
            core::json::value target = {};
            resolved_path resolved = {};
            core::json::document value = {};
            usize index = 0;      // the original input row survives merging and compaction

            [[nodiscard]] core::error failure(const scene::scene &scene, const core::error &error) const {
                return core::make_error(
                  classify_error(error),
                  std::format("args.sets[{}], {}: {}", index, access::describe_entity(scene, entity), error.message())
                );
            }

            template<typename T>
            [[nodiscard]] core::result<T> checked(const scene::scene &scene, core::result<T> result) const {
                if (!result.has_value()) {
                    return failure(scene, result.get_error());
                }
                return result;
            }
        };

        // A reflected write leaves omitted members and the tail of a fixed array alone. Keep those
        // values in the batch's copy too, including any unknown number an older file supplied.
        core::json::document patched_value(const core::json::value &before, const core::json::value &patch) {
            if (!patch.is_valid()) {
                return core::json::document::from_value(before);
            }
            if (before.is_object() && patch.is_object()) {
                auto result = core::json::document::object();
                for (const core::json::member field : before.members()) {
                    result.set(field.key, patched_value(field.item, patch[field.key]));
                }
                return result;
            }
            if (before.is_array() && patch.is_array()) {
                auto result = core::json::document::array();
                auto item = patch.begin();
                for (const core::json::value original : before) {
                    if (item == patch.end()) {
                        result.push_back(original);
                    } else {
                        result.push_back(patched_value(original, *item));
                        ++item;
                    }
                }
                return result;
            }
            return core::json::document::from_value(patch);
        }

        // Catch a bad enum even in the last item before an earlier item gets write access. A scalar
        // edit only needs the leaf's description. For a structured patch compare its leaves to the
        // previous values at that point of the batch, which may include an earlier edit of this component.
        core::status check_batch_enums(const scene::scene &scene, const std::vector<planned> &plan) {
            using core::reflect::field_kind;
            std::unordered_map<u64, std::unordered_map<u32, core::json::document>> copies = {};
            for (const planned &item : plan) {
                const field_ref &field = item.resolved.reference;
                if (field.type == nullptr || item.resolved.component == scene.ids().localTransform) {
                    continue;
                }
                if (field.kind != field_kind::ENUM && field.kind != field_kind::STRUCT &&
                    field.kind != field_kind::ARRAY && !field.is_whole_component()) {
                    continue;
                }
                CONJURE_TRY(item.checked(scene, check_number(field, item.value.root())));
                auto &components = copies[item.entity.to_u64()];
                auto [found, added] = components.try_emplace(item.resolved.component.value);
                core::json::document &current = found->second;
                if (added) {
                    CONJURE_TRY_ASSIGN(
                      current, item.checked(scene, access::read_component(scene, item.entity, item.resolved.component))
                    );
                }
                core::json::document next = current;
                CONJURE_TRY(item.checked(scene, write_at(next, field, item.value.root())));
                CONJURE_TRY(item.checked(scene, access::check_enum_fields(*field.type, next.root(), current.root())));
                // Only a legacy component can have an invalid number to carry forward. Once corrected,
                // an earlier value must not be allowed back in by a subsequent whole-component patch.
                if (!access::check_enum_fields(*field.type, current.root()).has_value()) {
                    current = patched_value(current.root(), next.root());
                }
            }
            return core::status::success();
        }

        // Match the component reader even for an unrelated infinite position or a NaN carried through a batch.
        core::result<core::json::document> pose_json(
          const ecs::component_info &info,
          const scene::local_transform &pose
        ) {
            core::json::writer out = {};
            CONJURE_TRY(ecs::write_component_json(info, &pose, out));
            return core::json::document::parse(out.finish());
        }

        // A gizmo or a protocol client can supply a quaternion one coordinate at a time. Its intermediate
        // values can even be zero. Compose edits in request order, then validate once before the first write.
        core::result<bool> stage_poses(command_invocation &invocation, std::vector<planned> &plan) {
            const scene::scene &scene = invocation.context.scene();
            const ecs::world &world = scene.world();
            const ecs::component_id id = scene.ids().localTransform;
            struct staged_pose {
                scene::local_transform pose = {};
                const scene::local_transform *original = nullptr;
                usize index = 0;
                bool whole = false;
                bool explicitRotation = false;
            };
            std::unordered_map<u64, staged_pose> poses = {};
            for (const planned &item : plan) {
                const field_ref &field = item.resolved.reference;
                if (item.resolved.component == id &&
                    (field.is_whole_component() || field.pointer.starts_with("/rotation"))) {
                    staged_pose &staged = poses[item.entity.to_u64()];
                    staged.whole = staged.whole || field.is_whole_component();
                    staged.explicitRotation = staged.explicitRotation || !field.is_whole_component();
                }
            }
            if (poses.empty()) {
                return false;
            }
            const ecs::component_info &info = world.registry().info(id);
            usize count = 0;
            for (planned &item : plan) {
                const auto found = poses.find(item.entity.to_u64());
                // The Play edit log tracks the inverse paths. A rotation-only edit must not pin scale or position.
                if (item.resolved.component == id && found != poses.end() &&
                    (found->second.whole || item.resolved.reference.pointer.starts_with("/rotation"))) {
                    staged_pose &staged = found->second;
                    const bool first = staged.original == nullptr;
                    if (first) {
                        staged.original = world.get<scene::local_transform>(item.entity);
                        if (staged.original == nullptr) {
                            return item.failure(scene, core::make_error(
                              protocol_error_code::COMPONENT_NOT_FOUND, "no local transform"
                            ));
                        }
                        staged.pose = *staged.original;
                        staged.index = count;
                    }
                    core::json::document patch = {};
                    if (item.resolved.reference.is_whole_component()) {
                        patch = std::move(item.value);
                    } else {
                        CONJURE_TRY_ASSIGN(patch, item.checked(scene, pose_json(info, staged.pose)));
                        CONJURE_TRY(item.checked(scene, write_at(patch, item.resolved.reference, item.value.root())));
                    }
                    const core::result<void> read = ecs::read_component_json(info, &staged.pose, patch.root());
                    if (!read.has_value()) {
                        return item.failure(scene, invalid_args(read.get_error().message()));
                    }
                    if (!first) {
                        continue;
                    }
                    const std::string path = staged.whole ? item.resolved.typeName :
                      std::format("{}.rotation", item.resolved.typeName);
                    CONJURE_TRY_ASSIGN(item.resolved, item.checked(scene, resolve_path(invocation, path)));
                }
                if (&plan[count] != &item) {
                    plan[count] = std::move(item);
                }
                ++count;
            }
            plan.resize(count);
            for (const auto &pair : poses) {
                const staged_pose &staged = pair.second;
                planned &item = plan[staged.index];
                CONJURE_TRY_ASSIGN(const auto pose, item.checked(scene, pose_json(info, staged.pose)));
                CONJURE_TRY_ASSIGN(
                  const scene::local_transform accepted,
                  item.checked(scene, access::read_pose(
                    info,
                    pose.root(),
                    staged.original,
                    staged.explicitRotation ? access::write_source::ROTATION_FIELD : access::write_source::EDIT
                  ))
                );
                CONJURE_TRY_ASSIGN(item.value, item.checked(scene, pose_json(info, accepted)));
                if (!staged.whole) {
                    item.value = core::json::document::from_value(item.value.root()["rotation"]);
                }
            }
            return true;
        }

        // A rod, a spring, and the partner pair can each pass through an invalid intermediate
        // state. Check each item's representation, then send just the touched members through
        // the normal joint rules once. Keep the first item's position among the other writes.
        core::status stage_joints(command_invocation &invocation, std::vector<planned> &plan) {
            struct staged_joint {
                usize count = 0;
                usize index = 0;
                core::json::document current = {};
            };
            std::unordered_map<u64, staged_joint> joints = {};
            for (const auto &item : plan) {
                if (item.resolved.typeName == "conjure.physics.joint") {
                    ++joints[item.entity.to_u64()].count;
                }
            }
            if (joints.empty()) {
                return core::status::success();
            }

            const auto &scene = invocation.context.scene();
            usize count = 0;
            for (auto &item : plan) {
                const auto found = joints.find(item.entity.to_u64());
                if (item.resolved.typeName == "conjure.physics.joint" && found->second.count > 1) {
                    auto &staged = found->second;
                    const bool first = !staged.current.root().is_object();
                    const auto id = item.resolved.component;
                    if (first) {
                        CONJURE_TRY_ASSIGN(
                          staged.current, item.checked(scene, access::read_component(scene, item.entity, id))
                        );
                        staged.index = count;
                    }
                    const auto &field = item.resolved.reference;
                    auto patch = core::json::document::object();
                    if (field.is_whole_component()) {
                        patch = std::move(item.value);
                    } else {
                        CONJURE_TRY(item.checked(scene, write_at(staged.current, field, item.value.root())));
                        // Joint fields have simple names. A coordinate edits its whole vector.
                        const std::string_view path(field.pointer);
                        const auto member = path.substr(1, path.find('/', 1) - 1);
                        patch.set(member, staged.current.root()[member]);
                    }
                    if (!invocation.context.dispatcher().replaying()) {
                        CONJURE_TRY(item.checked(scene, access::check_component(scene, item.entity, id, patch.root())));
                    }
                    if (first) {
                        CONJURE_TRY_ASSIGN(
                          item.resolved, item.checked(scene, resolve_path(invocation, item.resolved.typeName))
                        );
                        item.value = core::json::document::object();
                    }
                    auto &merged = first ? item.value : plan[staged.index].value;
                    for (const auto &[key, value] : patch.root().members()) {
                        const auto next = patched_value(staged.current.root()[key], value);
                        staged.current.set(key, next);
                        merged.set(key, next);
                    }
                    if (!first) {
                        continue;
                    }
                }
                if (&item != &plan[count]) {
                    plan[count] = std::move(item);
                }
                ++count;
            }
            plan.resize(count);
            return core::status::success();
        }

        core::result<command_outcome> apply_sets(command_invocation &invocation, const core::json::value &sets) {
            if (!sets.is_array() || sets.size() == 0) {
                return invalid_args("args.sets: expected a non-empty array of {entity, path, value}");
            }
            // Resolve everything before the first write (D4).
            std::vector<planned> plan = {};
            usize index = 0;
            for (const core::json::value entry : sets) {
                planned item = {};
                item.index = index;
                item.target = entry["entity"];
                const auto entity = resolve_entity(invocation, item.target);
                if (!entity.has_value()) {
                    const auto &error = entity.get_error();
                    return core::make_error(
                      classify_error(error), std::format("args.sets[{}].entity: {}", index, error.message())
                    );
                }
                item.entity = entity.value();
                const core::json::value pathValue = entry["path"];
                if (!pathValue.is_string()) {
                    return invalid_args(std::format("args.sets[{}].path: expected a string", index));
                }
                auto path = resolve_path(invocation, pathValue.as_string());
                if (!path.has_value()) {
                    const auto &error = path.get_error();
                    return core::make_error(
                      classify_error(error), std::format("args.sets[{}].path: {}", index, error.message())
                    );
                }
                item.resolved = std::move(path).value();
                const auto &scene = invocation.context.scene();
                if (!scene.world().has_raw(item.entity, item.resolved.component)) {
                    return core::make_error(
                      protocol_error_code::COMPONENT_NOT_FOUND,
                      std::format(
                        "args.sets[{}]: {} has no '{}' component", index,
                        access::describe_entity(scene, item.entity), item.resolved.typeName
                      )
                    );
                }
                const core::json::value value = entry["value"];
                if (!value.is_valid()) {
                    return invalid_args(std::format("args.sets[{}].value: a value is required", index));
                }
                if (!invocation.context.dispatcher().replaying()) {
                    const auto &info = invocation.context.components().info(item.resolved.component);
                    if (auto bad = access::unknown_member(info, value, item.resolved.reference)) {
                        return invalid_args(std::format("args.sets[{}].value{}", index, *bad));
                    }
                }
                if (joint_partner(item.resolved)) {
                    CONJURE_TRY_ASSIGN(item.resolved, resolve_path(invocation, item.resolved.typeName));
                    item.value = core::json::object({{"other", value}});
                } else {
                    item.value = core::json::document::from_value(value);
                }
                plan.push_back(std::move(item));
                ++index;
            }
            bool staged = false;
            if (!invocation.context.dispatcher().replaying()) {
                CONJURE_TRY(check_batch_enums(invocation.context.scene(), plan));
                CONJURE_TRY_ASSIGN(staged, stage_poses(invocation, plan));
            }
            CONJURE_TRY(stage_joints(invocation, plan));
            std::vector<core::json::document> previous = {};
            previous.reserve(plan.size());
            const auto rollback = [&]() {
                // The plan's handles and paths stay valid even when a write has moved a guid to another entity.
                for (usize done = previous.size(); done > 0; --done) {
                    const planned &item = plan[done - 1];
                    (void) apply_set(invocation, item.entity, item.resolved, previous[done - 1].root(), true);
                }
            };
            for (const planned &item : plan) {
                core::result<core::json::document> result =
                  apply_set(invocation, item.entity, item.resolved, item.value.root(), false);
                if (!result.has_value()) {
                    rollback();
                    return item.failure(invocation.context.scene(), result.get_error());
                }
                previous.push_back(std::move(result).value());
                keep_missing_partner(item.resolved, item.value.root(), previous.back());
            }
            // Undo also resolves every target up front. Use each entity's final guid for all its writes, even
            // when it held another guid halfway through a swap. Redo uses the original request.
            core::json::document inverseSets = core::json::document::array();
            for (usize done = plan.size(); done > 0; --done) {
                const planned &item = plan[done - 1];
                const core::result<std::string> guid = guid_string(invocation.context.scene(), item.entity);
                if (!guid.has_value()) {
                    rollback();
                    return core::error(guid.get_error());
                }
                inverseSets.push_back(core::json::object({
                  {"entity", guid.value()},
                  {"path", item.resolved.path.to_string()},
                  {"value", previous[done - 1]},
                }));
            }
            command_outcome outcome = {};
            // The History panel shows the label: a count reads as people read it ("Set 1 value").
            outcome.label = sets.size() == 1 ? std::string("Set 1 value") : std::format("Set {} values", sets.size());
            outcome.result = core::json::object({{"applied", sets.size()}});
            if (staged) {
                core::json::document replay = core::json::document::array();
                core::json::document rotations = core::json::document::array();
                for (const planned &item : plan) {
                    replay.push_back(core::json::object({
                      {"entity", item.target}, {"path", item.resolved.path.to_string()}, {"value", item.value},
                    }));
                    const field_ref &field = item.resolved.reference;
                    if (item.resolved.component == invocation.context.scene().ids().localTransform &&
                        (field.is_whole_component() || field.pointer == "/rotation")) {
                        const auto stored = field.is_whole_component() ? item.value.root()["rotation"] :
                          item.value.root();
                        rotations.push_back(core::json::object({{"entity", item.target}, {"rotation", stored}}));
                    }
                }
                outcome.result.set("rotations", rotations);
                outcome.replay = command_request{"component.set_many", core::json::object({{"sets", replay}})};
            }
            outcome.inverse = command_inverse{"component.set_many", core::json::object({{"sets", inverseSets}})};
            return outcome;
        }

        // Only the script component and its scripts array use the registry. Each array item selects
        // its own class, whose field types apply only inside that entry's fields object.
        struct script_scope {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            const scripting::script_class_registry *classes = nullptr;
            const scripting::script_class_info *entry = nullptr;
            const scripting::script_class_info *fields = nullptr;
#endif
        };

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const scripting::script_class_info *entry_class(
          const scripting::script_class_registry &classes,
          const core::json::value &entry
        ) {
            const auto hash = entry["hash"];
            return hash.is_number() ? classes.find(hash.as_u64()) : classes.find(entry["class"].as_string());
        }

        // Script fields are stored in opaque JSON. Their types come from the attached class, never the value
        // (a number might equally be a speed, an enum or a packed entity id).
        void describe_script_field(
          editor_context &context,
          const resolved_path &resolved,
          const core::json::value &component,
          core::json::document &result,
          script_scope &scope
        ) {
            const auto *runtime = context.scripting();
            const auto path = resolved.path.fields();
            if (runtime == nullptr || resolved.component != runtime->script_component_id()) {
                return;
            }
            if (path.empty() || (path.size() == 1 && path[0].name == "scripts" && !path[0].index.has_value())) {
                scope.classes = &runtime->classes();
                return;
            }
            if (path[0].name != "scripts" || !path[0].index.has_value() || path.size() > 3) {
                return;
            }
            const auto *type = entry_class(runtime->classes(), component["scripts"][*path[0].index]);
            if (path.size() == 1) {
                scope.entry = type;
                return;
            }
            if (path[1].name != "fields" || path[1].index.has_value()) {
                return;
            }
            if (path.size() == 2) {
                scope.fields = type;
                return;
            }
            const auto *field = type == nullptr ? nullptr : type->find_field(path[2].name);
            if (field == nullptr) {
                return;
            }
            using scripting::script_field_kind;
            script_field_kind kind = field->kind;
            if (path[2].index.has_value()) {
                if (kind == script_field_kind::LIST) {
                    kind = field->elementKind;
                } else if (kind == script_field_kind::VEC2 || kind == script_field_kind::VEC3 ||
                           kind == script_field_kind::VEC4 || kind == script_field_kind::QUAT ||
                           kind == script_field_kind::COLOR) {
                    kind = script_field_kind::FLOAT;
                } else {
                    return;
                }
            } else if (kind == script_field_kind::LIST) {
                result.set("elementKind", scripting::to_string(field->elementKind));
            }
            result.set("scriptKind", scripting::to_string(kind));
        }
#endif

        // Keep adjacent 64-bit integers distinct even above 2^53. Subtract the high and low words
        // separately so a small difference is exact, including across a word boundary.
        struct number_parts {
            f64 high = 0.0;
            f64 low = 0.0;
        };

        number_parts split_number(const core::json::value &number) {
            constexpr f64 WORD = 4294967296.0;
            if (!number.is_integer()) {
                const f64 value = number.as_f64();
                const f64 high = std::trunc(value / WORD) * WORD;
                return {high, value - high};
            }
            const i64 signedValue = number.as_i64();
            const bool negative = signedValue < 0;
            const u64 magnitude = negative ? static_cast<u64>(-(signedValue + 1)) + 1 : number.as_u64();
            const f64 sign = negative ? -1.0 : 1.0;
            return {sign * static_cast<f64>(magnitude >> 32) * WORD, sign * static_cast<f64>(magnitude & 0xffffffffu)};
        }

        using core::reflect::field_kind;

        bool single_precision(field_kind kind) {
            return kind == field_kind::F32 || kind == field_kind::VEC2 || kind == field_kind::VEC3 ||
              kind == field_kind::VEC4 || kind == field_kind::QUAT || kind == field_kind::MAT4 ||
              kind == field_kind::TRANSFORM;
        }

        bool script_single_precision(std::string_view kind) {
            return kind == "FLOAT" || kind == "COLOR" ||
              single_precision(core::reflect::parse_field_kind(kind).value_or(field_kind::COUNT));
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        script_scope script_member(const script_scope &parent, std::string_view name, field_kind &kind) {
            script_scope child = {};
            if (parent.classes != nullptr && name == "scripts") {
                child.classes = parent.classes;
            } else if (parent.entry != nullptr && name == "fields") {
                child.fields = parent.entry;
            } else if (parent.fields != nullptr) {
                const auto *field = parent.fields->find_field(name);
                if (field != nullptr) {
                    const auto item = field->kind == scripting::script_field_kind::LIST ?
                      field->elementKind : field->kind;
                    if (script_single_precision(scripting::to_string(item))) {
                        kind = field_kind::F32;
                    }
                }
            }
            return child;
        }
#endif

        // The command reads the same JSON as component.get. Follow reflected types inside a whole
        // component too. Use a work list for deeply nested JSON from custom serializers.
        bool matches_expected(
          const script_scope &scripts,
          const core::json::value &result,
          const field_ref &field,
          const core::json::value &expected,
          f64 tolerance
        ) {
            struct comparison {
                core::json::value actual = {};
                core::json::value wanted = {};
                field_kind kind = field_kind::COUNT;
                const core::reflect::type_info *type = nullptr;
                field_kind element = field_kind::COUNT;
                script_scope scope = {};
            };

            const auto *type = field.field != nullptr ? field.field->structType : field.type;
            const field_kind element = field.field != nullptr ? field.field->elementKind : field_kind::COUNT;
            comparison root = {result["value"], expected, field.kind, type, element, scripts};
            const auto script = result["scriptKind"].as_string();
            if (!script.empty()) {
                const auto kind = script == "LIST" ? result["elementKind"].as_string() : script;
                if (script_single_precision(kind)) {
                    root.kind = field_kind::F32;
                }
            }
            std::vector<comparison> pending = {root};
            while (!pending.empty()) {
                const auto [actual, wanted, kind, objectType, itemKind, scope] = pending.back();
                pending.pop_back();
                if (actual.is_number() && wanted.is_number()) {
                    if (single_precision(kind)) {
                        constexpr f32 INVALID = std::numeric_limits<f32>::quiet_NaN();
                        const f64 a = static_cast<f64>(actual.as_f32(INVALID));
                        const f64 b = static_cast<f64>(wanted.as_f32(INVALID));
                        if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a - b) > tolerance) {
                            return false;
                        }
                    } else {
                        const number_parts a = split_number(actual);
                        const number_parts b = split_number(wanted);
                        if (std::abs((a.high - b.high) + (a.low - b.low)) > tolerance) {
                            return false;
                        }
                    }
                } else if (actual.is_array() && wanted.is_array() && actual.size() == wanted.size()) {
                    const field_kind child = kind == field_kind::ARRAY ? itemKind : kind;
                    auto item = wanted.begin();
                    for (const auto value : actual) {
                        pending.push_back({value, *item, child, objectType});
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                        if (scope.classes != nullptr) {
                            pending.back().scope.entry = entry_class(*scope.classes, value);
                        }
#endif
                        ++item;
                    }
                } else if (actual.is_object() && wanted.is_object() && actual.size() == wanted.size()) {
                    // Match duplicate keys in occurrence order, as core::json::value equality does.
                    std::multimap<std::string_view, core::json::value> members = {};
                    for (const auto member : wanted.members()) {
                        members.emplace(member.key, member.item);
                    }
                    for (const auto member : actual.members()) {
                        const auto match = members.lower_bound(member.key);
                        if (match == members.end() || match->first != member.key) {
                            return false;
                        }
                        const auto *info = objectType != nullptr ? objectType->find_field(member.key) : nullptr;
                        if (info != nullptr) {
                            pending.push_back({member.item, match->second, info->kind, info->structType,
                              info->elementKind});
                        } else {
                            pending.push_back({member.item, match->second, kind});
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                            auto &child = pending.back();
                            child.scope = script_member(scope, member.key, child.kind);
#endif
                        }
                        members.erase(match);
                    }
                } else if (actual != wanted) {
                    return false;
                }
            }
            return true;
        }

        core::result<command_outcome> read_property(command_invocation &invocation, bool compare) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const resolved_path resolved, resolve_path(invocation, pathText));
            CONJURE_TRY_ASSIGN(
              const core::json::document current,
              access::read_component(scene, entity, resolved.component)
            );
            CONJURE_TRY_ASSIGN(const core::json::document value, read_at(current.root(), resolved.reference));
            // The script serializer produces an object even without a reflected C++ type.
            const bool script = resolved.reference.is_whole_component() &&
              resolved.typeName == "conjure.scripting.script_component";
            const auto kind = script ? core::reflect::field_kind::STRUCT : resolved.reference.kind;
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"value", value},
              {"type", resolved.typeName},
              {"path", resolved.path.to_string()},
              {"kind", core::reflect::to_string(kind)},
            });
            if (scene.world().registry().info(resolved.component).is_switchable()) {
                outcome.result.set("enabled", scene.world().is_component_enabled(entity, resolved.component));
            }
            script_scope scripts = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            describe_script_field(invocation.context, resolved, current.root(), outcome.result, scripts);
#endif
            if (compare) {
                const auto expected = invocation.args["expected"];
                const f64 tolerance = invocation.args["tolerance"].as_f64();
                if (!matches_expected(scripts, outcome.result.root(), resolved.reference, expected, tolerance)) {
                    invocation.errorDetails.set("actual", value);
                    invocation.errorDetails.set("expected", expected);
                    invocation.errorDetails.set("tolerance", tolerance);
                    return invalid_args(std::format("args.expected: '{}' does not match the expected value", pathText));
                }
            }
            return outcome;
        }

        core::result<command_outcome> component_list(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            std::vector<std::string> names = {};
            for (const ecs::component_id id : access::components_of(scene.world(), entity)) {
                names.push_back(access::component_name(context.components(), id));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"types", string_array(names)}, {"count", names.size()}});
            outcome.result.set("switchedOff", switched_off(context, entity));
            return outcome;
        }
    }

    core::result<command_outcome> set_component_values(command_invocation &invocation, const core::json::value &sets) {
        return apply_sets(invocation, sets);
    }

    core::json::document switched_off(editor_context &context, ecs::entity entity) {
        auto result = core::json::document::array();
        const auto &world = context.scene().world();
        for (const auto id : access::components_of(world, entity)) {
            const auto &info = context.components().info(id);
            if (info.is_switchable() && !world.is_component_enabled(entity, id)) {
                result.push_back(info.name.view());
            }
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (const auto *runtime = context.scripting()) {
            for (const auto id : access::scripts_of(context, entity)) {
                const auto *item = runtime->entry(id);
                if (item != nullptr && item->has_flag(scripting::script_entry_flags::SWITCHED_OFF)) {
                    result.push_back(static_cast<u32>(id.entryIndex));
                }
            }
        }
#endif
        return result;
    }

    core::result<bool> switch_script(
      editor_context &context, ecs::entity entity, const core::json::value &index, bool enabled
    ) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        auto *runtime = context.scripting();
        if (runtime != nullptr && index.is_integer()) {
            const auto entries = access::scripts_of(context, entity);
            const u64 number = index.as_u64(~u64{0});
            if (number < entries.size()) {
                const auto *item = runtime->entry(entries[static_cast<usize>(number)]);
                if (item != nullptr) {
                    const bool previous = !item->has_flag(scripting::script_entry_flags::SWITCHED_OFF);
                    if (context.editing_prefab()) {
                        const auto type = runtime->script_component_id();
                        CONJURE_TRY_ASSIGN(auto data, access::read_component(context.scene(), entity, type));
                        if (!data.set_pointer(std::format("/scripts/{}/enabled", number), enabled)) {
                            return invalid_args("Cannot change the script switch.");
                        }
                        CONJURE_TRY(access::write_component(context.scene(), entity, type, data.root()));
                    } else {
                        CONJURE_TRY(runtime->set_entry_enabled(entity, static_cast<u32>(number), enabled));
                    }
                    return previous;
                }
            }
        }
#else
        (void) context;
        (void) entity;
        (void) index;
        (void) enabled;
#endif
        return invalid_args("script: expected the zero-based index of a script on this entity");
    }

    void register_component_commands(command_registry &registry) {
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        const std::string entityRefs =
          R"({"type":"array","description":"entity references of a form the component's serializer owns (the )"
          R"(script component's packed ids): each pointer of value, relative to it, becomes the packed id of the )"
          R"(entity carrying the guid when the command runs (null: the null entity), its redo included",)"
          R"("items":{"type":"object","properties":{"pointer":{"type":"string"},"guid":{"type":["string","null"]}},)"
          R"("required":["pointer","guid"]}})";
        add_command(
          registry,
          make_command(
            "component.set_enabled",
            "Turn Component On or Off",
            "Changes one component's own switch. For scripts, supply the zero-based entry index in script.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"type":{{"type":"string"}},)"
              R"("script":{{"type":"integer","minimum":0}},"enabled":{{"type":"boolean"}}}},)"
              R"("required":["entity","type","enabled"]}})", entityRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"type":{"type":"string"},)"
            R"("enabled":{"type":"boolean"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &component_set_enabled
          )
        );
        add_command(
          registry,
          make_command(
            "component.add",
            "Add Component",
            "Adds a component (by registered name or alias) with an optional initial value. Without one (absent or "
            "null) the component has its defaults, except render_settings, which starts as the scene-level rendering "
            "settings in effect (all four groups) with priority 0, and post_process, which starts with the "
            "post-process and SSAO groups in effect. post_process_volume starts with their values. "
            "All override flags start off, so adding one never changes the picture. entity.create and "
            "entity.create_many seed the same way while the engine publishes rendering defaults. Otherwise "
            "the component starts with its type's defaults.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"type":{{"type":"string"}},)"
              R"("enabled":{{"type":"boolean","description":"Own switch, on by default for switchable types"}},)"
              R"("value":{{"type":["object","null"],)"
              R"("additionalProperties":true}},"entityRefs":{}}},)"
              R"("required":["entity","type"]}})",
              entityRef,
              entityRefs
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"type":{"type":"string"},)"
            R"("enabled":{"type":"boolean"},)"
            R"("value":{"type":"object","additionalProperties":true},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &component_add
          )
        );
        add_command(
          registry,
          make_command(
            "component.remove",
            "Remove Component",
            "Removes a component (undo restores its value).",
            std::format(R"({{"type":"object","properties":{{"entity":{},"type":{{"type":"string"}}}},)"
            R"("required":["entity","type"]}})", entityRef),
            R"({"type":"object","properties":{"guid":{"type":"string"},"type":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::DELETES,
            &component_remove
          )
        );
        add_command(
          registry,
          make_command(
            "component.set",
            "Change Component Value",
            "Sets a property by reflection path (\"transform.position.x\"); a bare type name replaces the whole "
            "component.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"path":{{"type":"string"}},"value":{{}},)"
              R"("entityRefs":{}}},"required":["entity","path","value"]}})",
              entityRef,
              entityRefs
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"path":{"type":"string"},"previous":{},)"
            R"("value":{},"rotation":{"type":"array","items":{"type":["number","string","null"]}},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &component_set
          )
        );
        add_command(
          registry,
          make_command(
            "component.set_many",
            "Change Component Values",
            "Sets several properties at once as one undo entry (all or nothing).",
            std::format(
              R"({{"type":"object","properties":{{"sets":{{"type":"array","items":{{"type":"object","properties":)"
              R"({{"entity":{},"path":{{"type":"string"}},"value":{{}}}},"required":["entity","path","value"]}}}}}},)"
              R"("required":["sets"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"applied":{"type":"integer"},"rotations":{"type":"array",)"
            R"("items":{"type":"object"}},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            [](command_invocation &invocation) { return set_component_values(invocation, invocation.args["sets"]); }
          )
        );
        add_command(
          registry,
          make_command(
            "component.get",
            "Get Component",
            "Reads a property (or a whole component) by reflection path. For fields of loaded scripts, scriptKind "
            "uses the names from script.list and elementKind describes a list's items. kind stays the reflection kind.",
            std::format(R"({{"type":"object","properties":{{"entity":{},"path":{{"type":"string"}}}},)"
            R"("required":["entity","path"]}})", entityRef),
            R"({"type":"object","properties":{"value":{},"type":{"type":"string"},"path":{"type":"string"},)"
            R"("enabled":{"type":"boolean"},"kind":{"type":"string"},"scriptKind":{"type":"string"},)"
            R"("elementKind":{"type":"string"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            [](command_invocation &invocation) { return read_property(invocation, false); }
          )
        );
        add_command(
          registry,
          make_command(
            "component.expect",
            "Check Component Value",
            "Reads like component.get. Fails with INVALID_ARGS and details.actual and details.expected on a mismatch. "
            "Numbers compare at the field's precision with an optional absolute tolerance (default 0).",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"path":{{"type":"string"}},"expected":{{}},)"
              R"("tolerance":{{"type":"number","minimum":0}}}},"required":["entity","path","expected"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"value":{},"type":{"type":"string"},"path":{"type":"string"},)"
            R"("enabled":{"type":"boolean"},"kind":{"type":"string"},"scriptKind":{"type":"string"},)"
            R"("elementKind":{"type":"string"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            [](command_invocation &invocation) { return read_property(invocation, true); }
          )
        );
        add_command(
          registry,
          make_command(
            "component.list",
            "List Components",
            "The editable component types an entity carries.",
            std::format(R"({{"type":"object","properties":{{"entity":{}}},"required":["entity"]}})", entityRef),
            R"({"type":"object","properties":{"types":{"type":"array"},"count":{"type":"integer"},)"
            R"("switchedOff":{"type":"array"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &component_list
          )
        );
    }
}
