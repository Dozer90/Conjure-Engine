#include "editor/ui/material_drop.h"

#include "editor/core/prefab_view.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/entity_label.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/limits.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
#endif

#include <array>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        struct material_place {
            std::string path = {};
            core::uuid held = {};
        };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        template<typename ComponentType>
        [[nodiscard]] const ComponentType *component_of(
          const ecs::world &world,
          ecs::entity entity,
          std::string_view name
        ) {
            const ecs::component_id id = world.registry().find(core::string_id(name));
            return id.is_valid() && world.has_raw(entity, id) ?
              static_cast<const ComponentType *>(world.get_raw(entity, id)) : nullptr;
        }

        /// <summary>
        /// The slots an object has for a material, or the one 'slot' names. A Line's or a Trail's counts only on an
        /// object without a model.
        /// </summary>
        [[nodiscard]] std::vector<material_place> places_of(
          const scene::scene &scene,
          ecs::entity entity,
          std::optional<u32> slot
        ) {
            std::vector<material_place> places = {};
            const ecs::world &world = scene.world();
            const auto *model = component_of<renderer::mesh_renderer_component>(
              world, entity, renderer::MESH_RENDERER_COMPONENT_TYPE_NAME
            );
            if (model == nullptr) {
                if (const auto *line = component_of<renderer::line_component>(world, entity, "conjure.renderer.line")) {
                    places.push_back({"line.material", line->material.id()});
                }
                if (const auto *trail =
                      component_of<renderer::trail_component>(world, entity, "conjure.renderer.trail")) {
                    places.push_back({"trail.material", trail->material.id()});
                }
                return places;
            }
            // The first slot until the model is there to say which ones it draws with.
            std::array<bool, renderer::MAX_MATERIAL_SLOTS> used = {};
            const renderer::mesh_asset *mesh = model->mesh.get();
            if (mesh != nullptr) {
                for (const renderer::submesh &part : mesh->submeshes()) {
                    if (part.materialSlot < used.size()) {
                        used[part.materialSlot] = true;
                    }
                }
            } else {
                used.front() = true;
            }
            for (usize index = 0; index < used.size(); ++index) {
                if (used[index] && (!slot.has_value() || *slot == index)) {
                    places.push_back({std::format("mesh_renderer.materials[{}]", index), model->materials[index].id()});
                }
            }
            return places;
        }
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    bool is_material(editor_context &context, const core::uuid &asset) {
        const auto *database = context.asset_database();
        const auto record = database != nullptr ? database->find(asset) : std::nullopt;
        // A material inside a model has the model's importer, and a file not imported yet has no type.
        return record.has_value() &&
          (record->type == assets::asset_type_traits<renderer::material_asset>::id() ||
            (!record->is_sub_asset() && record->importerId == renderer::MATERIAL_IMPORTER_ID));
    }

    material_target material_target_at(editor_context &context, const math::vec2 &uv, f32 aspect) {
        if (!context.has_scene()) {
            return {};
        }
        const scene::scene &scene = context.scene();
        const ecs::world &world = scene.world();
        const pick_components ids = pick_component_ids(scene);
        std::vector<pick_candidate> candidates = gather_pick_candidates(scene);
        std::erase_if(candidates, [&](const pick_candidate &candidate) {
            return !(ids.mesh.is_valid() && world.is_component_enabled(candidate.entity, ids.mesh)) &&
              !(ids.sprite.is_valid() && world.is_component_enabled(candidate.entity, ids.sprite));
        });
        const pick_context pickContext = {.scene = &scene, .jobs = context.engine_context().jobs};
        const pick_result hit = pick(context.camera().screen_ray(uv, aspect), candidates, pick_mode::MESH, pickContext);
        return hit.hit ? material_target{hit.guid, hit.materialSlot} : material_target{};
    }

    bool takes_material(editor_context &context, const core::uuid &object) {
        const ecs::entity entity = context.has_scene() ? context.scene().find_guid(object) : ecs::NULL_ENTITY;
        return !entity.is_null() && !places_of(context.scene(), entity, std::nullopt).empty();
    }

    void drop_material(editor_context &context, const core::uuid &material, const material_target &target) {
        const bool readOnly = context.viewed_prefab() != nullptr && context.editing_prefab() == nullptr;
        if (readOnly || !context.has_scene()) {
            return;
        }
        const scene::scene &scene = context.scene();
        const ecs::entity hit = scene.find_guid(target.object);
        if (hit.is_null()) {
            return;
        }
        const auto path = context.asset_database()->asset_path_of(material).value_or(material.to_string());
        if (places_of(scene, hit, target.slot).empty()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "'{}' has no model of its own, so it took no material. Drop '{}' on a part that has one.",
              scene::name_label_of(scene.world(), hit), path
            );
            return;
        }
        // The guids are copied: the command may change the selection they come from.
        const std::span<const core::uuid> selected = context.selection().guids();
        const std::vector<core::uuid> objects = context.selection().contains(target.object) ?
          std::vector<core::uuid>(selected.begin(), selected.end()) : std::vector<core::uuid>{target.object};
        core::json::document sets = core::json::document::array();
        usize without = 0;
        for (const core::uuid &object : objects) {
            const ecs::entity entity = scene.find_guid(object);
            if (entity.is_null()) {
                continue;
            }
            const std::vector<material_place> places = places_of(scene, entity, target.slot);
            if (places.empty()) {
                ++without;
            }
            for (const material_place &place : places) {
                if (place.held != material) {
                    sets.push_back(core::json::object({
                      {"entity", object.to_string()}, {"path", place.path}, {"value", material.to_string()},
                    }));
                }
            }
        }
        const bool several = context.is_multiple_asset_drag(material);
        if (sets.root().size() != 0 &&
          !support::run_command(context, "component.set_many", core::json::object({{"sets", sets}})).has_value()) {
            return;
        }
        if (without != 0) {
            CONJURE_LOG_INFO(
              LOG_EDITOR, "'{}' is on {} of the {} selected objects. The others don't have that part.",
              path, objects.size() - without, objects.size()
            );
        }
        if (several) {
            CONJURE_LOG_INFO(LOG_EDITOR, "Only '{}' was used. Drag one material at a time.", path);
        }
    }
#else
    bool is_material(editor_context &, const core::uuid &) {
        return false;
    }

    material_target material_target_at(editor_context &, const math::vec2 &, f32) {
        return {};
    }

    bool takes_material(editor_context &, const core::uuid &) {
        return false;
    }

    void drop_material(editor_context &, const core::uuid &, const material_target &) {}
#endif
}
