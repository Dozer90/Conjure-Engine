#include "editor/ui/panels/asset_placement.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/prefab_view.h"
#include "editor/ui/panels/entity_menu.h"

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
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/gltf_importer.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    namespace {

        // Before the first cook the importer is already known. The command checks the actual file, sidecar,
        // and cooked dimensions on delivery, including after a wait for imports.
        [[nodiscard]] bool picture_for_drop(editor_context &context, const core::uuid &id) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const auto *database = context.asset_database();
            const auto record = database != nullptr ? database->find(id) : std::nullopt;
            return record.has_value() && !record->is_sub_asset() && record->importerId == renderer::TEXTURE_IMPORTER_ID;
#else
            (void) context;
            (void) id;
            return false;
#endif
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // Use the projected quad rather than its bounding box. A rotated sprite may miss the point
        // even when its bounds contain it. The Z translation is immaterial in the 2D view.
        [[nodiscard]] bool covers(const math::mat4 &matrix, math::vec2 size, math::vec2 point) {
            const math::vec2 x(matrix[0]);
            const math::vec2 y(matrix[1]);
            const math::vec2 offset = point - math::vec2(matrix[3]);
            const f32 area = std::abs(x.x * y.y - x.y * y.x);
            return area > 0.0f &&
              std::abs(offset.x * y.y - offset.y * y.x) <= 0.5f * std::abs(size.x) * area &&
              std::abs(x.x * offset.y - x.y * offset.x) <= 0.5f * std::abs(size.y) * area;
        }

        [[nodiscard]] i32 picture_order(const scene::scene &scene, math::vec2 point) {
            const auto &world = scene.world();
            const auto type = world.registry().find(core::string_id(renderer::SPRITE_COMPONENT_TYPE_NAME));
            if (!type.is_valid() || world.instance_count(type) == 0) {
                return 0;
            }
            // Evaluate local poses in hierarchy order even when an edit has not reached propagation yet.
            std::optional<i32> highest = std::nullopt;
            const auto visit = [&](auto &self, ecs::entity entity, const math::mat4 &parent, u32 depth) -> void {
                if (depth >= scene::MAX_HIERARCHY_DEPTH || !scene.is_active(entity)) {
                    return;
                }
                const auto local = scene.local_transform_of(entity);
                const auto pose = local ? parent * local->to_matrix() : parent;
                if (world.is_component_enabled(entity, type)) {
                    const auto *sprite = static_cast<const renderer::sprite_component *>(world.get_raw(entity, type));
                    if (sprite != nullptr && sprite->space == renderer::sprite_space::WORLD && sprite->layer == 0 &&
                      (!highest || sprite->order > *highest) && covers(pose, sprite->size, point)) {
                        highest = sprite->order;
                    }
                }
                for (const auto child : scene.tree().children_of(entity)) {
                    self(self, child, pose, depth + 1);
                }
            };
            for (const auto &root : scene.roots()) {
                visit(visit, root.entity, math::mat4(1.0f), 0);
            }
            return highest ? std::min(*highest + 1, 32767) : 0;
        }
#endif

        // Expand once at delivery so the height, Order, and pixels used by Undo all come from the
        // same validated import. No drag-only fields enter the entity.create protocol or the history.
        [[nodiscard]] bool place_picture(editor_context &context, const core::uuid &id, const asset_placement &target) {
            auto args = core::json::object({{"kind", "sprite"}, {"texture", id.to_string()}});
            if (!target.parent.is_null()) {
                args.set("parent", target.parent.to_string());
            }
            auto expanded = editor::support::expand_kind(context, args.root());
            if (!expanded.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "ui: entity.create failed: {}", expanded.get_error().message());
                return false;
            }
            if (target.position.has_value()) {
                auto point = *target.position;
                auto parts = core::json::document::from_value(expanded.value().root()["components"]);
                if (target.keepDepth) {
                    point.z = 0.0f;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                    auto sprite = core::json::document::from_value(parts.root()["sprite"]);
                    sprite.set("order", picture_order(context.scene(), math::vec2(point)));
                    parts.set("sprite", sprite);
#endif
                } else if (target.supported) {
                    point.y += parts.root()["sprite"]["size"][1].as_f32() * 0.5f;
                }
                parts.set("transform", core::json::object({{"position", editor::support::vec3_json(point)}}));
                expanded.value().set("components", parts);
            }
            return entity_menu::create_and_select(context, std::move(expanded).value());
        }

        void request_reveal(const asset_placement &target, const core::uuid &selected) {
            if (auto dropped = target.reveal.lock()) {
                *dropped = selected;
            }
        }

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
                const auto path = context.dragged_asset_path(id);
                return editor::support::invalid_args(std::format(
                  "the dragged asset '{}' is no longer listed", path.empty() ? id.to_string() : std::string(path)
                ));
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
                batch.documentFileStep = "prefab.create";
                const auto created = context.dispatcher().run_step(
                  {"prefab.create", core::json::object({{"asset", id.to_string()}})}, batch
                );
                batch.documentFileStep = {};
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
            constexpr auto CHOICES = "a prefab, a model, or a picture";
#else
            (void) batch;
            constexpr auto CHOICES = "a prefab or a model";
#endif
            return editor::support::invalid_args(
              std::format("'{}' cannot be placed in a scene. Drag {}", record->relativePath, CHOICES)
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
        const bool picture = picture_for_drop(context, id);
        const auto *database = context.asset_database();
        const auto path = database != nullptr ? database->asset_path_of(id).value_or(id.to_string()) : id.to_string();
        const auto *draft = context.editing_prefab();
        const auto address = draft ? draft->address() : prefab_address{};
        const auto placeLate = [&context, id, path, picture, address, place = std::move(place),
                                meant = context.moment()]() {
            const prefab_target target(context, address);
            if (context.moment() != meant || (address.token ? !target : context.viewed_prefab() != nullptr)) {
                context.imports().refuse_action(std::format(
                  "The {} was not placed because another scene opened or Play began or ended during import. "
                  "Place '{}' again to put it in what is open now.", picture ? "picture" : "prefab", path
                ));
                return;
            }
            const auto *current = context.asset_database();
            if (picture && (current == nullptr || !current->find(id))) {
                context.imports().refuse_action(std::format("'{}' is no longer in the project.", path));
                return;
            }
            if (picture != picture_for_drop(context, id)) {
                context.imports().refuse_action(picture ?
                  std::format("The asset changed type during import: '{}'. Place it again.", path) :
                  "The asset changed type during import. Place it again.");
                return;
            }
            place();
        };
        auto &imports = context.imports();
        const auto title = picture ? "Importing the Picture" : "Importing assets before placing the prefab";
        if (!imports.wait_for(title, id, placeLate)) {
            imports.refuse_action(std::format(
              "Another action is waiting for imports. '{}' was not placed. Place the {} again when it finishes.",
              path, picture ? "picture" : "prefab"
            ));
        }
    }

    static void deliver_asset(
      editor_context &context, const core::uuid &id, const asset_placement &target, bool multiple
    ) {
        // Snapshot the selection size at release. Never retain the panel or rely on a later selection.
        const auto retry = [&context, id, target, multiple]() { deliver_asset(context, id, target, multiple); };
        if (context.has_scene() && context.imports().needs_imports(id)) {
            wait_to_place(context, id, retry);
            return;
        }
        if (context.has_scene() && picture_for_drop(context, id)) {
            if (place_picture(context, id, target)) {
                request_reveal(target, context.selection().primary());
                if (multiple) {
                    const auto record = context.asset_database()->find(id);
                    CONJURE_LOG_INFO(
                      LOG_EDITOR, "Only '{}' was placed. Drag one picture at a time.",
                      record ? record->relativePath : id.to_string()
                    );
                }
            }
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
        request_reveal(target, placed.value());
    }

    void place_asset(editor_context &context, const core::uuid &id, const asset_placement &target) {
        deliver_asset(context, id, target, context.is_multiple_asset_drag(id));
    }

}
