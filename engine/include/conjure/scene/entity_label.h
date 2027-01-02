#pragma once

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/ecs/entity.h"

namespace conjure::core::json {
    class value;
}

namespace conjure::ecs {
    class world;
}

namespace conjure::scene {

    /// <summary>
    /// How a message names an entity: its number and its name, "2:1 (Sphere)". An entity without a name, and one
    /// that is not alive, has its number alone. Meant for the arguments of CONJURE_LOG_WARN and its siblings, which
    /// evaluate them only for a message that is shown. The label carries the entity's scene id, so the editor's
    /// Console can lead from the message to the entity.
    /// </summary>
    [[nodiscard]] CONJURE_API core::log_label label_of(const ecs::world &world, ecs::entity entity);

    /// <summary>
    /// How a message names an entity of a file that is being read: its place in the file and its name, "74 (Sphere)".
    /// </summary>
    [[nodiscard]] CONJURE_API core::log_label stored_label_of(usize index, const core::json::value &components);

    /// <summary>
    /// How a sentence names an entity: its name, or "entity 12" (its index) without one. Carries its scene id too.
    /// </summary>
    [[nodiscard]] CONJURE_API core::log_label name_label_of(const ecs::world &world, ecs::entity entity);
}
