#pragma once

#include "conjure/ecs/entity.h"

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

namespace conjure::core::json {
    class value;
}

namespace conjure::ecs {
    class component_registry;
    class world;

    /// <summary>
    /// How the messages of a module that knows no scene name an entity. This module has no names of its own, so the
    /// one that brings them registers these with the components (component_registry::set_labels).
    /// </summary>
    struct entity_labels {
        core::log_label (*live)(const world &world, entity target) = nullptr;
        /// An entity of a file that is being read: its place in the file and its components.
        core::log_label (*stored)(usize index, const core::json::value &components) = nullptr;
    };

    /// <summary>
    /// How a message names an entity of the world: as the registered labels do, else by its number.
    /// </summary>
    [[nodiscard]] CONJURE_API core::log_label message_label(const world &world, entity target);

    /// <summary>
    /// How a message names an entity of a file that is being read: as the registered labels do, else by its place.
    /// </summary>
    [[nodiscard]] CONJURE_API core::log_label message_label(
      const component_registry &registry,
      usize index,
      const core::json::value &components
    );
}
