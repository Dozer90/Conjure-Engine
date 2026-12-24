#include "editor/ui/panels/asset_placement.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
#endif

#include <array>
#include <format>
#include <functional>
#include <optional>
#include <utility>

namespace conjure::editor::ui {

    namespace {

        /// <summary>
        /// Resolve the delivery against today's files. The row, selection and folder can all change during a drag.
        /// A generated prefab can have been edited. Placing it never gives permission to regenerate it.
        /// </summary>
        [[nodiscard]] core::result<core::uuid> prefab_for_drop(
          editor_context &context,
          const core::uuid &id,
          command_dispatcher::batch_state &batch
        ) {
            const auto *database = context.asset_database();
            if (database == nullptr || !context.has_scene()) {
                return editor::support::not_available("open a scene before placing an asset");
            }
            const auto record = database->find(id);
            if (!record.has_value() || record->is_sub_asset()) {
                return editor::support::invalid_args("the dragged asset is no longer listed");
            }
            if (record->importerId == scene::PREFAB_IMPORTER_ID) {
                return id;
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (record->importerId == renderer::GLTF_IMPORTER_ID) {
                if (record->status != assets::asset_record_status::OK ||
                  editor::support::presence_of(context, id) != editor::support::source_presence::THERE) {
                    return editor::support::invalid_args("the model is missing or its import failed");
                }
                CONJURE_TRY_ASSIGN(const auto existing, editor::support::find_model_prefab(context, *database, id));
                if (existing.has_value()) {
                    return *existing;
                }
                const auto created = context.dispatcher().run_step(
                  {"prefab.create", core::json::object({{"asset", id.to_string()}})}, batch
                );
                if (!created.has_value()) {
                    const auto path = editor::support::model_prefab_path(record->relativePath);
                    return editor::support::invalid_args(
                      std::format("could not create '{}': {}", path, created.get_error().message())
                    );
                }
                // An import event can have changed the destination. Do not place an asset by path alone.
                const auto requested = core::uuid::parse(created.value().root()["uuid"].as_string());
                CONJURE_TRY_ASSIGN(const auto saved, editor::support::find_model_prefab(context, *database, id));
                if (!saved.has_value() || saved != requested) {
                    return editor::support::invalid_args("the generated prefab changed during creation");
                }
                return *saved;
            }
#else
            (void) batch;
#endif
            return editor::support::invalid_args(
              std::format("'{}' cannot be placed in a scene. Drag a prefab or a model", record->relativePath)
            );
        }

        [[nodiscard]] core::result<core::uuid> instantiate_drop(
          editor_context &context,
          const core::uuid &prefab,
          const asset_placement &target,
          command_dispatcher::batch_state &batch
        ) {
            const auto *database = context.asset_database();
            if (database == nullptr || !context.has_scene()) {
                return editor::support::not_available("the scene closed during the drop");
            }
            const auto path = database->asset_path_of(prefab);
            if (!path.has_value() || database->status_of(prefab) != assets::asset_record_status::OK ||
              editor::support::presence_of(context, prefab) != editor::support::source_presence::THERE) {
                return editor::support::invalid_args("the prefab is missing or its import failed");
            }
            CONJURE_TRY_ASSIGN(const bool blocked, editor::support::model_path_blocked(context, *path));
            if (blocked) {
                return editor::support::invalid_args("the prefab or its sidecar is not a regular file");
            }
            const auto meta = database->read_meta(prefab);
            if (!meta.has_value() || meta.value().id != prefab ||
              meta.value().importerId != scene::PREFAB_IMPORTER_ID) {
                return editor::support::invalid_args("the prefab's identity changed. Reimport it first");
            }
            batch.entry.label = std::format("Place '{}'", *path);
            auto args = core::json::object({{"prefab", prefab.to_string()}});
            if (!target.parent.is_null()) {
                args.set("parent", target.parent.to_string());
            }
            auto &dispatcher = context.dispatcher();
            CONJURE_TRY_ASSIGN(const auto placed, dispatcher.run_step({"prefab.instantiate", std::move(args)}, batch));
            const auto root = core::uuid::parse(placed.root()["guids"][0].as_string());
            if (!root.has_value()) {
                return editor::support::invalid_args("the prefab produced no instance");
            }
            if (target.position.has_value()) {
                // A transform passed to prefab.instantiate would replace rotation and scale too. Set only position
                // on the actual instance and, in 2D, retain its own depth rather than snapping it to the view plane.
                auto position = *target.position;
                if (target.keepDepth) {
                    const auto entity = context.scene().find_guid(*root);
                    const auto local = context.scene().local_transform_of(entity);
                    if (!local.has_value()) {
                        return editor::support::invalid_args("the instance has no transform");
                    }
                    position.z = local->position.z;
                }
                const auto move = core::json::object({
                  {"entity", root->to_string()}, {"position", editor::support::vec3_json(position)},
                });
                CONJURE_TRY(dispatcher.run_step({"entity.set_transform", move}, batch));
            }
            return *root;
        }

    }

    std::optional<core::uuid> dragged_asset() {
        const auto tile = kit::dragged_tile();
        if (!tile.has_value() || !kit::window_takes_drop()) {
            return std::nullopt;
        }
        return core::uuid::parse(*tile);
    }

    void wait_to_place(editor_context &context, const core::uuid &id, std::function<void()> place) {
        const auto place_late = [&context, place = std::move(place), meant = context.moment()]() {
            if (context.moment() == meant) {
                place();
                return;
            }
            context.imports().refuse_action(
              "The prefab was not placed: another scene was opened, or Play began or ended, while its files were "
              "imported. Place it again to put it in what is open now."
            );
        };
        auto &imports = context.imports();
        if (!imports.wait_for("Importing assets before placing the prefab", id, place_late)) {
            imports.refuse_action("Another action is waiting for imports. Place the prefab again when it finishes.");
        }
    }

    void place_asset(editor_context &context, const core::uuid &id, const asset_placement &target) {
        // Keep only the delivered id and coordinates. The panel and its selection can be gone by the next tick.
        const auto retry = [&context, id, target]() { place_asset(context, id, target); };
        if (context.has_scene() && context.imports().needs_imports(id)) {
            wait_to_place(context, id, retry);
            return;
        }
        const editor_context::editing_work work(context);
        command_dispatcher::batch_state batch = {};
        auto placed = prefab_for_drop(context, id, batch);
        if (placed.has_value()) {
            // A model's existing prefab can have its own pending edits or dependencies. Wait before any mutation,
            // then resolve both files again. A prefab just created by this batch has already been imported.
            const core::uuid prefab = placed.value();
            if (prefab != id && batch.entry.undo.empty() && context.imports().needs_imports(prefab)) {
                wait_to_place(context, prefab, retry);
                return;
            }
            placed = instantiate_drop(context, prefab, target, batch);
        }
        if (!placed.has_value()) {
            context.dispatcher().rollback_steps(batch.entry, 0);
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: {}", placed.get_error().message());
            return;
        }
        context.dispatcher().commit_steps(std::move(batch));
        const std::array<core::uuid, 1> selection = {placed.value()};
        context.selection().set(selection);
        context.selection().rebuild(context.scene());
    }

}
