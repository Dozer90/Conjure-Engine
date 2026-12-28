#pragma once

#include "conjure/editor/picker.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <optional>

// What the picture of the editor's camera shows, for everything in the Scene view that has to agree with it: a drop, a
// selection box, the icons, the grid, and the lines of the other overlays. The renderer ends a perspective view at a
// distance from the camera and draws an object that reaches across it whole (docs/design/02_renderer.md R22). So the
// matrix of such a view has no far plane here, and its view_range says what is too far away. An orthographic view, 2D
// included, is cut by the flat far plane its matrix has, and its range has no limit. The rule is the renderer's own
// (its radial_far_limit is private to it). Private to the editor's libraries.

namespace conjure::editor {

    class editor_camera;

    /// <summary>
    /// A sphere around what the renderer draws of an object. A mark, which it draws nothing of, is a point.
    /// </summary>
    struct view_sphere {
        math::vec3 centre = math::vec3(0.0f);
        f32 radius = 0.0f;
    };

    /// <summary>
    /// The sphere by which the renderer decides whether the object is in range: half the diagonal of a mesh's upright
    /// box in the world, and half the longer diagonal of a sprite. For a camera or a light alone the entity's position.
    /// </summary>
    [[nodiscard]] view_sphere sphere_of(const pick_box &box) noexcept;

    /// <summary>
    /// A straight line in the world, by its ends.
    /// </summary>
    struct world_segment {
        math::vec3 from = math::vec3(0.0f);
        math::vec3 to = math::vec3(0.0f);
    };

    /// <summary>
    /// How far a view shows things, from its eye. No distance: the view's matrix has the limit, a flat far plane.
    /// </summary>
    struct view_range {
        math::vec3 eye = math::vec3(0.0f);
        std::optional<f32> distance = std::nullopt;

        /// <summary>
        /// Whether any part of the sphere is in range, so what it stands for is drawn, whole. A radius of 0 asks about
        /// a point.
        /// </summary>
        [[nodiscard]] bool reaches(const math::vec3 &centre, f32 radius = 0.0f) const noexcept;
        [[nodiscard]] bool reaches(const view_sphere &sphere) const noexcept;

        /// <summary>
        /// The part of a line in range, for one that belongs to no object (the grid's). The line itself when all of it
        /// is, nullopt when none is.
        /// </summary>
        [[nodiscard]] std::optional<world_segment> part_in_range(
          const math::vec3 &from, const math::vec3 &to
        ) const noexcept;

        [[nodiscard]] bool operator==(const view_range &) const = default;
    };

    [[nodiscard]] view_range view_range_of(const editor_camera &camera) noexcept;

    /// <summary>
    /// The camera's clip-from-world matrix (reverse-Z) as its picture is drawn, for a width over height: in perspective
    /// without a far plane. editor_camera::projection_matrix has one, for the rays and the gizmo.
    /// </summary>
    [[nodiscard]] math::mat4 picture_clip_from_world(const editor_camera &camera, f32 aspectRatio) noexcept;
}
