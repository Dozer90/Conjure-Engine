#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// The key that switches a component off in an archive, "<name>:off" beside "<name>": it goes where its
// component goes, live or preserved, and nowhere without it.

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace switch_archive_test {

    struct lantern {
        std::string fuel = "oil";

        [[nodiscard]] bool operator==(const lantern &) const = default;
    };
}

CONJURE_REFLECT_STRUCT(switch_archive_test::lantern, "test.switch.lantern", CONJURE_FIELD(fuel));
CONJURE_COMPONENT(switch_archive_test::lantern, "test.switch.lantern");

using switch_archive_test::lantern;

namespace {

    constexpr std::string_view LANTERN_KEY = "\"test.switch.lantern\"";
    constexpr std::string_view LANTERN_OFF_KEY = "\"test.switch.lantern:off\"";

    /// <summary>
    /// The text of an archive with one entity that has the given members in its "components".
    /// </summary>
    [[nodiscard]] std::string entity_text(std::string_view components) {
        return "{\"entities\":[{\"components\":{" + std::string(components) + "}}]}";
    }

    [[nodiscard]] core::result<entity_archive> read(const std::string &text, const component_registry &registry) {
        const core::result<core::json::document> parsed = core::json::document::parse(text);
        REQUIRE(parsed.has_value());
        return read_archive_json(parsed.value().root(), registry);
    }

    [[nodiscard]] std::string write(const entity_archive &archive) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(write_archive_json(archive, out));
        return out.finish();
    }

    [[nodiscard]] std::string canonical(const std::string &text) {
        const core::result<core::json::document> parsed = core::json::document::parse(text);
        REQUIRE(parsed.has_value());
        return parsed.value().to_canonical_string();
    }

    [[nodiscard]] component_id register_lantern(component_registry &registry, bool switchable = true) {
        const core::result<component_id> id = registry.register_described(
          describe_component<lantern>(switchable ? component_flags::SWITCHABLE : component_flags::NONE)
        );
        CONJURE_REQUIRE_OK(id);
        return id.value();
    }

    /// <summary>
    /// Reads 'text', places it in 'target' and captures it again, as opening and saving a scene does.
    /// </summary>
    [[nodiscard]] std::string open_and_save(world &target, const std::string &text, entity *placed = nullptr) {
        core::result<entity_archive> loaded = read(text, target.registry());
        CONJURE_REQUIRE_OK(loaded);
        const core::result<entity> made =
          target.instantiate(std::make_shared<const entity_archive>(std::move(loaded).value()));
        CONJURE_REQUIRE_OK(made);
        if (placed != nullptr) {
            *placed = made.value();
        }
        const std::array<entity, 1> captured = {made.value()};
        const core::result<entity_archive> saved = entity_archive::capture(target, captured);
        CONJURE_REQUIRE_OK(saved);
        return write(saved.value());
    }
}

TEST_SUITE("ecs/component_switch_archive") {

    TEST_CASE("component switch archive - on and off survive saving and loading") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const component_id lanternId = register_lantern(fixture.registry);
        const core::result<entity> made = world.create_entity(fixture.mask<position, lantern>());
        CONJURE_REQUIRE_OK(made);
        CONJURE_REQUIRE_OK(world.set(made.value(), lantern{"wax"}));
        const std::array<entity, 1> captured = {made.value()};

        // On: the file says nothing about switches.
        const core::result<entity_archive> on = entity_archive::capture(world, captured);
        CONJURE_REQUIRE_OK(on);
        const std::string onText = write(on.value());
        CHECK(onText.find(":off") == std::string::npos);

        CONJURE_REQUIRE_OK(world.set_component_enabled(made.value(), lanternId, false));
        const core::result<entity_archive> off = entity_archive::capture(world, captured);
        CONJURE_REQUIRE_OK(off);
        const std::string offText = write(off.value());
        const std::string expected = entity_text(
          R"("test.position":{"x":0.0,"y":0.0,"z":0.0},"test.switch.lantern":{"fuel":"wax"},)"
          R"("test.switch.lantern:off":{})"
        );
        CHECK(canonical(offText) == canonical(expected));

        entity copy = {};
        CHECK(open_and_save(world, offText, &copy) == offText);
        CHECK_FALSE(world.is_component_enabled(copy, lanternId));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const lantern>(copy)).fuel == "wax");
        CHECK(open_and_save(world, onText, &copy) == onText);
        CHECK(world.is_component_enabled(copy, lanternId));
    }

    TEST_CASE("component switch archive - an archive with everything on is written as without switches") {
        const std::string text = entity_text(
          R"("test.position":{"x":1.0,"y":2.0,"z":3.0},"test.switch.lantern":{"fuel":"wax"},"zz.unknown":{"a":[1,2]})"
        );
        ecs_fixture plain = {};
        ecs_fixture switchable = {};
        CONJURE_UNUSED(register_lantern(plain.registry, false));
        CONJURE_UNUSED(register_lantern(switchable.registry));
        CHECK(open_and_save(plain.world, text) == open_and_save(switchable.world, text));
    }

    TEST_CASE("component switch archive - the off key may stand before its component") {
        ecs_fixture fixture = {};
        const component_id lanternId = register_lantern(fixture.registry);
        entity placed = {};
        const std::string saved = open_and_save(
          fixture.world,
          entity_text(R"("test.switch.lantern:off":{},"test.position":{},"test.switch.lantern":{"fuel":"wax"})"),
          &placed
        );
        CHECK_FALSE(fixture.world.is_component_enabled(placed, lanternId));
        CHECK(fixture.world.has<lantern>(placed));
        CHECK(saved.find(LANTERN_KEY) < saved.find(LANTERN_OFF_KEY));
        CHECK(saved.find(LANTERN_OFF_KEY) != std::string::npos);
    }

    TEST_CASE("component switch archive - a component of an unknown type stays off through save and load") {
        const std::string text =
          entity_text(R"("test.switch.lantern:off":{},"test.switch.lantern":{"fuel":"wax","more":[1]})");
        std::string saved = {};
        {
            ecs_fixture without = {};
            entity placed = {};
            saved = open_and_save(without.world, text, &placed);
            CHECK(canonical(saved) == canonical(text));
            CHECK(without.world.has_raw(placed, component_id{0}));
        }
        ecs_fixture with = {};
        const component_id lanternId = register_lantern(with.registry);
        entity placed = {};
        CONJURE_UNUSED(open_and_save(with.world, saved, &placed));
        CHECK(CONJURE_REQUIRE_NOT_NULL(with.world.get<const lantern>(placed)).fuel == "wax");
        CHECK_FALSE(with.world.is_component_enabled(placed, lanternId));
        CHECK_FALSE(with.world.has_raw(placed, component_id{0}));
    }

    TEST_CASE("component switch archive - a component whose module is not loaded stays off through save and load") {
        // The tag's name is registered all the while: read as a live tag it would have nothing to switch off,
        // and the next save would switch the component on.
        ecs_fixture fixture = {};
        const component_id lanternId = register_lantern(fixture.registry);
        const component_id tag = fixture.registry.info(lanternId).offTag;
        CONJURE_REQUIRE_OK(fixture.registry.detach_ops(lanternId));
        const std::string text =
          entity_text(R"("test.switch.lantern":{"fuel":"wax"},"test.switch.lantern:off":{})");
        entity placed = {};
        const std::string saved = open_and_save(fixture.world, text, &placed);
        CHECK(canonical(saved) == canonical(text));
        CHECK_FALSE(fixture.world.has_raw(placed, tag));

        CONJURE_REQUIRE_OK(
          fixture.registry.rebind_ops(lanternId, describe_component<lantern>(component_flags::SWITCHABLE))
        );
        CONJURE_UNUSED(open_and_save(fixture.world, saved, &placed));
        CHECK(fixture.world.has<lantern>(placed));
        CHECK_FALSE(fixture.world.is_component_enabled(placed, lanternId));
    }

    TEST_CASE("component switch archive - an off key without a component to switch off is dropped") {
        ecs_fixture fixture = {};
        std::string text = {};
        std::string expected = {};
        SUBCASE("the entity does not have the component") {
            CONJURE_UNUSED(register_lantern(fixture.registry));
            text = entity_text(R"("test.position":{},"test.switch.lantern:off":{})");
            expected = entity_text(R"("test.position":{"x":0.0,"y":0.0,"z":0.0})");
        }
        SUBCASE("nobody knows the name") {
            text = entity_text(R"("test.position":{},"test.nobody:off":{})");
            expected = entity_text(R"("test.position":{"x":0.0,"y":0.0,"z":0.0})");
        }
        SUBCASE("the type cannot be switched") {
            CONJURE_UNUSED(register_lantern(fixture.registry, false));
            text = entity_text(R"("test.switch.lantern":{"fuel":"wax"},"test.switch.lantern:off":{})");
            expected = entity_text(R"("test.switch.lantern":{"fuel":"wax"})");
        }
        testing::log_capture logs = {};
        CHECK(canonical(open_and_save(fixture.world, text)) == canonical(expected));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, ":off"));
    }

    TEST_CASE("component switch archive - an off key listed twice fails like any other") {
        ecs_fixture fixture = {};
        CONJURE_UNUSED(register_lantern(fixture.registry));
        CONJURE_CHECK_ERROR(
          read(
            entity_text(R"("test.switch.lantern:off":{},"test.switch.lantern":{},"test.switch.lantern:off":{})"),
            fixture.registry
          ),
          ecs_error::SERIALIZATION_FAILED
        );
    }

    TEST_CASE("component switch archive - a preserved off key does not switch off a live component") {
        // Read while the type was unknown, then the type arrives and the entity gets one of its own: the live
        // component is written, on, and the preserved pair is dropped as a pair.
        ecs_fixture fixture = {};
        entity placed = {};
        CONJURE_UNUSED(open_and_save(
          fixture.world,
          entity_text(R"("test.switch.lantern":{"fuel":"old"},"test.switch.lantern:off":{})"),
          &placed
        ));
        const component_id lanternId = register_lantern(fixture.registry);
        CONJURE_REQUIRE_OK(fixture.world.add<lantern>(placed, lantern{"new"}));
        const std::array<entity, 1> captured = {placed};
        const core::result<entity_archive> live = entity_archive::capture(fixture.world, captured);
        CONJURE_REQUIRE_OK(live);
        CHECK(canonical(write(live.value())) == canonical(entity_text(R"("test.switch.lantern":{"fuel":"new"})")));

        // Its own switch is written once.
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(placed, lanternId, false));
        const core::result<entity_archive> off = entity_archive::capture(fixture.world, captured);
        CONJURE_REQUIRE_OK(off);
        const std::string text = write(off.value());
        const std::string expected =
          entity_text(R"("test.switch.lantern":{"fuel":"new"},"test.switch.lantern:off":{})");
        CHECK(canonical(text) == canonical(expected));
        CONJURE_CHECK_OK(read(text, fixture.registry));
    }

    TEST_CASE("component switch archive - without_components takes the off tag along") {
        ecs_fixture fixture = {};
        const component_id lanternId = register_lantern(fixture.registry);
        const core::result<entity_archive> archive = read(
          entity_text(R"("test.position":{},"test.switch.lantern":{},"test.switch.lantern:off":{})"),
          fixture.registry
        );
        CONJURE_REQUIRE_OK(archive);
        const std::optional<entity_archive> rest =
          archive.value().without_components(std::span<const component_id>(&lanternId, 1));
        REQUIRE(rest.has_value());
        CHECK(rest->entries()[0].mask == fixture.mask<position>());
        CHECK(rest->entries()[0].components.size() == 1);
    }

    TEST_CASE("component switch archive - the world hash tells on from off") {
        ecs_fixture fixture = {};
        const component_id lanternId = register_lantern(fixture.registry);
        const core::result<entity> made = fixture.world.create_entity(fixture.mask<lantern>());
        CONJURE_REQUIRE_OK(made);
        const u64 on = world_hash(fixture.world);
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(made.value(), lanternId, false));
        CHECK(world_hash(fixture.world) != on);
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(made.value(), lanternId, true));
        CHECK(world_hash(fixture.world) == on);
    }
}
