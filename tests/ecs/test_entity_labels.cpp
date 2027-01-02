#include "conjure/testing/doctest.h"

#include "conjure/ecs/entity_labels.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"

#include <format>

// entity_labels.h: how messages name an entity where no scene is known (#552, #554). The names a scene brings are in
// tests/scene/test_entity_label.cpp.

using namespace conjure;

namespace {
    constexpr core::uuid OBJECT(0x1111, 0x2222);

    core::log_label live_label(const ecs::world &world, ecs::entity target) {
        return core::log_label{
          .text = std::format("{} of {}", target, world.entity_count()),
          .subject = core::log_subject{.object = OBJECT},
        };
    }

    core::log_label stored_label(usize index, const core::json::value &components) {
        return core::log_label{.text = std::format("{} {}", index, components["name"].as_string())};
    }
}

TEST_SUITE("ecs/entity_labels") {

    TEST_CASE("message_label - without labels of its own it is the number") {
        const ecs::component_registry registry = {};
        ecs::world world(registry);
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        const core::log_label label = ecs::message_label(world, created.value());
        CHECK(label.text == std::format("{}", created.value()));
        CHECK(label.subject.object.is_null());
        CHECK(ecs::message_label(registry, 7, core::json::value{}).text == "7");
    }

    TEST_CASE("message_label - the registered labels name an entity of the world and one of a file") {
        ecs::component_registry registry = {};
        registry.set_labels({.live = &live_label, .stored = &stored_label});
        ecs::world world(registry);
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        const core::log_label label = ecs::message_label(world, created.value());
        CHECK(label.text == std::format("{} of 1", created.value()));
        CHECK(label.subject.object == OBJECT);
        const auto components = core::json::object({{"name", "Crate"}});
        CHECK(ecs::message_label(registry, 7, components.root()).text == "7 Crate");
    }
}
