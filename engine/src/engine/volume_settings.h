#pragma once

#include "conjure/core/math.h"
#include "conjure/ecs/entity.h"
#include "conjure/renderer/components.h"

#include <variant>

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

    // On the main thread, after the scene winners and before camera overrides. A free view supplies a
    // position directly. A camera without a pose keeps the scene groups, as it did before local volumes.
    void apply_volume_settings(
      const ecs::world &world,
      const std::variant<ecs::entity, math::vec3> &camera,
      renderer::resolved_render_settings &resolved
    );
}
