#include "editor/core/object_commands.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
#endif

#include <algorithm>
#include <format>
#include <memory>
#include <utility>

namespace conjure::editor::objects {
    namespace {
        using core::json::document;
        using support::invalid_args;

        [[nodiscard]] core::result<command_outcome> copy_objects(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const auto selected, entity_ref::resolve_many(
              invocation.args["entities"], invocation.context.scene(), &invocation.errorDetails
            ));
            CONJURE_TRY_ASSIGN(const auto copied, capture(invocation.context, selected));
            command_outcome out = {};
            CONJURE_TRY_ASSIGN(out.result, write(copied));
            return out;
        }

        [[nodiscard]] core::result<placement> destination_of(core::json::value args) {
            placement out = {};
            if (args.contains("parent")) {
                if (args["parent"].is_null()) {
                    out.parent = core::uuid{};
                } else {
                    out.parent = core::uuid::parse(args["parent"].as_string());
                    if (!out.parent || out.parent->is_null()) {
                        return invalid_args("Choose a parent by its guid, or use null for the scene root.");
                    }
                }
            }
            if (args.contains("position")) {
                CONJURE_TRY_ASSIGN(out.position, support::read_vec3(args["position"], "position"));
            }
            return out;
        }

        struct held_prefabs {
            const scene::scene_text &text;
            scene::prefab_lookup published = {};

            static std::shared_ptr<const scene::joined_tree> find(void *data, const assets::asset_id &id) {
                const auto &held = *static_cast<held_prefabs *>(data);
                const auto &versions = held.text.joinedWith;
                const auto found = std::ranges::find(versions, id, &scene::joined_version::prefab);
                if (found != versions.end() && found->tree) {
                    return found->tree;
                }
                return held.published.find ? held.published.find(held.published.user, id) : nullptr;
            }
        };

        void check_links(editor_context &context, insertion &added) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (const auto *runtime = context.scripting()) {
                const auto &source = std::as_const(context.scene());
                for (const auto &id : added.roots) {
                    source.tree().for_each_in_subtree(source.find_guid(id), [&](ecs::entity entity) {
                        if (const auto *component = source.world().get<scripting::script_component>(entity)) {
                            const auto visit = [&](const auto &, const auto &, auto asset) {
                                if (!asset.is_null()) {
                                    added.assets.push_back(asset);
                                }
                            };
                            runtime->visit_asset_fields(component->setHandle, visit);
                        }
                    });
                }
            }
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            const auto &scene = std::as_const(context.scene());
            for (const auto &id : added.roots) {
                const auto entity = scene.find_guid(id);
                const auto *joint = scene.world().get<physics::joint>(entity);
                if (joint && joint->body == physics::joint_body::PARENT && scene.tree().parent_of(entity).is_null()) {
                    added.warnings.push_back(std::format(
                      "The joint on '{}' needs a parent.", scene.name_of(entity).to_string()
                    ));
                }
            }
#endif
            const auto *database = context.asset_database();
            std::ranges::sort(added.assets);
            const auto unique = std::ranges::unique(added.assets);
            added.assets.erase(unique.begin(), unique.end());
            const auto missing = std::ranges::count_if(added.assets, [&](const auto &id) {
                return !database || !database->contains(id) || !support::has_source(context, id);
            });
            if (missing != 0) {
                added.warnings.push_back(std::format(
                  "Pasted objects refer to {} missing {}. Their references were kept.", missing,
                  missing == 1 ? "asset" : "assets"
                ));
            }
        }

        [[nodiscard]] core::result<command_outcome> apply(
          command_invocation &invocation,
          const std::string &before,
          scene::prefab_file_snapshot &destination,
          std::shared_ptr<scene::scene_text> kept,
          insertion &added
        ) {
            auto &context = invocation.context;
            held_prefabs held{*kept, scene::published_prefabs(context.assets())};
            CONJURE_TRY(scene::check_scene_addition(
              destination.file, {&held_prefabs::find, &held}, context.components(), destination.names.size()
            ));
            CONJURE_TRY_ASSIGN(const auto after, scene::write_prefab_file(destination.file));
            CONJURE_TRY_ASSIGN(const auto rows, support::scene_text_rows(before, after));
            command_outcome outcome = {};
            outcome.label = "Paste objects";
            outcome.inverse = command_inverse{"scene.restore_text", core::json::object({
              {"entries", support::turned_rows(rows.root())}, {"label", "Undo paste"}
            })};
            outcome.inverse->links = support::no_links();
            command_request replay = {};
            replay.name = "scene.restore_text";
            replay.args = core::json::object({{"entries", rows}, {"label", outcome.label}});
            outcome.replay = std::move(replay);
            const auto size = undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse);
            if (!context.undo().fits(size)) {
                return invalid_args("Undo cannot hold this paste. Copy fewer objects and try again.");
            }

            // The scene reader checks component values in its archive before changing the live hierarchy.
            // Retain any newly encountered prefab versions for this step, including Redo after a clipboard change.
            const auto previous = context.kept_scene_text();
            context.keep_scene_text(std::move(kept));
            const auto result = support::bring_scene_rows(
              context, rows.root(), "entity.paste", &outcome.inverse->links
            );
            if (!result.has_value()) {
                context.keep_scene_text(previous);
                return result.get_error();
            }
            support::restore_links(context, outcome.inverse->links, false);
            support::repair_links(context);
            check_links(context, added);
            auto warnings = document::array();
            for (const auto &warning : added.warnings) {
                warnings.push_back(warning);
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", warning);
            }
            outcome.result = core::json::object({{"guids", support::guid_array(added.roots)}, {"warnings", warnings}});
            std::ranges::reverse(added.roots);
            context.selection().set(added.roots);
            return outcome;
        }

        [[nodiscard]] core::result<command_outcome> paste_objects(command_invocation &invocation) {
            auto &context = invocation.context;
            if (!support::steps_go_by_text(context) || context.viewed_prefab()) {
                return invalid_args("Paste objects in an open, editable scene.");
            }
            CONJURE_TRY_ASSIGN(const auto where, destination_of(invocation.args));
            const auto packet = invocation.args["document"];
            if (document::from_value(packet).to_string().size() > MAX_TEXT) {
                return invalid_args("Copied objects can use at most 64 MiB.");
            }
            CONJURE_TRY_ASSIGN(auto copied, read(packet, context.components()));
            auto kept = std::make_shared<scene::scene_text>(*context.kept_scene_text());
            CONJURE_TRY(support::prepare_pasted_prefabs(context, copied.file, *kept));
            CONJURE_TRY_ASSIGN(auto destination, scene::snapshot_scene(
              context.scene(), *context.kept_scene_text(), scene::published_prefabs(context.assets())
            ));
            CONJURE_TRY_ASSIGN(const auto before, scene::write_prefab_file(destination.file));
            CONJURE_TRY_ASSIGN(auto added, insert(context, copied, where, destination));
            return apply(invocation, before, destination, std::move(kept), added);
        }
    }

    void register_commands(command_registry &registry) {
        const auto flags = command_flags::REQUIRES_SCENE | command_flags::EDITING_ONLY;
        support::add_command(registry, support::make_command(
          "entity.copy",
          "Copy objects",
          "Returns the selected trees in Hierarchy order as one portable object document. Includes script values.",
          R"({"type":"object","required":["entities"],"properties":{"entities":{"type":"array",)"
          R"("items":{"type":"string"},"minItems":1}}})",
          std::string(support::ANY_OBJECT_SCHEMA),
          flags | command_flags::READ_ONLY,
          &copy_objects
        ));
        support::add_command(registry, support::make_command(
          "entity.paste",
          "Paste objects",
          "Pastes the result of entity.copy. Omit parent for siblings, use null for roots or a guid for children. "
          "Position moves the first pivot and the whole group with it. Returns the new root guids and any warnings.",
          R"({"type":"object","required":["document"],"properties":{"document":{"type":"object",)"
          R"("additionalProperties":true},"parent":{"type":["string","null"]},"position":{"type":"array",)"
          R"("items":{"type":"number"},"minItems":3,"maxItems":3}}})",
          R"({"type":"object","properties":{"guids":{"type":"array","items":{"type":"string"}},)"
          R"("warnings":{"type":"array","items":{"type":"string"}},"revision":{"type":"integer"}}})",
          flags | command_flags::MUTATES | command_flags::NOT_IN_BATCH,
          &paste_objects
        ));
    }
}
