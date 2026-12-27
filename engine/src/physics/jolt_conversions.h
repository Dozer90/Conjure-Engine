#pragma once

#include "physics/jolt_include.h"

#include "conjure/core/math/aabb.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/math/transform.h"

#include <Jolt/Geometry/AABox.h>
#include <Jolt/Math/Mat44.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>

#include <cmath>
#include <optional>

// The only place math types cross into Jolt (docs/design/14_physics.md P5). Every conversion goes through
// named components: math::quat is constructed (w, x, y, z) and stored x, y, z, w like JPH::Quat (R58), but
// neither side is handed a positional constructor of the other.

namespace conjure::physics::jolt {

    [[nodiscard]] inline JPH::Vec3 to_jolt(const math::vec3 &value) noexcept {
        return JPH::Vec3(value.x, value.y, value.z);
    }

    // Keep every bit Jolt already accepts. A scene deliberately retains a wider range of rounded inputs.
    // Use the scene's floor and a double length on the cold path so even a large finite input can be repaired.
    [[nodiscard]] inline std::optional<JPH::Quat> checked_rotation(const math::quat &value) noexcept {
        const JPH::Quat rotation(value.x, value.y, value.z, value.w);
        if (rotation.IsNormalized()) {
            return rotation;
        }
        const f64 x = static_cast<f64>(value.x);
        const f64 y = static_cast<f64>(value.y);
        const f64 z = static_cast<f64>(value.z);
        const f64 w = static_cast<f64>(value.w);
        const f64 squared = x * x + y * y + z * z + w * w;
        if (!std::isfinite(squared) || squared <= 1.0e-12) {
            return std::nullopt;
        }
        const f64 inverse = 1.0 / std::sqrt(squared);
        return JPH::Quat(
          static_cast<f32>(x * inverse),
          static_cast<f32>(y * inverse),
          static_cast<f32>(z * inverse),
          static_cast<f32>(w * inverse)
        );
    }

    [[nodiscard]] inline JPH::Quat to_jolt(const math::quat &value) noexcept {
        return checked_rotation(value).value_or(JPH::Quat::sIdentity());
    }

    [[nodiscard]] inline math::vec3 from_jolt(JPH::Vec3Arg value) noexcept {
        return math::vec3(value.GetX(), value.GetY(), value.GetZ());
    }

    [[nodiscard]] inline math::quat from_jolt(JPH::QuatArg value) noexcept {
        math::quat result = {};
        result.x = value.GetX();
        result.y = value.GetY();
        result.z = value.GetZ();
        result.w = value.GetW();
        return result;
    }

    [[nodiscard]] inline math::aabb from_jolt(const JPH::AABox &box) noexcept {
        math::aabb result = {};
        result.min = from_jolt(box.mMin);
        result.max = from_jolt(box.mMax);
        return result;
    }

    /// <summary>
    /// A world matrix (rotation then translation, unit scale) for a pose.
    /// </summary>
    [[nodiscard]] inline JPH::Mat44 to_jolt_matrix(const math::vec3 &position, const math::quat &rotation) noexcept {
        return JPH::Mat44::sRotationTranslation(to_jolt(rotation), to_jolt(position));
    }

    /// <summary>
    /// A unit-scale transform from a Jolt position and rotation.
    /// </summary>
    [[nodiscard]] inline math::transform to_transform(JPH::Vec3Arg position, JPH::QuatArg rotation) noexcept {
        math::transform result = {};
        result.position = from_jolt(position);
        result.rotation = from_jolt(rotation);
        return result;
    }
}
