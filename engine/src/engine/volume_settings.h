#pragma once

#include "conjure/core/math.h"
#include "conjure/ecs/entity.h"
#include "conjure/renderer/components.h"

#include <string_view>
#include <variant>
#include <vector>

namespace conjure::ecs {
    class world;
}

namespace conjure::engine {

    // The strongest blends last. Extraction and live queries store different poses, but use the same keys.
    template <typename Candidate>
    [[nodiscard]] bool volume_precedes(const Candidate &a, const Candidate &b) noexcept {
        if (a.component->priority != b.component->priority) {
            return a.component->priority < b.component->priority;
        }
        if (a.guid.is_null() != b.guid.is_null()) {
            return a.guid.is_null();
        }
        return a.guid != b.guid ? a.guid > b.guid : a.entity.index > b.entity.index;
    }

    // In application order, including layers later replaced. A full weight erases earlier contributions
    // to the field. For a camera-owned group the camera is inserted immediately before the first layer
    // with afterCamera set, or last when none qualify.
    struct volume_setting {
        ecs::entity entity = {};
        std::string_view field = {};
        renderer::render_settings_group group = {};
        i32 priority = 0;
        f32 weight = 0.0f;
        bool afterCamera = false;
    };

    // On the main thread, with any camera groups already set on the resolution. A free view supplies
    // a position directly. Without a pose, keep the configured groups. Only the Inspector needs layers.
    // Returns whether the scene has regions, so a second camera can skip an empty scene.
    bool apply_volume_settings(
      const ecs::world &world,
      const std::variant<ecs::entity, math::vec3> &camera,
      renderer::resolved_render_settings &resolved,
      std::vector<volume_setting> *layers = nullptr
    );
}
