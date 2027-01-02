#include "conjure/scene/entity_label.h"

#include "conjure/scene/components.h"

#include "conjure/core/json/document.h"
#include "conjure/ecs/world.h"

#include <format>
#include <string_view>

conjure::core::log_label conjure::scene::label_of(const ecs::world &world, ecs::entity entity) {
    core::log_label label = {.text = std::format("{}", entity)};
    if (!world.is_alive(entity)) {
        return label;
    }
    if (const name *given = world.get<name>(entity); given != nullptr && !given->value.view().empty()) {
        label.text += std::format(" ({})", given->value.view());
    }
    if (const guid *id = world.get<guid>(entity); id != nullptr) {
        label.subject.object = id->value;
    }
    return label;
}

conjure::core::log_label conjure::scene::stored_label_of(usize index, const core::json::value &components) {
    core::log_label label = {.text = std::format("{}", index)};
    const auto stored = [&components](std::string_view component) {
        return components[component]["value"].as_string();
    };
    if (const std::string_view given = stored("conjure.scene.name"); !given.empty()) {
        label.text += std::format(" ({})", given);
    }
    label.subject.object = core::uuid::parse(stored("conjure.scene.guid")).value_or(core::uuid{});
    return label;
}

conjure::core::log_label conjure::scene::name_label_of(const ecs::world &world, ecs::entity entity) {
    core::log_label label = label_of(world, entity);
    const name *given = world.is_alive(entity) ? world.get<name>(entity) : nullptr;
    label.text = given != nullptr && !given->value.view().empty() ? given->value.to_string() :
      std::format("entity {}", entity.index);
    return label;
}
