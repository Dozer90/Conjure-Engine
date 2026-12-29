#include "editor/core/view_placement.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/selection_set.h"

#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/main_camera.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
#endif

#include <array>
#include <cmath>

namespace conjure::editor::view_placement {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        [[nodiscard]] const renderer::camera_component *placement_camera(editor_context &context, ecs::entity target) {
            constexpr core::string_id NAME(renderer::CAMERA_COMPONENT_TYPE_NAME);
            const auto id = context.components().find(NAME);
            const ecs::world &world = context.world();
            if (target.is_null() || !id.is_valid() || !world.has_raw(target, id)) {
                return nullptr;
            }
            return static_cast<const renderer::camera_component *>(world.get_raw(target, id));
        }

        [[nodiscard]] bool placement_matches(const math::vec3 &a, const math::vec3 &b) {
            // Absolute errors, so a long distance from the origin cannot excuse moving a camera metres away.
            return glm::length(a - b) <= 1.0e-4f;
        }
    }
#endif

    // The propagated matrices can still describe the previous frame. Multiplying TRS values instead of
    // matrices would lose shear introduced by a rotated child under unequal scales.
    std::optional<math::mat4> world_matrix(const scene::scene &scene, ecs::entity entity) {
        // Use the same evaluation order as transform propagation. Summing a small offset into a large
        // parent translation first can erase it before the next ancestor cancels that translation.
        std::array<ecs::entity, scene::MAX_HIERARCHY_DEPTH> chain = {};
        usize count = 0;
        while (!entity.is_null()) {
            if (count == chain.size()) {
                return std::nullopt;
            }
            chain[count++] = entity;
            entity = scene.tree().parent_of(entity);
        }
        math::mat4 result(1.0f);
        for (usize index = 0; index < count; ++index) {
            const auto local = scene.local_transform_of(chain[count - 1 - index]);
            if (!local.has_value()) {
                return std::nullopt;
            }
            result = result * local->to_matrix();
        }
        return result;
    }

    bool has_camera(editor_context &context, ecs::entity target) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return placement_camera(context, target) != nullptr;
#else
        CONJURE_UNUSED(context);
        CONJURE_UNUSED(target);
        return false;
#endif
    }

    ecs::entity alignment_target(editor_context &context) {
        if (!context.has_scene()) {
            return {};
        }
        ecs::entity selected = {};
        for (const auto &guid : context.selection().guids()) {
            const auto candidate = context.scene().find_guid(guid);
            if (has_camera(context, candidate)) {
                if (!selected.is_null()) {
                    return engine::find_main_camera(context.world());
                }
                selected = candidate;
            }
        }
        return selected.is_null() ? engine::find_main_camera(context.world()) : selected;
    }

    core::result<camera_pose> camera_from_view(editor_context &context, ecs::entity target) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto *camera = placement_camera(context, target);
        if (camera == nullptr) {
            return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND, "Select a camera or enable one.");
        }
        const auto before = context.scene().local_transform_of(target);
        const auto parentEntity = context.scene().tree().parent_of(target);
        const auto parent = world_matrix(context.scene(), parentEntity).value_or(math::mat4(0.0f));
        const f32 determinant = glm::determinant(parent);
        if (!before || !std::isfinite(determinant) || determinant == 0.0f) {
            return core::make_error(protocol_error_code::INVALID_ARGS,
              "Check the camera transform. A parent with zero scale can't place a camera.");
        }
        const auto &view = context.camera();
        const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
        const auto basis = glm::transpose(math::mat3(view.view_matrix()));
        auto position = view.position();
        if (twoD) {
            const auto current = parent * before->to_matrix();
            if (glm::length(math::vec3(current[2])) > 1.0e-6f
              && placement_matches(glm::normalize(math::vec3(current[2])), math::vec3(0.0f, 0.0f, 1.0f))) {
                position.z = current[3].z;
            }
        }

        // The renderer looks down -Z, then projects +Y off that direction. Removing the local Z
        // component of the inverse-mapped up vector therefore preserves the rendered up, even with shear.
        const auto inverse = glm::inverse(parent);
        const auto z = glm::normalize(math::mat3(inverse) * basis[2]) * std::copysign(1.0f, before->scale.z);
        const auto up = math::mat3(inverse) * basis[1] * std::copysign(1.0f, before->scale.y);
        const auto x = glm::normalize(glm::cross(up, z));
        camera_pose pose = {};
        pose.local = *before;
        pose.local.position = math::vec3(inverse * math::vec4(position, 1.0f));
        pose.local.rotation = glm::normalize(glm::quat_cast(math::mat3(x, glm::cross(z, x), z)));
        pose.orthographic = twoD || view.is_orthographic();
        pose.lens = pose.orthographic ? view.orthographic_height() : view.vertical_fov();

        const auto world = parent * pose.local.to_matrix();
        if (!(glm::length(math::vec3(world[1])) > 1.0e-6f && glm::length(math::vec3(world[2])) > 1.0e-6f)) {
            return core::make_error(protocol_error_code::INVALID_ARGS,
              "The camera's up or forward axis has collapsed. Check its scale and its parents' scales.");
        }
        const auto rendered = renderer::make_camera_view(*camera, world, {});
        const auto actual = math::mat3(rendered.viewFromWorld);
        const auto wanted = math::mat3(view.view_matrix());
        if (!placement_matches(rendered.cameraPosition, position) || !placement_matches(actual[0], wanted[0])
          || !placement_matches(actual[1], wanted[1]) || !placement_matches(actual[2], wanted[2])) {
            return core::make_error(protocol_error_code::INVALID_ARGS,
              "The camera can't match this view accurately. Check its parent's scale and distance from the origin.");
        }
        const auto &data = camera->cameraData;
        const auto projection = pose.orthographic ? renderer::projection_type::ORTHOGRAPHIC :
          renderer::projection_type::PERSPECTIVE;
        pose.unchanged = data.projection == projection &&
          (pose.orthographic ? data.orthographicHeight : data.verticalFovRadians) == pose.lens &&
          before->position == pose.local.position &&
          (before->rotation == pose.local.rotation || before->rotation == -pose.local.rotation);
        return pose;
#else
        CONJURE_UNUSED(context);
        CONJURE_UNUSED(target);
        return core::make_error(protocol_error_code::COMPONENT_NOT_FOUND, "This build has no cameras.");
#endif
    }
}
