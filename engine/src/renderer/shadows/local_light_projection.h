#pragma once

#include "conjure/renderer/light.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>

// The shadow projections of local lights (docs/design/02_renderer.md R9, 3.4): a spot's one perspective tile along
// its direction, and a point light's six 90 degree faces, consecutive tiles in the order +X, -X, +Y, -Y, +Z, -Z.
// engine/shaders/shared/shadow_lookup.hlsli picks a point light's face by a direction's largest axis in that order
// (point_light_face); each face's frustum is exactly the set of directions it is picked for, so the two must
// change together (tests/renderer/test_shadow_lookup_reference.cpp checks them against each other). Every
// projection is reverse-Z from gpu::LOCAL_SHADOW_NEAR_PLANE to the light's range, at least twice the near plane.

namespace conjure::renderer {

    inline constexpr u32 POINT_LIGHT_FACE_COUNT = 6;

    /// <summary>
    /// Forward directions of the six point-light shadow faces (+X, -X, +Y, -Y, +Z, -Z).
    /// </summary>
    inline constexpr std::array<math::vec3, POINT_LIGHT_FACE_COUNT> CUBE_FACE_FORWARD = {
      math::vec3(1.0f, 0.0f, 0.0f),  math::vec3(-1.0f, 0.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f),
      math::vec3(0.0f, -1.0f, 0.0f), math::vec3(0.0f, 0.0f, 1.0f),  math::vec3(0.0f, 0.0f, -1.0f),
    };

    /// <summary>
    /// Up vectors of the six point-light shadow faces, in the order of CUBE_FACE_FORWARD.
    /// </summary>
    inline constexpr std::array<math::vec3, POINT_LIGHT_FACE_COUNT> CUBE_FACE_UP = {
      math::vec3(0.0f, 1.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f), math::vec3(0.0f, 0.0f, -1.0f),
      math::vec3(0.0f, 0.0f, 1.0f), math::vec3(0.0f, 1.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f),
    };

    /// <summary>
    /// The reverse-Z clip-from-world matrix of a local light's shadow tile: a square perspective of fovRadians from
    /// gpu::LOCAL_SHADOW_NEAR_PLANE to the light's range (at least twice the near plane), looking along the
    /// light's direction for a spot (face ignored) and along CUBE_FACE_FORWARD[face] for a point light (face below
    /// POINT_LIGHT_FACE_COUNT; the renderer passes a quarter turn, which makes the six faces tile every direction).
    /// </summary>
    [[nodiscard]] math::mat4 local_light_clip_from_world(const light &value, u32 face, f32 fovRadians) noexcept;
}
