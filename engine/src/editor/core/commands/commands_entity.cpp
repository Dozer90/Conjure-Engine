#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/component_access.h"
#include "editor/core/object_commands.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/prefab_view.h"
#include "editor/core/scene_view_items.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/ecs/world.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/scene/hierarchy.h"
#endif

#include "conjure/core/reflect/json_conversion.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/transform_system.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// entity.* (docs/design/04_editor.md 3.6, 4.4): creation (single and bulk), destruction with subtree
// restore as inverse, duplication, renaming, reparenting, enabling, transforms and the queries.

namespace conjure::editor::support {

    namespace {
        constexpr u32 MAX_CREATE_MANY = 100000;

        // This file builds without the renderer too, where all three ids stay invalid.
        constexpr core::string_id RENDER_SETTINGS_TYPE("conjure.renderer.render_settings");
        constexpr core::string_id POST_PROCESS_TYPE("conjure.renderer.post_process");
        constexpr core::string_id VOLUME_TYPE("conjure.renderer.post_process_volume");

        /// <summary>
        /// The seeds one entity.create or entity.create_many has computed for a rendering settings
        /// component given without a value (render-settings design 2.5). A seed is the scene-level resolution in effect
        /// with every override flag false, so a seed never changes what the next one reads; what can is a change to
        /// which render_settings wins (changes_scene_winner), after which apply_components clears all slots.
        /// entity.create_many gives every copy its initial guid before any override is applied, so a command of 100000
        /// overrides seeds once per slot unless its overrides change a winner.
        /// </summary>
        struct seed_memo {
            ecs::component_id renderSettingsId = {};
            ecs::component_id postProcessId = {};
            ecs::component_id volumeId = {};
            std::optional<core::json::document> renderSettings = std::nullopt;
            std::optional<core::json::document> postProcess = std::nullopt;
            std::optional<core::json::document> volume = std::nullopt;
        };

        /// <summary>
        /// An empty memo for the components the context registers.
        /// </summary>
        seed_memo make_seed_memo(const editor_context &context) {
            seed_memo memo = {};
            memo.renderSettingsId = context.components().find(RENDER_SETTINGS_TYPE);
            memo.postProcessId = context.components().find(POST_PROCESS_TYPE);
            memo.volumeId = context.components().find(VOLUME_TYPE);
            return memo;
        }

        /// <summary>
        /// Forgets all seeds, so the next one reads the settings in effect again.
        /// </summary>
        void clear_seeds(seed_memo &memo) {
            memo.renderSettings.reset();
            memo.postProcess.reset();
            memo.volume.reset();
        }

        /// <summary>
        /// The seed component.add would give a new component of type 'id' that came without a value, from the memo or
        /// computed into it; nullptr for any other type, in a build without the renderer and while the engine has
        /// published no rendering defaults.
        /// </summary>
        const core::json::document *memo_seed(editor_context &context, seed_memo &memo, ecs::component_id id) {
            std::optional<core::json::document> *slot = nullptr;
            if (id == memo.renderSettingsId) {
                slot = &memo.renderSettings;
            } else if (id == memo.postProcessId) {
                slot = &memo.postProcess;
            } else if (id == memo.volumeId) {
                slot = &memo.volume;
            }
            if (slot == nullptr) {
                return nullptr;
            }
            if (!slot->has_value()) {
                *slot = seed_render_settings_value(context, access::component_name(context.components(), id));
            }
            return slot->has_value() ? &slot->value() : nullptr;
        }

        /// <summary>
        /// Whether a component of type 'id' just added to or written on 'entity' ('item' as the client gave it) can
        /// change which render_settings wins, and so what the next seed reads: a render_settings given as an object
        /// may override a group, and a disabled, inactive or guid component on an entity holding a render_settings
        /// takes it out of the scene's candidates or moves its tie-break. A seeded render_settings cannot (its
        /// override flags are false), nor can {} written over one the entity has.
        /// </summary>
        bool changes_scene_winner(
          const scene::scene &scene,
          const seed_memo &memo,
          ecs::entity entity,
          ecs::component_id id,
          const core::json::value &item
        ) {
            if (id == memo.renderSettingsId) {
                return item.is_object();
            }
            const scene::scene_component_ids &ids = scene.ids();
            const bool candidacy = id == ids.disabled || id == ids.inactive || id == ids.guid;
            return candidacy && memo.renderSettingsId.is_valid() &&
              scene.world().has_raw(entity, memo.renderSettingsId);
        }

        /// <summary>
        /// Adds the components of a {type: json} object to an entity in member order; one it already has (the
        /// transform, or a shared component an override names again) is written in place. A render_settings,
        /// post_process or post_process_volume added without a value is seeded as component.add seeds it,
        /// from the settings in effect when it is added, so one listed after a render_settings that overrides a group
        /// takes that group. 'seeded' receives {key: value} with the client's key for each such component added
        /// without a value: the seed, or {} when nothing was seeded (the type's defaults, as given), so a redo that
        /// applies them puts back the same values; it stays nullopt when there is none.
        /// </summary>
        core::result<void> apply_components(
          command_invocation &invocation,
          ecs::entity entity,
          const core::json::value &components,
          seed_memo &memo,
          std::optional<core::json::document> &seeded,
          std::span<const ecs::component_id> off = {}
        ) {
            if (!components.is_valid()) {
                return core::result<void>::success();
            }
            if (!components.is_object()) {
                return invalid_args("args.components: expected {type: value}");
            }
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            const core::json::document emptyObject = core::json::document::object();
            for (const core::json::member entry : components.members()) {
                CONJURE_TRY_ASSIGN(
                  const ecs::component_id id,
                  access::resolve_component_type(context.components(), entry.key, &invocation.errorDetails)
                );
                const bool present = scene.world().has_raw(entity, id);
                const bool settingsType =
                  id == memo.renderSettingsId || id == memo.postProcessId || id == memo.volumeId;
                const bool seeds = !entry.item.is_object() && !present && settingsType;
                const core::json::document *seed = seeds ? memo_seed(context, memo, id) : nullptr;
                const core::json::document &fallback = seed != nullptr ? *seed : emptyObject;
                const core::json::value value = entry.item.is_object() ? entry.item : fallback.root();
                // The name component is another way to name the entity: the same rule as args.name applies.
                if (id == scene.ids().name && value["value"].is_string() && !context.dispatcher().replaying()) {
                    CONJURE_TRY(check_entity_name(value["value"].as_string(), "args.components.name.value"));
                }
                if (present) {
                    CONJURE_TRY(access::write_component(scene, entity, id, value));
                } else {
                    // A redo supplies the original seed as an object, even if the settings in effect changed.
                    const bool snapshot = seed != nullptr || (settingsType && context.dispatcher().replaying());
                    const auto source = snapshot ? access::write_source::SNAPSHOT : access::write_source::EDIT;
                    const bool enabled = std::find(off.begin(), off.end(), id) == off.end();
                    CONJURE_TRY(access::add_component(scene, entity, id, value, source, enabled));
                }
                if (seeds) {
                    if (!seeded.has_value()) {
                        seeded = core::json::document::object();
                    }
                    seeded->set(entry.key, value);
                }
                // A later seed must read the settings in effect after this component.
                if (changes_scene_winner(scene, memo, entity, id, entry.item)) {
                    clear_seeds(memo);
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// A copy of the {type: value} object 'components' with the value of every member 'seeded' names replaced
        /// by the one it holds, in the same member order.
        /// </summary>
        core::json::document with_seeds(const core::json::value &components, const core::json::document &seeded) {
            core::json::document rebuilt = core::json::document::object();
            for (const core::json::member entry : components.members()) {
                const core::json::value seed = seeded.root()[entry.key];
                rebuilt.set(entry.key, seed.is_valid() ? seed : entry.item);
            }
            return rebuilt;
        }

        core::result<ecs::entity> optional_parent(command_invocation &invocation, const core::json::value &reference) {
            if (!reference.is_valid() || reference.is_null()) {
                if (const auto *view = invocation.context.editing_prefab()) {
                    return view->root;
                }
                return ecs::NULL_ENTITY;
            }
            return resolve_entity(invocation, reference);
        }

        core::result<std::optional<core::uuid>> optional_guid(const core::json::value &value, std::string_view name) {
            if (!value.is_valid() || value.is_null()) {
                return std::optional<core::uuid>(std::nullopt);
            }
            if (!value.is_string()) {
                return invalid_args(std::format("args.{}: expected a uuid string", name));
            }
            const std::optional<core::uuid> guid = core::uuid::parse(value.as_string());
            if (!guid.has_value() || guid->is_null()) {
                return invalid_args(std::format("args.{}: '{}' is not a uuid", name, value.as_string()));
            }
            return guid;
        }

        std::string format_name(std::string_view format, u32 index) {
            const std::string number = std::to_string(index);
            if (format.find("{i}") == std::string_view::npos) {
                return std::format("{}_{}", format, number);
            }
            return core::str::replace_all(format, "{i}", number);
        }

        // Validate the component values before creating even the template. Destroying a rejected entity
        // afterwards would still stamp the columns of the other entities sharing its chunk.
        core::result<void> check_initial_values(
          command_invocation &invocation, const core::json::value &values, std::optional<usize> index = std::nullopt
        ) {
            // A replay has already passed preflight and may now include a seed with a legacy enum.
            if (!values.is_object() || invocation.context.dispatcher().replaying()) {
                return core::result<void>::success();
            }
            const auto &registry = invocation.context.components();
            for (const core::json::member entry : values.members()) {
                if (!entry.item.is_object()) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(
                  const ecs::component_id id,
                  access::resolve_component_type(registry, entry.key, &invocation.errorDetails)
                );
                if (auto bad = access::unknown_member(registry.info(id), entry.item)) {
                    const auto path = index ? std::format("args.overrides[{}]", *index) : "args.components";
                    return invalid_args(std::format("{}.{}{}", path, entry.key, *bad));
                }
                if (id == invocation.context.scene().ids().localTransform) {
                    CONJURE_TRY(access::read_pose(registry.info(id), entry.item, nullptr, access::write_source::EDIT));
                } else if (registry.info(id).reflection != nullptr) {
                    CONJURE_TRY(access::check_enum_fields(*registry.info(id).reflection, entry.item));
                }
            }
            return core::result<void>::success();
        }

        [[nodiscard]] core::error parent_failure(
          const core::error &failure, const scene::scene &scene, ecs::entity parent, std::string_view child
        ) {
            if (failure.is(scene::scene_error::HIERARCHY_TOO_DEEP)) {
                return invalid_args(std::format(
                  "args.parent: {} would be too deep under {}", child, access::describe_entity(scene, parent)
                ));
            }
            return wrap(failure);
        }

        core::result<command_outcome> entity_create(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            core::json::document expanded = {};
            auto args = invocation.args;
            if (args.contains("kind")) {
                CONJURE_TRY_ASSIGN(expanded, expand_kind(context, args));
                args = expanded.root();
            } else if (args.contains("position")) {
                return invalid_args("args.position requires a kind");
            } else if (args.contains("texture")) {
                return invalid_args("args.texture requires the sprite kind");
            }
            const std::string_view name = string_or(args, "name", "Entity");
            CONJURE_TRY(check_entity_name(name, "args.name"));
            CONJURE_TRY_ASSIGN(const ecs::entity parent, optional_parent(invocation, args["parent"]));
            CONJURE_TRY_ASSIGN(
              const std::optional<core::uuid> wantedGuid,
              optional_guid(args["guid"], "guid")
            );
            CONJURE_TRY_ASSIGN(const u32 index, u32_or(args, "index", scene::APPEND_CHILD));
            if (wantedGuid.has_value() && !scene.find_guid(*wantedGuid).is_null()) {
                return invalid_args(std::format("args.guid: {} is already in use", wantedGuid->to_string()));
            }
            CONJURE_TRY(check_initial_values(invocation, args["components"]));
            const auto switches = args["switchedOff"];
            std::vector<ecs::component_id> off = {};
            if (switches.is_valid() && !switches.is_array()) {
                return invalid_args("switchedOff must be an array of component names and script indices");
            }
            for (const auto item : switches) {
                if (item.is_integer()) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(
                  const auto id, access::resolve_component_type(context.components(), item.as_string())
                );
                if (!context.components().info(id).is_switchable()) {
                    return invalid_args(std::format("{} can't be switched off", item.as_string()));
                }
                off.push_back(id);
            }
            const core::result<ecs::entity> created = scene.create_entity(core::string_id(name), parent, index);
            if (!created.has_value()) {
                return parent_failure(created.get_error(), scene, parent, "a new object");
            }
            const ecs::entity entity = created.value();
            if (wantedGuid.has_value()) {
                const core::result<void> renamed = scene.set_guid(entity, *wantedGuid);
                if (!renamed.has_value()) {
                    (void) scene.destroy_now(entity);
                    return wrap(renamed.get_error());
                }
            }
            seed_memo memo = make_seed_memo(context);
            std::optional<core::json::document> seededComponents = std::nullopt;
            const core::result<void> applied =
              apply_components(invocation, entity, args["components"], memo, seededComponents, off);
            if (!applied.has_value()) {
                (void) scene.destroy_now(entity);
                return core::error(applied.get_error());
            }
            for (const auto id : off) {
                if (!scene.world().has_raw(entity, id)) {
                    (void) scene.destroy_now(entity);
                    return core::make_error(
                      protocol_error_code::COMPONENT_NOT_FOUND,
                      std::format("switchedOff: no '{}' component", context.components().info(id).name)
                    );
                }
            }
            for (const auto item : switches) {
                if (item.is_integer()) {
                    const auto changed = switch_script(context, entity, item, false);
                    if (!changed.has_value()) {
                        (void) scene.destroy_now(entity);
                        return core::error(changed.get_error());
                    }
                }
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));

            command_outcome outcome = {};
            outcome.label = std::format("Create '{}'", name);
            outcome.result = core::json::object({{"guid", guid}, {"name", name}});
            outcome.inverse = command_inverse{"entity.destroy", core::json::object({{"entity", guid}})};
            command_request replay = {};
            replay.name = "entity.create";
            replay.args = args.is_valid() ? core::json::document::from_value(
              args
            ) : core::json::document::object();
            replay.args.set("guid", guid);
            // The redo applies the values given, never a new seed.
            if (seededComponents.has_value()) {
                replay.args.set("components", with_seeds(args["components"], *seededComponents));
            }
            outcome.replay = std::move(replay);
            return outcome;
        }

        core::result<command_outcome> entity_create_many(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const u32 count, u32_or(invocation.args, "count", 0));
            if (count == 0 || count > MAX_CREATE_MANY) {
                return invalid_args(std::format("args.count: expected 1..{}", MAX_CREATE_MANY));
            }
            const std::string_view nameFormat = string_or(invocation.args, "nameFormat", "Entity_{i}");
            // {i} becomes digits, so the format decides whether every name is addressable.
            CONJURE_TRY(check_entity_name(nameFormat, "args.nameFormat"));
            CONJURE_TRY_ASSIGN(const ecs::entity parent, optional_parent(invocation, invocation.args["parent"]));
            const core::json::value overrides = invocation.args["overrides"];
            if (overrides.is_valid() && (!overrides.is_array() || overrides.size() > count)) {
                return invalid_args("args.overrides: expected an array with at most count entries");
            }
            const core::json::value guids = invocation.args["guids"];
            std::vector<core::uuid> wantedGuids = {};
            if (guids.is_valid()) {
                if (!guids.is_array() || guids.size() != count) {
                    return invalid_args("args.guids: expected exactly count uuids");
                }
                std::unordered_set<core::uuid> seen = {};
                seen.reserve(count);
                for (const core::json::value guidValue : guids) {
                    const std::optional<core::uuid> guid = core::uuid::parse(guidValue.as_string());
                    if (!guid.has_value() || guid->is_null()) {
                        return invalid_args(std::format("args.guids: '{}' is not a uuid", guidValue.as_string()));
                    }
                    if (!scene.find_guid(*guid).is_null()) {
                        return invalid_args(std::format("args.guids: {} is already in use", guid->to_string()));
                    }
                    if (!seen.insert(*guid).second) {
                        return invalid_args(std::format("args.guids: {} is listed twice", guid->to_string()));
                    }
                    wantedGuids.push_back(*guid);
                }
            }

            CONJURE_TRY(check_initial_values(invocation, invocation.args["components"]));
            usize patchIndex = 0;
            for (const core::json::value patch : overrides) {
                CONJURE_TRY(check_initial_values(invocation, patch, patchIndex));
                ++patchIndex;
            }
            // The template carries the shared components; every copy gets its own guid and name.
            const core::result<ecs::entity> templateCreated = scene.create_entity(core::string_id(nameFormat), parent);
            if (!templateCreated.has_value()) {
                return parent_failure(templateCreated.get_error(), scene, parent, "the new objects");
            }
            const ecs::entity templateEntity = templateCreated.value();
            seed_memo memo = make_seed_memo(context);
            std::optional<core::json::document> seededShared = std::nullopt;
            const core::result<void> applied = apply_components(
              invocation,
              templateEntity,
              invocation.args["components"],
              memo,
              seededShared
            );
            if (!applied.has_value()) {
                (void) scene.destroy_now(templateEntity);
                return core::error(applied.get_error());
            }
            std::vector<ecs::entity> created(count, ecs::NULL_ENTITY);
            const core::result<scene::instantiate_report> report = scene.create_entities(
              count,
              templateEntity,
              parent,
              created
            );
            (void) scene.destroy_now(templateEntity);
            if (!report.has_value()) {
                return wrap(report.get_error());
            }
            const usize overrideCount = overrides.is_valid() ? overrides.size() : 0;
            std::vector<std::optional<core::json::document>> seededOverrides(overrideCount);
            bool overrideSeeded = false;

            // Name and identify every copy before applying overrides. A guid decides a priority tie between
            // render_settings components, so each seed must see the guids in effect at that point in the command.
            std::vector<core::uuid> resultGuids = {};
            resultGuids.reserve(count);
            std::optional<core::error> failure = std::nullopt;
            for (u32 index = 0; index < count; ++index) {
                const ecs::entity entity = created[index];
                const core::result<void> named = scene.set_name(
                  entity,
                  core::string_id(format_name(nameFormat, index))
                );
                if (!named.has_value()) {
                    failure = wrap(named.get_error());
                    break;
                }
                if (!wantedGuids.empty()) {
                    const core::result<void> set = scene.set_guid(entity, wantedGuids[index]);
                    if (!set.has_value()) {
                        failure = wrap(set.get_error());
                        break;
                    }
                }
                const core::result<core::uuid> guid = scene.ensure_guid(entity);
                if (!guid.has_value()) {
                    failure = wrap(guid.get_error());
                    break;
                }
                resultGuids.push_back(guid.value());
            }
            // Replay starts with these guids. An earlier override can refer to one that a later override replaces.
            const core::json::document replayGuids = guid_array(resultGuids);
            if (overrideCount > 0 && !failure.has_value()) {
                // Walked in order: indexing a JSON array is linear, so overrides[index] would make this quadratic.
                usize index = 0;
                for (const core::json::value patch : overrides) {
                    if (patch.is_object()) {
                        const core::result<void> patched =
                          apply_components(invocation, created[index], patch, memo, seededOverrides[index]);
                        if (!patched.has_value()) {
                            failure = patched.get_error();
                            break;
                        }
                        // A guid component write rebinds the scene index. The reply and undo need the guid it kept.
                        const core::result<core::uuid> guid = scene.ensure_guid(created[index]);
                        if (!guid.has_value()) {
                            failure = wrap(guid.get_error());
                            break;
                        }
                        resultGuids[index] = guid.value();
                        overrideSeeded = overrideSeeded || seededOverrides[index].has_value();
                    }
                    ++index;
                }
            }
            if (failure.has_value()) {
                for (const ecs::entity entity : created) {
                    if (scene.contains(entity)) {
                        (void) scene.destroy_now(entity);
                    }
                }
                return *failure;
            }

            command_outcome outcome = {};
            // The History panel shows the label: a count reads as people read it ("Create 1 entity").
            outcome.label = count == 1 ? std::string("Create 1 entity") : std::format("Create {} entities", count);
            outcome.result = core::json::object({{"guids", guid_array(resultGuids)}, {"count", count}});
            outcome.inverse = command_inverse{"entity.destroy_many", core::json::object(
              {{"entities", guid_array(resultGuids)}}
            )};
            command_request replay = {};
            replay.name = "entity.create_many";
            replay.args = core::json::document::from_value(invocation.args);
            replay.args.set("guids", replayGuids);
            // The redo applies the values given, never a new seed.
            if (seededShared.has_value()) {
                replay.args.set("components", with_seeds(invocation.args["components"], *seededShared));
            }
            if (overrideSeeded) {
                core::json::document rebuilt = core::json::document::array();
                usize index = 0;
                for (const core::json::value patch : overrides) {
                    if (seededOverrides[index].has_value()) {
                        rebuilt.push_back(with_seeds(patch, *seededOverrides[index]));
                    } else {
                        rebuilt.push_back(patch);
                    }
                    ++index;
                }
                replay.args.set("overrides", rebuilt);
            }
            outcome.replay = std::move(replay);
            return outcome;
        }

        core::result<command_outcome> entity_destroy(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const std::string name = scene.name_of(entity).to_string();
            if (const auto *view = invocation.context.editing_prefab(); view && entity == view->root) {
                return invalid_args("The prefab must keep its root object.");
            }
            CONJURE_TRY_ASSIGN(command_inverse inverse, restore_inverse(scene, entity));
            inverse.links = capture_links(invocation.context, std::span(&entity, 1), std::span(&inverse, 1));
            carry_scene_text(invocation.context, inverse.links, std::span(&entity, 1));
            const u32 subtreeSize = scene.tree().subtree_size(entity);
            std::vector<core::uuid> removed = {};
            scene.tree().for_each_in_subtree(entity, [&](ecs::entity member) {
                const std::optional<core::uuid> guid = scene.guid_of(member);
                if (guid.has_value()) {
                    removed.push_back(*guid);
                }
            });
            const core::result<void> destroyed = scene.destroy_now(entity);
            if (!destroyed.has_value()) {
                return wrap(destroyed.get_error());
            }
            invocation.context.selection().remove(removed);
            command_outcome outcome = {};
            outcome.label = std::format("Destroy '{}'", name);
            outcome.result = core::json::object({{"destroyed", subtreeSize}});
            outcome.inverse = std::move(inverse);
            return outcome;
        }

        core::result<command_outcome> entity_destroy_many(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(
              const std::vector<ecs::entity> requested,
              entity_ref::resolve_many(invocation.args["entities"], scene, &invocation.errorDetails)
            );
            if (const auto *view = invocation.context.editing_prefab();
                view && std::ranges::find(requested, view->root) != requested.end()) {
                return invalid_args("The prefab must keep its root object.");
            }
            const std::vector<ecs::entity> outermostRoots = outermost(scene, requested);
            // The inverse is one editor.batch whose children run forwards: sorted by ascending sibling index,
            // every restore finds its lower siblings already in place and lands at its original position
            // even when surviving siblings sit between the destroyed ones. The positions of scene roots come
            // from one pass over scene.roots(), not one scan per root (undo of a bulk create lands here).
            const std::span<const scene::root_entry> sceneRoots = scene.roots();
            std::unordered_map<ecs::entity, u32> rootIndex = {};
            rootIndex.reserve(sceneRoots.size());
            for (usize index = 0; index < sceneRoots.size(); ++index) {
                rootIndex.emplace(sceneRoots[index].entity, static_cast<u32>(index));
            }
            std::vector<std::pair<u32, ecs::entity>> positioned = {};
            positioned.reserve(outermostRoots.size());
            for (const ecs::entity root : outermostRoots) {
                u32 position = scene::APPEND_CHILD;
                if (!scene.tree().parent_of(root).is_null()) {
                    position = scene.tree().sibling_index(root);
                } else {
                    const auto found = rootIndex.find(root);
                    if (found != rootIndex.end()) {
                        position = found->second;
                    }
                }
                positioned.emplace_back(position, root);
            }
            std::stable_sort(positioned.begin(), positioned.end(), [](const auto &left, const auto &right) {
                return left.first < right.first;
            });
            std::vector<ecs::entity> roots = {};
            roots.reserve(positioned.size());
            std::vector<command_inverse> inverses = {};
            inverses.reserve(positioned.size());
            for (const auto &[position, root] : positioned) {
                CONJURE_TRY_ASSIGN(command_inverse inverse, restore_inverse(scene, root, position));
                inverses.push_back(std::move(inverse));
                roots.push_back(root);
            }
            auto links = capture_links(invocation.context, roots, inverses);
            carry_scene_text(invocation.context, links, roots);
            std::vector<core::uuid> removed = {};
            u32 destroyed = 0;
            for (usize index = 0; index < roots.size(); ++index) {
                const ecs::entity root = roots[index];
                scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                    const std::optional<core::uuid> guid = scene.guid_of(member);
                    if (guid.has_value()) {
                        removed.push_back(*guid);
                    }
                });
                destroyed += scene.tree().subtree_size(root);
                const core::result<void> gone = scene.destroy_now(root);
                if (!gone.has_value()) {
                    // Every root was live a moment ago, so this is an engine fault; put the subtrees already
                    // destroyed back from their archives so the command leaves nothing behind (D4).
                    for (usize restoreIndex = 0; restoreIndex < index; ++restoreIndex) {
                        const core::result<ecs::entity> restored = apply_restore_inverse(scene, inverses[restoreIndex]);
                        if (!restored.has_value()) {
                            CONJURE_LOG_ERROR(
                              LOG_EDITOR,
                              "entity.destroy_many: rollback of a destroyed subtree failed: {}",
                              restored.get_error().message()
                            );
                        }
                    }
                    restore_links(invocation.context, links, true);
                    repair_links(invocation.context);
                    return internal(std::format(
                      "entity.destroy_many: destroying '{}' failed: {}",
                      scene.name_of(root).to_string(),
                      gone.get_error().message()
                    ));
                }
            }
            invocation.context.selection().remove(removed);
            command_outcome outcome = {};
            outcome.label = roots.size() == 1 ? std::string("Destroy 1 entity") :
              std::format("Destroy {} entities", roots.size());
            outcome.result = core::json::object({{"destroyed", destroyed}});
            outcome.inverse = command_inverse{"editor.batch", batch_args(inverses, "Restore entities")};
            outcome.inverse->links = std::move(links);
            return outcome;
        }

        core::result<command_outcome> entity_restore(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity parent, optional_parent(invocation, invocation.args["parent"]));
            CONJURE_TRY_ASSIGN(const u32 index, u32_or(invocation.args, "index", scene::APPEND_CHILD));
            if (invocation.context.editing_prefab()) {
                for (const auto row : invocation.args["archive"]["archive"]["entities"]) {
                    const auto copy = row["components"]["conjure.scene.prefab_instance"]["prefab"];
                    if (const auto child = core::uuid::parse(copy.as_string())) {
                        CONJURE_TRY(check_draft_child(invocation.context, *child));
                    }
                }
            }
            CONJURE_TRY_ASSIGN(ecs::entity root, restore_subtree(scene, invocation.args["archive"], parent, index));
            // A step of History brings the versions its entities show (prepare_copies). Everything else is taken
            // as made from the prefabs of now: a scene shows one version of a prefab, so its copies of that prefab
            // follow first, and the entities come in after them.
            if (!invocation.takingBack && !admit_copies(invocation.context, root)) {
                const core::result<void> gone = scene.destroy_now(root);
                if (!gone.has_value()) {
                    return wrap(gone.get_error());
                }
                CONJURE_TRY(invocation.context.prefab_following().follow(invocation.context));
                CONJURE_TRY_ASSIGN(root, restore_subtree(scene, invocation.args["archive"], parent, index));
                (void) admit_copies(invocation.context, root);
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, root));
            command_outcome outcome = {};
            outcome.label = std::format("Restore '{}'", scene.name_of(root).to_string());
            outcome.result = core::json::object({{"guid", guid}, {"entities", scene.tree().subtree_size(root)}});
            outcome.inverse = command_inverse{"entity.destroy", core::json::object({{"entity", guid}})};
            return outcome;
        }

        core::result<command_outcome> entity_duplicate(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity source, resolve_entity(invocation, invocation.args["entity"]));
            if (const auto *view = invocation.context.editing_prefab(); view && source == view->root) {
                return invalid_args("A prefab can have only one root object.");
            }
            CONJURE_TRY_ASSIGN(const u32 count, u32_or(invocation.args, "count", 1));
            if (count == 0 || count > MAX_CREATE_MANY) {
                return invalid_args(std::format("args.count: expected 1..{}", MAX_CREATE_MANY));
            }
            math::vec3 offset = math::vec3(0.0f);
            if (invocation.args.contains("offset")) {
                CONJURE_TRY_ASSIGN(offset, read_vec3(invocation.args["offset"], "args.offset"));
            }
            std::vector<ecs::entity> copies = {};
            std::vector<command_inverse> replays = {};
            const auto failed = [&](core::error error) -> core::result<command_outcome> {
                for (const ecs::entity made : copies) {
                    (void) scene.destroy_now(made);
                }
                return error;
            };
            for (u32 index = 0; index < count; ++index) {
                const core::result<ecs::entity> copy = scene.duplicate_subtree(source);
                if (!copy.has_value()) {
                    return failed(wrap(copy.get_error()));
                }
                copies.push_back(copy.value());
                if (offset != math::vec3(0.0f)) {
                    const std::optional<math::transform> local = scene.local_transform_of(copy.value());
                    if (local.has_value()) {
                        math::transform moved = *local;
                        moved.position += offset * static_cast<f32>(index + 1);
                        (void) scene.set_local_transform(copy.value(), moved);
                    }
                }
            }
            std::vector<core::uuid> guids = {};
            for (const ecs::entity copy : copies) {
                const auto guid = entity_ref::guid_of(scene, copy);
                if (!guid.has_value()) {
                    return failed(guid.get_error());
                }
                guids.push_back(guid.value());
                auto restore = restore_inverse(scene, copy);
                if (!restore.has_value()) {
                    return failed(restore.get_error());
                }
                keep_replay_links(scene, copy, restore.value());
                replays.push_back(std::move(restore).value());
            }
            // The archives only know where the parts hang today. Record where they wait before history
            // takes its copy, and publish no rows until every twin and its replay are ready.
            // A plain root can have a connected child. If the whole subtree is plain, skip both the
            // scene text copy and the full scene capture inside note_duplicate.
            const auto needsRows = [&]() {
                bool connected = false;
                scene.tree().for_each_in_subtree(source, [&](ecs::entity member) {
                    connected = connected || scene.world().has_raw(member, scene.ids().prefabLink) ||
                      scene.world().has_raw(member, scene.ids().prefabInstance);
                });
                return connected;
            };
            if (steps_go_by_text(invocation.context) && needsRows()) {
                auto kept = std::make_shared<scene::scene_text>(*invocation.context.kept_scene_text());
                const auto noted = scene::note_duplicate(
                  *kept, scene, source, copies, scene::published_prefabs(invocation.context.assets())
                );
                if (!noted.has_value()) {
                    return failed(wrap(noted.get_error()));
                }
                invocation.context.keep_scene_text(std::move(kept));
            }
            command_outcome outcome = {};
            outcome.label = std::format("Duplicate '{}'", scene.name_of(source).to_string());
            outcome.result = core::json::object({{"guids", guid_array(guids)}});
            outcome.inverse = command_inverse{"entity.destroy_many", core::json::object(
              {{"entities", guid_array(guids)}}
            )};
            // A Redo brings the duplicates back from their archives: with the versions of their prefabs they show.
            remember_creation(invocation.context, *outcome.inverse);
            carry_scene_text(invocation.context, outcome.inverse->links, copies);
            command_request replay = {};
            replay.name = "editor.batch";
            replay.args = batch_args(replays, "Duplicate");
            outcome.replay = std::move(replay);
            return outcome;
        }

        core::result<command_outcome> entity_rename(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            // Undo restores whatever name the entity had, also one a scene file or an import gave it that a
            // client could not send.
            if (!invocation.context.dispatcher().replaying()) {
                CONJURE_TRY(check_entity_name(name, "args.name"));
            }
            const std::string previous = scene.name_of(entity).to_string();
            const core::result<void> renamed = scene.set_name(entity, core::string_id(name));
            if (!renamed.has_value()) {
                return wrap(renamed.get_error());
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            command_outcome outcome = {};
            outcome.label = std::format("Rename '{}'", previous);
            outcome.result = core::json::object({{"guid", guid}, {"name", name}});
            outcome.inverse = command_inverse{"entity.rename", core::json::object({
              {"entity", guid},
              {"name", previous},
            })};
            return outcome;
        }

        // Decide against the old hierarchy, especially for a v1 link whose owner is implicit.
        // Nothing is removed until the move succeeds. An instance carried along keeps its own parts.
        std::vector<ecs::entity> departing_parts(const scene::scene &scene, ecs::entity root, ecs::entity parent) {
            std::vector<ecs::entity> parts = {};
            const auto &tree = scene.tree();
            const auto previous = tree.parent_of(root);
            if (previous == parent || scene::prefab::instance_root_of(scene, previous).is_null()) {
                return parts;
            }
            tree.for_each_in_subtree(root, [&](ecs::entity member) {
                const auto owner = scene::prefab::link_owner(scene, member);
                if (!owner.is_null() && owner != root && !tree.is_ancestor_of(root, owner) &&
                  owner != parent && !tree.is_ancestor_of(owner, parent)) {
                    parts.push_back(member);
                }
            });
            return parts;
        }

        void restore_departed_parts(scene::scene &scene, ecs::entity root, const core::json::value &parts) {
            ecs::command_buffer commands(scene.world());
            for (const auto row : parts) {
                const auto id = core::uuid::parse(row["entry"].as_string());
                const auto asset = core::uuid::parse(row["assetGuid"].as_string());
                if (!id || !asset) {
                    continue;
                }
                const auto member = scene.find_guid(*id);
                if (member != root && !scene.tree().is_ancestor_of(root, member)) {
                    continue;
                }
                const auto owner = core::uuid::parse(row["owner"].as_string());
                const scene::prefab_link link{*asset, owner ? scene.find_guid(*owner) : ecs::NULL_ENTITY};
                commands.add<scene::prefab_link>(member, link);
            }
            (void) scene.world().flush(commands);
        }

        core::result<command_outcome> entity_set_parent(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const ecs::entity parent, optional_parent(invocation, invocation.args["parent"]));
            if (const auto *view = invocation.context.editing_prefab(); view && entity == view->root) {
                return invalid_args("The prefab root cannot have a parent.");
            }
            const bool keepWorld = bool_or(invocation.args, "keepWorld", true);
            CONJURE_TRY_ASSIGN(const u32 index, u32_or(invocation.args, "index", scene::APPEND_CHILD));
            std::optional<math::transform> wantedLocal = std::nullopt;
            if (invocation.args.contains("localTransform")) {
                const auto local = invocation.args["localTransform"];
                // History holds a complete local snapshot, including any non-finite coordinates.
                if (invocation.context.dispatcher().replaying()) {
                    CONJURE_TRY_ASSIGN(wantedLocal, local.to<math::transform>());
                } else {
                    CONJURE_TRY_ASSIGN(wantedLocal, read_transform(local, "args.localTransform", math::transform()));
                }
            }
            const ecs::entity previousParent = scene.tree().parent_of(entity);
            const u32 previousIndex = tree_position(scene, entity);
            const std::optional<math::transform> previousLocal = scene.local_transform_of(entity);
            const scene::reparent_mode mode =
              keepWorld ? scene::reparent_mode::KEEP_WORLD : scene::reparent_mode::KEEP_LOCAL;
            const auto departing = departing_parts(scene, entity, parent);
            const core::result<void> moved = scene.set_parent(entity, parent, mode, index);
            if (!moved.has_value()) {
                const auto &failure = moved.get_error();
                const auto child = access::describe_entity(scene, entity, invocation.args["entity"].as_string());
                if (failure.is(scene::scene_error::SELF_PARENT)) {
                    return invalid_args(std::format("args.parent: {} cannot be its own parent", child));
                }
                if (failure.is(scene::scene_error::HIERARCHY_CYCLE)) {
                    const auto target = access::describe_entity(scene, parent, invocation.args["parent"].as_string());
                    return invalid_args(std::format("args.parent: {} is a descendant of {}", target, child));
                }
                return parent_failure(failure, scene, parent, child);
            }
            if (wantedLocal.has_value() && previousLocal.has_value()) {
                CONJURE_TRY(scene.set_local_transform(entity, *wantedLocal));
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            core::json::document inverseArgs = core::json::object({
              {"entity", guid},
              {"keepWorld", false},
              {"index", previousIndex},
            });
            if (!departing.empty()) {
                ecs::command_buffer commands(scene.world());
                auto parts = core::json::document::array();
                for (const auto member : departing) {
                    const auto *link = scene.world().get<scene::prefab_link>(member);
                    parts.push_back(core::json::object({
                      {"entry", guid_or_empty(scene, member)}, {"assetGuid", link->assetGuid.to_string()},
                      {"owner", guid_or_empty(scene, link->owner)}
                    }));
                    commands.remove<scene::prefab_link>(member);
                }
                (void) scene.world().flush(commands);
                inverseArgs.set("departedParts", parts);
            }
            if (invocation.takingBack && invocation.args.contains("departedParts")) {
                restore_departed_parts(scene, entity, invocation.args["departedParts"]);
            }
            if (previousParent.is_null()) {
                inverseArgs.set_null("parent");
            } else {
                inverseArgs.set("parent", guid_or_empty(scene, previousParent));
            }
            if (previousLocal.has_value()) {
                inverseArgs.set("localTransform", transform_json(*previousLocal));
            }
            command_outcome outcome = {};
            outcome.label = std::format("Reparent '{}'", scene.name_of(entity).to_string());
            outcome.result = core::json::object({{"guid", guid}});
            // A root answers parent null, as entity.get does.
            if (parent.is_null()) {
                outcome.result.set_null("parent");
            } else {
                outcome.result.set("parent", guid_or_empty(scene, parent));
            }
            outcome.inverse = command_inverse{"entity.set_parent", std::move(inverseArgs)};
            if (wantedLocal.has_value() || invocation.args.contains("departedParts")) {
                auto replay = core::json::document::from_value(invocation.args);
                // Only our inverse can supply these links. Never promote client arguments on Redo.
                (void) replay.erase("departedParts");
                if (wantedLocal.has_value()) {
                    replay.set("localTransform", transform_json(*wantedLocal));
                }
                outcome.replay = command_request{"entity.set_parent", std::move(replay)};
            }
            return outcome;
        }

        core::result<command_outcome> entity_set_enabled(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const core::json::value enabledValue = invocation.args["enabled"];
            if (!enabledValue.is_bool()) {
                return invalid_args("args.enabled: expected a boolean");
            }
            const bool previous = scene.is_enabled(entity);
            CONJURE_TRY(scene.set_enabled(entity, enabledValue.as_bool()));
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            command_outcome outcome = {};
            outcome.label = std::format(
              "{} '{}'",
              enabledValue.as_bool() ? "Enable" : "Disable",
              scene.name_of(entity).to_string()
            );
            outcome.result = core::json::object({{"guid", guid}, {"enabled", enabledValue.as_bool()}});
            outcome.inverse = command_inverse{"entity.set_enabled", core::json::object({
              {"entity", guid},
              {"enabled", previous},
            })};
            return outcome;
        }

        /// <summary>
        /// A non-uniform scale and a descendant's rotation need to be undone in order. Walk back from
        /// world space through each local transform, starting at the root and skipping gaps in the chain.
        /// </summary>
        math::vec3 position_in_parent_space(const scene::scene &scene, ecs::entity parent, math::vec3 point) noexcept {
            std::array<const scene::local_transform *, scene::MAX_HIERARCHY_DEPTH> ancestors = {};
            usize depth = 0;
            while (!parent.is_null() && depth < ancestors.size()) {
                ancestors[depth] = scene.world().get<scene::local_transform>(parent);
                ++depth;
                parent = scene.tree().parent_of(parent);
            }
            while (depth > 0) {
                --depth;
                const scene::local_transform *local = ancestors[depth];
                if (local != nullptr) {
                    point = local->to_transform().inverse_transform_point(point);
                }
            }
            return point;
        }

        // The public entity.set_transform schema accepts only numbers. A local snapshot can also
        // contain the ECS spellings for infinities and NaN. Restore those through the component path.
        command_inverse transform_step(const std::string &guid, core::json::document local) {
            for (const auto member : local.root().members()) {
                for (const auto coordinate : member.item) {
                    if (!coordinate.is_number()) {
                        return command_inverse{"component.set", core::json::object({
                          {"entity", guid}, {"path", "transform"}, {"value", local},
                        })};
                    }
                }
            }
            local.set("entity", guid);
            local.set("space", "local");
            return command_inverse{"entity.set_transform", std::move(local)};
        }

        core::result<command_outcome> entity_set_transform(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const std::string_view space = string_or(invocation.args, "space", "local");
            const ecs::world &seen = scene.world();
            const auto *current = seen.get<scene::local_transform>(entity);
            if (current == nullptr) {
                return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND, "the entity has no transform");
            }
            const math::transform previousLocal = current->to_transform();
            CONJURE_TRY_ASSIGN(
              math::transform next,
              read_transform(invocation.args, "args", previousLocal, invocation.context.dispatcher().replaying())
            );
            const ecs::entity parent = scene.tree().parent_of(entity);
            const bool worldToLocal = space == "world" && !parent.is_null();
            if (worldToLocal && invocation.args.contains("position")) {
                next.position = position_in_parent_space(scene, parent, next.position);
            }
            // Only convert supplied fields. In particular, a move must not renormalise a stored rotation.
            const bool convertRotation = worldToLocal && invocation.args.contains("rotation");
            const bool convertScale = worldToLocal && invocation.args.contains("scale");
            if (convertRotation || convertScale) {
                const math::transform parentInverse = scene::compute_world_transform(scene, parent).inverse();
                if (convertRotation) {
                    const math::quat local = parentInverse.rotation * next.rotation;
                    const auto stored = scene::storable_rotation(local);
                    if (!stored.has_value()) {
                        return invalid_args(std::format(
                          "local rotation ({}, {}, {}, {}) is unusable", local.x, local.y, local.z, local.w
                        ));
                    }
                    next.rotation = *stored;
                }
                if (convertScale) {
                    next.scale *= parentInverse.scale;
                }
            }
            CONJURE_TRY(scene.set_local_transform(entity, next));
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            const math::transform resulting = scene.local_transform_of(entity).value_or(previousLocal);
            command_outcome outcome = {};
            outcome.label = std::format("Transform '{}'", scene.name_of(entity).to_string());
            auto local = transform_json(resulting);
            outcome.result = core::json::object({{"guid", guid}, {"local", local}});
            outcome.inverse = transform_step(guid, transform_json(previousLocal));
            if (invocation.args.contains("rotation") || space == "world") {
                command_inverse replay = transform_step(guid, std::move(local));
                outcome.replay = command_request{std::move(replay.name), std::move(replay.args)};
            }
            return outcome;
        }

        core::result<command_outcome> entity_get(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            std::vector<ecs::component_id> ids = {};
            if (invocation.args.contains("components")) {
                for (const core::json::value name : invocation.args["components"]) {
                    CONJURE_TRY_ASSIGN(
                      const ecs::component_id id,
                      access::resolve_component_type(context.components(), name.as_string(), &invocation.errorDetails)
                    );
                    ids.push_back(id);
                }
            } else {
                ids = access::components_of(scene.world(), entity);
            }
            core::json::document components = core::json::document::object();
            for (const ecs::component_id id : ids) {
                if (!scene.world().has_raw(entity, id)) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const core::json::document value, access::read_component(scene, entity, id));
                components.set(access::component_name(context.components(), id), value);
            }
            core::json::document children = core::json::document::array();
            for (const ecs::entity child : scene.tree().children_of(entity)) {
                children.push_back(guid_or_empty(scene, child));
            }
            const ecs::entity parent = scene.tree().parent_of(entity);
            core::json::document result = entity_summary(scene, entity);
            if (parent.is_null()) {
                result.set_null("parent");
            } else {
                result.set("parent", guid_or_empty(scene, parent));
            }
            result.set("children", children);
            result.set("enabled", scene.is_enabled(entity));
            result.set("active", scene.is_active(entity));
            // An untagged entity has the null id, whose to_string() is a hash spelling, not a tag name.
            const core::string_id tag = scene.tag_of(entity);
            result.set("tag", tag.is_null() ? std::string() : tag.to_string());
            result.set("layer", scene.layer_of(entity));
            result.set("components", components);
            result.set("switchedOff", switched_off(invocation.context, entity));
            const std::optional<math::transform> world = scene.world_transform_of(entity);
            if (world.has_value()) {
                result.set("world", transform_json(*world));
            }
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
        }

        core::result<command_outcome> entity_find(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const u32 limit, u32_or(invocation.args, "limit", 1000));
            std::optional<ecs::component_id> component = std::nullopt;
            if (invocation.args.contains("component")) {
                CONJURE_TRY_ASSIGN(
                  const ecs::component_id id,
                  access::resolve_component_type(
                    context.components(),
                    string_or(invocation.args, "component", ""),
                    &invocation.errorDetails
                  )
                );
                component = id;
            }
            const bool byName = invocation.args.contains("name");
            const bool byTag = invocation.args.contains("tag");
            const bool byLayer = invocation.args.contains("layer");
            const auto name = core::string_id::from_hash(core::hash::fnv1a64(string_or(invocation.args, "name", "")));
            // {tag: ""} means untagged, which is the null id (entity.get reports it as ""), not the hash of "".
            const std::string_view tagText = string_or(invocation.args, "tag", "");
            const auto tag = tagText.empty() ? core::string_id() :
              core::string_id::from_hash(core::hash::fnv1a64(tagText));
            CONJURE_TRY_ASSIGN(const u32 layer, u32_or(invocation.args, "layer", 0));
            if (byLayer && layer > 31) {
                return invalid_args("args.layer: expected 0..31");
            }
            std::vector<ecs::entity> ordered = {};
            scene::scene_serializer::collect_hierarchy_order(scene, ordered);
            std::vector<core::uuid> guids = {};
            u32 total = 0;
            for (const ecs::entity entity : ordered) {
                if (byName && scene.name_of(entity) != name) {
                    continue;
                }
                if (byTag && scene.tag_of(entity) != tag) {
                    continue;
                }
                if (byLayer && scene.layer_of(entity) != layer) {
                    continue;
                }
                if (component.has_value() && !scene.world().has_raw(entity, *component)) {
                    continue;
                }
                ++total;
                if (guids.size() < limit) {
                    const std::optional<core::uuid> guid = scene.guid_of(entity);
                    guids.push_back(guid.value_or(core::uuid::null()));
                }
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"guids", guid_array(guids)}, {"total", total}});
            return outcome;
        }

        core::json::document bounds_answer(const math::aabb &bounds, bool rendered) {
            auto result = aabb_json(bounds);
            result.set("fromRenderBounds", rendered);
            return result;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // Capture references, not pointers into the world. The editor can change the subtree while the
        // request waits. Multiple instances of one mesh share one load and one temporary hold.
        constexpr core::string_id BOUNDS_MESH_TYPE("conjure.renderer.mesh_renderer");
        using mesh_uses = std::vector<std::pair<ecs::entity, assets::asset_id>>;
        using mesh_holds = std::unordered_map<assets::asset_id, assets::asset_handle>;

        mesh_uses subtree_meshes(const scene::scene &scene, ecs::entity root) {
            mesh_uses result = {};
            const auto meshType = scene.world().registry().find(BOUNDS_MESH_TYPE);
            if (!meshType.is_valid()) {
                return result;
            }
            scene.tree().for_each_in_subtree(root, [&](ecs::entity entity) {
                const auto *model = static_cast<const renderer::mesh_renderer_component *>(
                  scene.world().get_raw(entity, meshType)
                );
                if (model != nullptr && !model->mesh.id().is_null()) {
                    result.emplace_back(entity, model->mesh.id());
                }
            });
            return result;
        }

        bool meshes_ready(const mesh_holds &holds) {
            return std::ranges::all_of(holds, [](const auto &item) { return item.second.is_terminal(); });
        }

        // A freshly loaded mesh may have no local_bounds yet, or still have the previous mesh's.
        // Use the payload and current world transform directly, without running SYNC or writing a component.
        core::result<core::json::document> mesh_bounds(
          editor_context &context,
          ecs::entity root,
          const mesh_uses &uses,
          const mesh_holds &holds
        ) {
            const scene::scene &scene = context.scene();
            math::aabb total = {};
            for (const auto &[entity, id] : uses) {
                const auto found = holds.find(id);
                if (found != holds.end() && found->second.state() == assets::asset_state::FAILED) {
                    const auto *manager = context.assets();
                    const auto *failure = manager != nullptr ? manager->last_error(id) : nullptr;
                    if (failure != nullptr) {
                        return wrap(*failure);
                    }
                    return core::make_error(
                      protocol_error_code::ASSET_NOT_FOUND,
                      std::format("entity.bounds: mesh {} failed to load", id.to_string())
                    );
                }
                const auto *mesh = found == holds.end() ? nullptr : found->second.get<renderer::mesh_asset>();
                const auto transform = picture_matrix(scene, entity);
                if (mesh == nullptr || !mesh->bounds().is_valid() || !transform.has_value()) {
                    return not_available(std::format("entity.bounds: mesh {} has no usable bounds", id.to_string()));
                }
                total.expand(mesh->bounds().transformed(*transform));
            }
            const auto meshType = scene.world().registry().find(BOUNDS_MESH_TYPE);
            scene.tree().for_each_in_subtree(root, [&](ecs::entity entity) {
                if (!scene.world().has_raw(entity, meshType)) {
                    if (const auto bounds = picture_bounds(scene, entity); bounds.has_value()) {
                        total.expand(*bounds);
                    }
                }
            });
            return bounds_answer(total, true);
        }

        class mesh_bounds_task final : public frame_task {
            private:
                async_reply mReply = {};
                u64 mScene = 0;
                u64 mPlayChanges = 0;
                ecs::entity mRoot = ecs::NULL_ENTITY;
                mesh_uses mUses = {};
                mesh_holds mHolds = {};

            public:
                mesh_bounds_task(command_invocation &invocation, ecs::entity root, mesh_uses uses, mesh_holds holds) :
                    mReply(invocation.reply),
                    mScene(invocation.context.scene_generation()),
                    mPlayChanges(invocation.context.play().state_changes()),
                    mRoot(root),
                    mUses(std::move(uses)),
                    mHolds(std::move(holds)) {}

                ~mesh_bounds_task() override {
                    cancel();
                }

                bool tick(editor_context &context) override {
                    if (!mReply.is_valid()) {
                        return true;
                    }
                    if (!context.has_scene() || context.scene_generation() != mScene ||
                        context.play().state_changes() != mPlayChanges || !context.scene().contains(mRoot)) {
                        mReply.fail(protocol_error_code::STALE_STATE, "entity.bounds: the scene or target changed");
                        return true;
                    }
                    if (!meshes_ready(mHolds)) {
                        return false;
                    }
                    if (subtree_meshes(context.scene(), mRoot) != mUses) {
                        mReply.fail(protocol_error_code::STALE_STATE, "entity.bounds: the subtree's meshes changed");
                        return true;
                    }
                    auto answer = mesh_bounds(context, mRoot, mUses, mHolds);
                    if (!answer.has_value()) {
                        mReply.fail(classify_error(answer.get_error()), answer.get_error().message());
                    } else {
                        mReply.succeed(std::move(answer).value());
                    }
                    return true;
                }

                void release_engine(editor_context &) override {
                    cancel();
                }

            private:
                void cancel() {
                    mHolds.clear();
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "entity.bounds: cancelled before meshes loaded");
                    }
                }
        };

        core::result<void> request_mesh_bounds(command_invocation &invocation, ecs::entity root, mesh_uses uses) {
            editor_context &context = invocation.context;
            auto *manager = context.assets();
            if (manager == nullptr || manager->is_shut_down()) {
                return not_available("entity.bounds: no asset manager to load the meshes");
            }
            const bool synchronous = context.dispatcher().requires_synchronous_completion();
            mesh_holds holds = {};
            for (const auto &use : uses) {
                const assets::asset_id id = use.second;
                if (holds.contains(id)) {
                    continue;
                }
                if (synchronous) {
                    auto loaded = manager->load_blocking(id, assets::blocking_load_warning::EXPECTED);
                    if (!loaded.has_value()) {
                        return wrap(loaded.get_error());
                    }
                    holds.emplace(id, std::move(loaded).value());
                } else {
                    holds.emplace(id, manager->load(id));
                }
            }
            if (synchronous || meshes_ready(holds)) {
                CONJURE_TRY_ASSIGN(auto answer, mesh_bounds(context, root, uses, holds));
                invocation.reply.succeed(std::move(answer));
                return core::status::success();
            }
            if (context.dispatcher().exceeds_pending_limit(invocation.clientId)) {
                return core::make_error(protocol_error_code::BUSY, "entity.bounds: too many pending requests");
            }
            context.add_frame_task(std::make_unique<mesh_bounds_task>(
              invocation, root, std::move(uses), std::move(holds)
            ));
            return core::status::success();
        }
#endif

        core::result<command_outcome> entity_bounds(command_invocation &invocation) {
            scene::scene &scene = invocation.context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (bool_or(invocation.args, "waitForMesh", false)) {
                mesh_uses meshes = subtree_meshes(scene, entity);
                if (!meshes.empty()) {
                    CONJURE_TRY(request_mesh_bounds(invocation, entity, std::move(meshes)));
                    return command_outcome{};
                }
            }
#endif
            const subtree_box box = subtree_bounds_or_boxes(scene, entity);
            invocation.reply.succeed(bounds_answer(box.bounds, box.fromRenderBounds));
            return command_outcome{};
        }
    }

    void register_entity_commands(command_registry &registry) {
        objects::register_commands(registry);
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        const std::string parentRef = std::string(OPTIONAL_ENTITY_REF_SCHEMA);
        add_command(
          registry,
          make_command(
            "entity.create",
            "Add New Entity to Scene",
            "Creates an entity. Use kind for a ready-made object at an optional local position, or supply "
            "components. For a sprite, pass texture (path or uuid) to use the picture's size or one sheet cell. "
            "A new camera is main if no active main camera exists. A render_settings, post_process, or "
            "post_process_volume given without a value (null or not an object) is seeded as component.add seeds "
            "it, from the settings in effect when it is added; redo puts back the value it was given.",
            std::format(
              R"({{"type":"object","properties":{{"name":{{"type":"string"}},"parent":{},"guid":{{"type":"string"}},)"
              R"("kind":{{"type":"string","enum":["cube","sphere","plane","cylinder","capsule","directional",)"
              R"("point","spot","skylight","camera","sprite","sound"]}},)"
              R"("texture":{{"type":"string","description":"For kind sprite, a picture path or uuid"}},)"
              R"("position":{{"type":"array","description":"A local position requires kind.",)"
              R"("items":{{"type":"number"}},"minItems":3,"maxItems":3}},)"
              R"("switchedOff":{{"type":"array","description":"Component names and zero-based script indices"}},)"
              R"("index":{{"type":"integer","minimum":0}},"components":{{"type":"object",)"
              R"("additionalProperties":true}}}}}})",
              parentRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"name":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_create
          )
        );
        add_command(
          registry,
          make_command(
            "entity.create_many",
            "Add Entities to Scene",
            "Creates count entities sharing the components, named by nameFormat ({i} = index), with per-entity "
            "overrides. render_settings, post_process, and post_process_volume given without a value are "
            "seeded as entity.create seeds them.",
            std::format(
              R"({{"type":"object","properties":{{"count":{{"type":"integer","minimum":1}},)"
              R"("nameFormat":{{"type":"string"}},)"
              R"("parent":{},"components":{{"type":"object","additionalProperties":true}},)"
              R"("overrides":{{"type":"array","items":{{"type":"object","additionalProperties":true}}}},)"
              R"("guids":{{"type":"array","items":{{"type":"string"}}}}}},"required":["count"]}})",
              parentRef
            ),
            R"({"type":"object","properties":{"guids":{"type":"array"},"count":{"type":"integer"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_create_many
          )
        );
        add_command(
          registry,
          make_command(
            "entity.destroy",
            "Delete Entity",
            "Destroys an entity and its subtree (undo restores it exactly).",
            std::format(R"({{"type":"object","properties":{{"entity":{}}},"required":["entity"]}})", entityRef),
            R"({"type":"object","properties":{"destroyed":{"type":"integer"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::DELETES,
            &entity_destroy
          )
        );
        add_command(
          registry,
          make_command(
            "entity.destroy_many",
            "Delete Entities",
            "Destroys several entities and their subtrees.",
            std::format(
              R"({{"type":"object","properties":{{"entities":{{"type":"array","items":{}}}}},)"
              R"("required":["entities"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"destroyed":{"type":"integer"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::DELETES,
            &entity_destroy_many
          )
        );
        add_command(
          registry,
          make_command(
            "entity.restore",
            "Restore Entity",
            "Re-creates a subtree from a prefab-format archive keeping its guids (the inverse of entity.destroy).",
            std::format(
              R"({{"type":"object","properties":{{"archive":{{"type":"object","additionalProperties":true}},)"
              R"("parent":{},)"
              R"("index":{{"type":"integer","minimum":0}}}},"required":["archive"]}})",
              parentRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"entities":{"type":"integer"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_restore
          )
        );
        add_command(
          registry,
          make_command(
            "entity.duplicate",
            "Duplicate Entity",
            "Copies an entity's subtree count times next to it, each copy offset further.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"count":{{"type":"integer","minimum":1}},)"
              R"("offset":{{"type":"array","items":{{"type":"number"}},"minItems":3,"maxItems":3}}}},)"
              R"("required":["entity"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"guids":{"type":"array"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_duplicate
          )
        );
        add_command(
          registry,
          make_command(
            "entity.rename",
            "Rename Entity",
            "Changes an entity's name.",
            std::format(R"({{"type":"object","properties":{{"entity":{},"name":{{"type":"string"}}}},)"
            R"("required":["entity","name"]}})", entityRef),
            R"({"type":"object","properties":{"guid":{"type":"string"},"name":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_rename
          )
        );
        add_command(
          registry,
          make_command(
            "entity.set_parent",
            "Change Parent",
            "Moves an entity under another (null = root) at a sibling index, keeping its world transform by default.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"parent":{},)"
              R"("keepWorld":{{"type":"boolean"}},)"
              R"("index":{{"type":"integer","minimum":0}},"localTransform":{{"type":"object",)"
              R"("additionalProperties":true}}}},)"
              R"("required":["entity"]}})",
              entityRef,
              parentRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"parent":{"type":["string","null"]},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_set_parent
          )
        );
        add_command(
          registry,
          make_command(
            "entity.set_enabled",
            "Turn Entity On or Off",
            "Enables or disables an entity (and thereby its subtree).",
            std::format(R"({{"type":"object","properties":{{"entity":{},"enabled":{{"type":"boolean"}}}},)"
            R"("required":["entity","enabled"]}})", entityRef),
            R"({"type":"object","properties":{"guid":{"type":"string"},"enabled":{"type":"boolean"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_set_enabled
          )
        );
        add_command(
          registry,
          make_command(
            "entity.set_transform",
            "Move Entity",
            "Sets position, rotation ([x,y,z,w] or euler degrees) and scale in local or world space.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"position":{{"type":"array",)"
              R"("items":{{"type":"number"}}}},)"
              R"("rotation":{{"type":"array","items":{{"type":"number"}}}},"scale":{{"type":"array",)"
              R"("items":{{"type":"number"}}}},)"
              R"("space":{{"type":"string","enum":["local","world"]}}}},"required":["entity"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string"},"local":{"type":"object",)"
            R"("additionalProperties":true},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &entity_set_transform
          )
        );
        add_command(
          registry,
          make_command(
            "entity.get",
            "Get Entity",
            "Returns identity, parent, children, enabled state, components, and switchedOff names and script indices.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"components":{{"type":"array",)"
              R"("items":{{"type":"string"}}}}}},"required":["entity"]}})",
              entityRef
            ),
            ANY_OBJECT_SCHEMA.data(),
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &entity_get
          )
        );
        add_command(
          registry,
          make_command(
            "entity.find",
            "Find Entities",
            "Entities matching every given filter (name, tag, layer, component), in hierarchy order.",
            R"({"type":"object","properties":{"name":{"type":"string"},"tag":{"type":"string"},)"
            R"("layer":{"type":"integer","minimum":0,"maximum":31},"component":{"type":"string"},)"
            R"("limit":{"type":"integer","minimum":1}}})",
            R"({"type":"object","properties":{"guids":{"type":"array"},"total":{"type":"integer"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &entity_find
          )
        );
        add_command(
          registry,
          make_command(
            "entity.bounds",
            "Get Entity Bounds",
            "The world bounds of an entity's subtree (a 1 m box around every entity of the subtree when nothing has "
            "render bounds). waitForMesh waits for all referenced meshes and uses their loaded bounds. "
            "A load failure or changed target fails the request. With no mesh the usual answer applies.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"waitForMesh":{{"type":"boolean"}}}},)"
              R"("required":["entity"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"min":{"type":"array"},"max":{"type":"array"},)"
            R"("fromRenderBounds":{"type":"boolean"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY | command_flags::ASYNC |
              command_flags::SYNC_IN_BATCH,
            &entity_bounds
          )
        );
    }
}
