#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "scene_test_fixture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_labels.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"
#include "conjure/scene/scene.h"

#include <format>
#include <memory>
#include <string_view>

// entity_label.h: how messages name an entity (#552).

using namespace conjure;

TEST_SUITE("scene/entity_label") {

    TEST_CASE("label_of - the number and the name, or the number alone") {
        scene_test::scene_fixture fixture = {};
        ecs::world &world = fixture.world;
        const ecs::entity named = fixture.create("Sphere");
        CHECK(scene::label_of(world, named).text == std::format("{} (Sphere)", named));
        CHECK(scene::label_of(world, named).subject.object == fixture.active().guid_of(named));
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        const ecs::entity bare = created.value();
        CHECK(scene::label_of(world, bare).text == std::format("{}", bare));
        CHECK(scene::label_of(world, bare).subject.object.is_null());
        CONJURE_REQUIRE_OK(world.add<scene::name>(bare));
        CHECK(scene::label_of(world, bare).text == std::format("{}", bare));
        CONJURE_REQUIRE_OK(fixture.active().destroy_now(named));
        CHECK(scene::label_of(world, named).text == std::format("{}", named));
        CHECK(scene::label_of(world, named).subject.object.is_null());
        CHECK(scene::label_of(world, ecs::NULL_ENTITY).text == std::format("{}", ecs::NULL_ENTITY));
        // It was never one of the scene's.
        CONJURE_REQUIRE_OK(world.destroy_entity(bare));
    }

    TEST_CASE("name_label_of - the name, or the number in words, with the scene id") {
        scene_test::scene_fixture fixture = {};
        ecs::world &world = fixture.world;
        const ecs::entity named = fixture.create("Sphere");
        CHECK(scene::name_label_of(world, named).text == "Sphere");
        CHECK(scene::name_label_of(world, named).subject.object == fixture.active().guid_of(named));
        CONJURE_REQUIRE_OK(fixture.active().destroy_now(named));
        CHECK(scene::name_label_of(world, named).text == std::format("entity {}", named.index));
    }

    TEST_CASE("message_label - the entity module names objects as the scene does, of a file too") {
        scene_test::scene_fixture fixture = {};
        ecs::world &world = fixture.world;
        const ecs::entity named = fixture.create("Sphere");
        CHECK(ecs::message_label(world, named).text == std::format("{} (Sphere)", named));
        CHECK(ecs::message_label(world, named).subject.object == fixture.active().guid_of(named));
        const core::uuid id = core::uuid::generate();
        const auto file = core::json::document::parse(std::format(R"({{"entities": [{{"components": {{
          "conjure.scene.guid": {{"value": "{}"}}, "conjure.scene.name": {{"value": "Crate"}}, "game.lost": {{}}
        }}}}]}})", id));
        CONJURE_REQUIRE_OK(file);
        core::log_subject subject = {};
        const auto sink = std::make_shared<core::callback_log_sink>([&subject](const core::log_message &message) {
            if (message.text.find("game.lost") != std::string_view::npos) {
                subject = message.subject;
            }
        });
        testing::log_capture logs = {};
        core::log::add_sink(sink);
        const auto archive = ecs::read_archive_json(
          file.value().root(), world.registry(), ecs::archive_source::PERSISTED
        );
        core::log::remove_sink(sink);
        CONJURE_REQUIRE_OK(archive);
        CHECK(logs.contains("entity 0 (Crate): unknown component 'game.lost' preserved"));
        CHECK(subject.object == id);
    }

    TEST_CASE("message_label - without a scene's components it is the number") {
        const ecs::component_registry registry = {};
        ecs::world world(registry);
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CHECK(ecs::message_label(world, created.value()).text == std::format("{}", created.value()));
        CHECK(ecs::message_label(registry, 7, core::json::value{}).text == "7");
    }
}
