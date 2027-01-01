#include "conjure/testing/doctest.h"

#include "scene_test_fixture.h"

#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"
#include "conjure/scene/scene.h"

#include <format>

// entity_label.h: how messages name an entity (#552).

using namespace conjure;

TEST_SUITE("scene/entity_label") {

    TEST_CASE("label_of - the number and the name, or the number alone") {
        scene_test::scene_fixture fixture = {};
        ecs::world &world = fixture.world;
        const ecs::entity named = fixture.create("Sphere");
        CHECK(scene::label_of(world, named) == std::format("{} (Sphere)", named));
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        const ecs::entity bare = created.value();
        CHECK(scene::label_of(world, bare) == std::format("{}", bare));
        CONJURE_REQUIRE_OK(world.add<scene::name>(bare));
        CHECK(scene::label_of(world, bare) == std::format("{}", bare));
        CONJURE_REQUIRE_OK(fixture.active().destroy_now(named));
        CHECK(scene::label_of(world, named) == std::format("{}", named));
        CHECK(scene::label_of(world, ecs::NULL_ENTITY) == std::format("{}", ecs::NULL_ENTITY));
        // It was never one of the scene's.
        CONJURE_REQUIRE_OK(world.destroy_entity(bare));
    }
}
