#include "editor/core/view_range.h"

#include "editor/core/scene_view_items.h"

#include "conjure/editor/editor_camera.h"

#include <algorithm>
#include <cmath>

namespace conjure::editor {

    view_sphere sphere_of(const pick_box &box) noexcept {
        if (!box.drawn) {
            return {.centre = box.origin};
        }
        if (box.sprite) {
            // A sheared quad has one diagonal longer than the other.
            const math::vec3 half = box.local.extents();
            const math::vec3 across = math::vec3(box.worldFromLocal[0]) * half.x;
            const math::vec3 up = math::vec3(box.worldFromLocal[1]) * half.y;
            return {
              .centre = math::vec3(box.worldFromLocal * math::vec4(box.local.center(), 1.0f)),
              .radius = std::max(glm::length(across + up), glm::length(across - up)),
            };
        }
        const math::aabb upright = world_box(box);
        return {.centre = upright.center(), .radius = glm::length(upright.extents())};
    }

    bool view_range::reaches(const math::vec3 &centre, f32 radius) const noexcept {
        if (!distance.has_value()) {
            return true;
        }
        const math::vec3 offset = centre - eye;
        const f32 reach = *distance + radius;
        return glm::dot(offset, offset) <= reach * reach;
    }

    bool view_range::reaches(const view_sphere &sphere) const noexcept {
        return reaches(sphere.centre, sphere.radius);
    }

    std::optional<world_segment> view_range::part_in_range(
      const math::vec3 &from, const math::vec3 &to
    ) const noexcept {
        if (reaches(from) && reaches(to)) {
            return world_segment{from, to};
        }
        // Where the line enters and leaves the sphere around the eye, as shares of the way from one end to the other.
        const f32 reach = distance.value_or(0.0f);
        const math::vec3 offset = from - eye;
        const math::vec3 way = to - from;
        const f32 lengthSquared = glm::dot(way, way);
        const f32 nearest = -glm::dot(offset, way);
        const f32 inside = nearest * nearest - lengthSquared * (glm::dot(offset, offset) - reach * reach);
        if (!(lengthSquared > 0.0f) || !(inside > 0.0f)) {
            return std::nullopt;
        }
        const f32 half = std::sqrt(inside);
        const f32 enters = std::max((nearest - half) / lengthSquared, 0.0f);
        const f32 leaves = std::min((nearest + half) / lengthSquared, 1.0f);
        if (!(enters < leaves)) {
            return std::nullopt;
        }
        return world_segment{from + way * enters, from + way * leaves};
    }

    view_range view_range_of(const editor_camera &camera) noexcept {
        if (camera.is_orthographic()) {
            return {};
        }
        return {.eye = camera.position(), .distance = camera.far_plane()};
    }

    math::mat4 picture_clip_from_world(const editor_camera &camera, f32 aspectRatio) noexcept {
        math::mat4 clipFromView = camera.projection_matrix(aspectRatio);
        if (!camera.is_orthographic()) {
            // What the projection becomes as its far plane goes to infinity: depth is near / view depth.
            clipFromView[2][2] = 0.0f;
            clipFromView[3][2] = camera.near_plane();
        }
        return clipFromView * camera.view_matrix();
    }
}
