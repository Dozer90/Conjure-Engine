#pragma once

#include "conjure/core/api.h"
#include "conjure/ecs/entity.h"

#include <string>

namespace conjure::ecs {
    class world;
}

namespace conjure::scene {

    /// <summary>
    /// How a message names an entity: its number and its name, "2:1 (Sphere)". An entity without a name, and one
    /// that is not alive, has its number alone. Meant for the arguments of CONJURE_LOG_WARN and its siblings, which
    /// evaluate them only for a message that is shown.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string label_of(const ecs::world &world, ecs::entity entity);
}
