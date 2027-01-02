#include "conjure/ecs/entity_labels.h"

#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"

#include <format>

namespace conjure::ecs {

    core::log_label message_label(const world &world, entity target) {
        const entity_labels &labels = world.registry().labels();
        return labels.live != nullptr ? labels.live(world, target) : core::log_label{.text = std::format("{}", target)};
    }

    core::log_label message_label(
      const component_registry &registry,
      usize index,
      const core::json::value &components
    ) {
        const entity_labels &labels = registry.labels();
        return labels.stored != nullptr ? labels.stored(index, components) :
          core::log_label{.text = std::format("{}", index)};
    }
}
