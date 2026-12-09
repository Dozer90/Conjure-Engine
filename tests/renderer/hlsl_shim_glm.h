#pragma once

#include "hlsl_shim.h"

#include "conjure/core/math.h"

// Conversions between the engine's glm vectors and the HLSL shim's vectors (hlsl_shim.h), for the tests that feed
// a natively compiled shader file the values they compute with glm and compare its results with glm's.

namespace conjure::testing::hlsl {

    /// <summary>
    /// A glm vector as the shim's float3.
    /// </summary>
    [[nodiscard]] inline float3 to_shader(const math::vec3 &value) noexcept {
        return float3(value.x, value.y, value.z);
    }

    /// <summary>
    /// A shim float3 as a glm vector.
    /// </summary>
    [[nodiscard]] inline math::vec3 from_shader(const float3 &value) noexcept {
        return math::vec3(value.x, value.y, value.z);
    }
}
