#include "conjure/scene/entity_label.h"

#include "conjure/scene/components.h"

#include "conjure/ecs/world.h"

#include <format>

std::string conjure::scene::label_of(const ecs::world &world, ecs::entity entity) {
    const name *given = world.is_alive(entity) ? world.get<name>(entity) : nullptr;
    if (given == nullptr || given->value.view().empty()) {
        return std::format("{}", entity);
    }
    return std::format("{} ({})", entity, given->value.view());
}
