#pragma once

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <string_view>

// Cameras and projection helpers (docs/design/02_renderer.md 4.2). Every projection is reverse-Z: depth is 1 at
// the near plane and falls towards 0 with distance, for perspective and orthographic cameras alike, so a single
// GreaterOrEqual depth test serves every pass (R1). An orthographic view reaches 0 at its flat far plane. The renderer
// draws a perspective view without a far plane, because its far limit is a distance from the camera (R22).

namespace conjure::renderer {

    enum class projection_type : u8 {
        PERSPECTIVE = 0,
        ORTHOGRAPHIC
    };

    struct camera {
        projection_type projection = projection_type::PERSPECTIVE;
        f32 verticalFovRadians = 1.0472f;       // 60 degrees
        f32 orthographicHeight = 10.0f;         // world units visible vertically
        f32 nearPlane = 0.1f;
        // Perspective: a distance from the camera, and an object that reaches across it is drawn whole (R22).
        // Orthographic: measured straight ahead, and the picture is cut there.
        f32 farPlane = 1000.0f;

        [[nodiscard]] bool operator==(const camera &other) const noexcept = default;
    };

    /// <summary>
    /// Reverse-Z projection: near maps to depth 1, far to depth 0, for both projection types. The renderer draws a
    /// perspective view with depth = near / view depth instead, without this matrix's far plane (R22), so use this one
    /// for frustums and for where a point is on screen, not to turn that picture's depth into a distance. A
    /// non-positive aspect ratio, near plane or field of view, or a far plane at or before the near plane, asserts and
    /// yields the identity.
    /// </summary>
    [[nodiscard]] CONJURE_API math::mat4 clip_from_view(const camera &camera, f32 aspectRatio) noexcept;

    /// <summary>
    /// The inward-facing frustum planes of a clip-from-world matrix (reverse-Z aware: the near plane
    /// is the one at depth 1).
    /// </summary>
    [[nodiscard]] CONJURE_API math::frustum frustum_from_clip(const math::mat4 &clipFromWorld) noexcept;

    /// <summary>
    /// The world-space ray through a viewport position given in [0, 1] x [0, 1] (origin top-left, y
    /// down). The ray starts on the near plane; for a perspective camera it passes through the eye.
    /// The aspect ratio is the viewport's width over height (the design's signature omitted it, but a
    /// non-square viewport cannot be unprojected without it).
    /// </summary>
    [[nodiscard]] CONJURE_API math::ray ray_from_viewport(
      const camera &camera,
      const math::mat4 &worldFromView,
      math::vec2 viewportUv,
      f32 aspectRatio
    ) noexcept;

    /// <summary>
    /// The enumerator name of a projection type ("PERSPECTIVE").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(projection_type type) noexcept;
}
