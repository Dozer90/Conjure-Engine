#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/physics/physics_settings.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/core/log.h"
    #include "conjure/engine/log_category.h"
    #include "conjure/physics/physics_world.h"
#endif

#include <cmath>
#include <optional>
#include <string_view>

namespace conjure::engine::detail {

    // The old, unqualified "gravity" key belongs to games and may contain any JSON.
    inline constexpr std::string_view SCENE_GRAVITY = "conjure.physics.gravity";

    [[nodiscard]] inline std::optional<math::vec3> scene_gravity(const core::json::value &value) {
        if (!value.is_array() || value.size() != 3) {
            return std::nullopt;
        }
        math::vec3 gravity = {};
        for (i32 index = 0; index < 3; ++index) {
            const auto coordinate = value[static_cast<usize>(index)];
            const f64 number = coordinate.as_f64();
            if (!coordinate.is_number() || !std::isfinite(number)
              || std::abs(number) > static_cast<f64>(physics::MAX_GRAVITY_MAGNITUDE)) {
                return std::nullopt;
            }
            gravity[index] = static_cast<f32>(number);
        }
        if (glm::length(gravity) > physics::MAX_GRAVITY_MAGNITUDE) {
            return std::nullopt;
        }
        return gravity;
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    inline void apply_scene_gravity(
      physics::physics_world &world,
      const core::json::document &settings,
      const math::vec3 &fallback
    ) {
        const auto value = settings.root()[SCENE_GRAVITY];
        const auto gravity = scene_gravity(value);
        if (value.is_valid() && !gravity.has_value()) {
            CONJURE_LOG_WARN(LOG_ENGINE, "Invalid conjure.physics.gravity in the scene. Using the project gravity.");
        }
        const auto queued = world.set_gravity(gravity.value_or(fallback));
        if (!queued.has_value()) {
            CONJURE_LOG_WARN(LOG_ENGINE, "Could not set scene gravity. {}", queued.get_error().message());
        }
    }
#endif
}
