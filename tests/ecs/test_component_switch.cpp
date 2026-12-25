#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/assert_capture.h"

#include "conjure/core/event.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/random.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/chunk_view.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/view.h"
#include "conjure/ecs/world.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Components that can be switched off (component_flags::SWITCHABLE): the off tag the registry brings, what
// queries and observers make of an off component, and that no off tag is ever left without its component.
// Every fixture validates its world when it goes, which includes the last point (world::validate).

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace switch_test {

    struct lamp {
        f32 power = 1.0f;

        [[nodiscard]] bool operator==(const lamp &) const = default;
    };

    /// <summary>
    /// Not trivially copyable: its value has to survive the move to another archetype.
    /// </summary>
    struct speaker {
        std::string sound = "default";

        [[nodiscard]] bool operator==(const speaker &) const = default;
    };
}

CONJURE_REFLECT_STRUCT(switch_test::lamp, "test.switch.lamp", CONJURE_FIELD(power));
CONJURE_REFLECT_STRUCT(switch_test::speaker, "test.switch.speaker", CONJURE_FIELD(sound));
CONJURE_COMPONENT(switch_test::lamp, "test.switch.lamp");
CONJURE_COMPONENT(switch_test::speaker, "test.switch.speaker");

using switch_test::lamp;
using switch_test::speaker;

namespace {

    /// <summary>
    /// The ecs fixture with two switchable types.
    /// </summary>
    struct switch_fixture : ecs_fixture {
        component_id lampId = {};
        component_id speakerId = {};

        switch_fixture() {
            const core::result<component_id> first = registry.register_component<lamp>(component_flags::SWITCHABLE);
            const core::result<component_id> second =
              registry.register_component<speaker>(component_flags::SWITCHABLE);
            CONJURE_REQUIRE_OK(first);
            CONJURE_REQUIRE_OK(second);
            lampId = first.value();
            speakerId = second.value();
        }

        [[nodiscard]] component_id off(component_id id) const {
            return registry.info(id).offTag;
        }

        /// <summary>
        /// An entity with a position and a lamp of the given power, switched on or off.
        /// </summary>
        [[nodiscard]] entity make_lamp(f32 power, bool enabled) {
            const core::result<entity> made = world.create_entity(mask<position, lamp>());
            CONJURE_REQUIRE_OK(made);
            CONJURE_REQUIRE_OK(world.set(made.value(), lamp{power}));
            CONJURE_REQUIRE_OK(world.set_component_enabled(made.value(), lampId, enabled));
            return made.value();
        }
    };

    /// <summary>
    /// Every ADDED and REMOVED of the lamp and the speaker, in order, with the lamp's power at that moment.
    /// </summary>
    struct event_log {
        std::vector<std::string> lines = {};

        void watch(switch_fixture &fixture) {
            for (const component_id id : {fixture.lampId, fixture.speakerId}) {
                const std::string name = id == fixture.lampId ? "lamp" : "speaker";
                for (const component_event event : {component_event::ADDED, component_event::REMOVED}) {
                    const std::string what = event == component_event::ADDED ? "+" : "-";
                    CHECK(fixture.world.observe(id, event,
                      [this, name, what](ecs::world &owner, entity target, component_id, command_buffer &) {
                          const lamp *value = std::as_const(owner).get<lamp>(target);
                          const speaker *sound = std::as_const(owner).get<speaker>(target);
                          std::string line = what + name;
                          if (name == "lamp") {
                              line += value == nullptr ? " gone" : " " + std::to_string(static_cast<i32>(value->power));
                          } else {
                              line += sound == nullptr ? " gone" : " " + sound->sound;
                          }
                          lines.push_back(std::move(line));
                      }).is_valid());
                }
            }
        }

        [[nodiscard]] std::vector<std::string> take() {
            return std::exchange(lines, {});
        }
    };

    using lines = std::vector<std::string>;

    /// <summary>
    /// The entities a view of the lamp visits, in ascending index order.
    /// </summary>
    template <typename ViewType>
    [[nodiscard]] std::vector<entity> visited(ViewType target) {
        std::vector<entity> seen = {};
        target.for_each_chunk([&seen](chunk_view &chunk) {
            const std::span<const entity> rows = chunk.entities();
            seen.insert(seen.end(), rows.begin(), rows.end());
        });
        std::sort(seen.begin(), seen.end(), [](entity left, entity right) {
            return left.index < right.index;
        });
        return seen;
    }

    [[nodiscard]] dynamic_component_desc dynamic_lamp(
      std::span<const dynamic_field_desc> fields,
      component_flags flags
    ) {
        dynamic_component_desc desc = {};
        desc.name = core::string_id("test.switch.dynamic");
        desc.fields = fields;
        desc.size = static_cast<u32>(fields.size() * sizeof(f32));
        desc.alignment = 4;
        desc.flags = flags;
        return desc;
    }

    [[nodiscard]] std::array<dynamic_field_desc, 1> dynamic_field() {
        return {dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0}};
    }

    [[nodiscard]] component_type_desc lamp_desc(bool switchable) {
        return describe_component<lamp>(switchable ? component_flags::SWITCHABLE : component_flags::NONE);
    }
}

TEST_SUITE("ecs/component_switch") {

    TEST_CASE("component switch - registering a switchable type brings its off tag") {
        component_registry registry = {};
        std::vector<std::string> registered = {};
        const u32 before = registry.count();
        const core::event_subscription listening = registry.on_registered().subscribe(
          [&registered](const component_info &info) {
              registered.push_back(info.name.to_string());
          }
        );
        const core::result<component_id> id = registry.register_component<lamp>(component_flags::SWITCHABLE);
        CONJURE_REQUIRE_OK(id);
        CHECK(registry.count() == before + 2);
        const component_info &type = registry.info(id.value());
        CHECK(type.is_switchable());
        REQUIRE(type.offTag.is_valid());
        CHECK_FALSE(type.switches.is_valid());
        const component_info &tag = registry.info(type.offTag);
        CHECK(tag.id == type.offTag);
        CHECK(tag.switches == id.value());
        CHECK(tag.name.to_string() == "test.switch.lamp:off");
        CHECK(registry.find(core::string_id("test.switch.lamp:off")) == type.offTag);
        CHECK(tag.is_tag());
        CHECK_FALSE(tag.is_transient());
        CHECK_FALSE(tag.is_switchable());
        CHECK(has_flag(tag.flags, component_flags::EDITOR_HIDDEN));
        CHECK(registered == lines{"test.switch.lamp", "test.switch.lamp:off"});

        // Again, with the switch or without it: the same type, and it keeps what it has.
        const core::result<component_id> again = registry.register_component<lamp>(component_flags::SWITCHABLE);
        const core::result<component_id> plain = registry.register_component<lamp>();
        CONJURE_REQUIRE_OK(again);
        CONJURE_REQUIRE_OK(plain);
        CHECK(again.value() == id.value());
        CHECK(plain.value() == id.value());
        CHECK(registry.info(id.value()).is_switchable());
        CHECK(registry.count() == before + 2);

        // A type without the flag has neither.
        const core::result<component_id> other = registry.register_component<position>();
        CONJURE_REQUIRE_OK(other);
        CHECK_FALSE(registry.info(other.value()).is_switchable());
        CHECK_FALSE(registry.info(other.value()).offTag.is_valid());
    }

    TEST_CASE("component switch - a type and its off tag are refused together") {
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = dynamic_field();
        while (registry.count() < MAX_COMPONENTS - 1) {
            dynamic_component_desc filler = dynamic_lamp(fields, component_flags::NONE);
            filler.name = core::string_id("test.switch.fill." + std::to_string(registry.count()));
            CONJURE_REQUIRE_OK(registry.register_dynamic(filler));
        }
        CONJURE_CHECK_ERROR(
          registry.register_component<lamp>(component_flags::SWITCHABLE),
          ecs_error::COMPONENT_LIMIT_REACHED
        );
        CHECK(registry.count() == MAX_COMPONENTS - 1);
        CHECK_FALSE(registry.find(core::string_id("test.switch.lamp")).is_valid());
        CHECK_FALSE(registry.find(core::string_id("test.switch.lamp:off")).is_valid());
        // One id is enough for a type without a switch, and a type that gains one finds no room for its tag.
        const core::result<component_id> plain = registry.register_component<lamp>();
        CONJURE_REQUIRE_OK(plain);
        CONJURE_CHECK_ERROR(registry.rebind_ops(plain.value(), lamp_desc(true)), ecs_error::COMPONENT_LIMIT_REACHED);
        CHECK_FALSE(registry.info(plain.value()).is_switchable());
    }

    TEST_CASE("component switch - what cannot be switched") {
        component_registry registry = {};
        CONJURE_CHECK_ERROR(
          registry.register_component<player_tag>(component_flags::SWITCHABLE),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          registry.register_component<transient_component>(component_flags::SWITCHABLE | component_flags::TRANSIENT),
          core::error_code::INVALID_ARGUMENT
        );
        // The name of the tag is the registry's: a type that has it already stands in the way.
        dynamic_component_desc taken = {};
        taken.name = core::string_id("test.switch.lamp:off");
        CONJURE_REQUIRE_OK(registry.register_dynamic(taken));
        CONJURE_CHECK_ERROR(
          registry.register_component<lamp>(component_flags::SWITCHABLE),
          ecs_error::NAME_CONFLICT
        );
        CHECK_FALSE(registry.find(core::string_id("test.switch.lamp")).is_valid());

        // A runtime-described type without fields is a tag: the flag is dropped.
        const core::result<component_id> empty =
          registry.register_dynamic(dynamic_lamp({}, component_flags::SWITCHABLE));
        CONJURE_REQUIRE_OK(empty);
        CHECK(registry.info(empty.value()).is_tag());
        CHECK_FALSE(registry.info(empty.value()).is_switchable());
        CHECK_FALSE(registry.info(empty.value()).offTag.is_valid());
    }

    TEST_CASE("component switch - a redefined type gains and loses its switch with its fields") {
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = dynamic_field();
        const core::result<component_id> id = registry.register_dynamic(dynamic_lamp({}, component_flags::SWITCHABLE));
        CONJURE_REQUIRE_OK(id);
        world world(registry);

        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), dynamic_lamp(fields, component_flags::SWITCHABLE)));
        CHECK(registry.info(id.value()).is_switchable());
        const component_id tag = registry.info(id.value()).offTag;
        REQUIRE(tag.is_valid());
        CHECK(registry.info(tag).switches == id.value());
        const core::result<entity> holder = world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), id.value()));
        CONJURE_REQUIRE_OK(world.set_component_enabled(holder.value(), id.value(), false));
        CONJURE_REQUIRE_OK(world.remove_from_all(id.value()));
        CHECK_FALSE(world.has_raw(holder.value(), tag));

        // Without fields no switch. With fields again, the same tag.
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), dynamic_lamp({}, component_flags::SWITCHABLE)));
        CHECK_FALSE(registry.info(id.value()).is_switchable());
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), id.value()));
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(holder.value(), id.value(), false),
          ecs_error::COMPONENT_NOT_SWITCHABLE
        );
        CONJURE_REQUIRE_OK(world.remove_from_all(id.value()));
        const u32 count = registry.count();
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), dynamic_lamp(fields, component_flags::SWITCHABLE)));
        CHECK(registry.info(id.value()).offTag == tag);
        CHECK(registry.count() == count);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("component switch - switching keeps the value and answers its errors") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> made = world.create_entity(fixture.mask<position, speaker>());
        CONJURE_REQUIRE_OK(made);
        const entity target = made.value();
        CONJURE_REQUIRE_OK(world.set(target, speaker{"a sound longer than any small string buffer holds inline"}));
        CHECK(world.is_component_enabled(target, fixture.speakerId));

        CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.speakerId, false));
        CHECK_FALSE(world.is_component_enabled(target, fixture.speakerId));
        CHECK(world.has<speaker>(target));
        CHECK(world.mask_of(target).test(fixture.speakerId));
        CHECK_FALSE(world.active_mask_of(target).test(fixture.speakerId));
        CHECK(world.active_mask_of(target).test(fixture.id<position>()));
        CHECK(world.get_enabled<speaker>(target) == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const speaker>(target)).sound.starts_with("a sound longer"));
        CHECK(world.instance_count(fixture.speakerId) == 1);

        // The value can be changed while it is off, and the state it already has changes nothing.
        CONJURE_REQUIRE_OK(world.set(target, speaker{"changed"}));
        const u64 version = world.version();
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.speakerId, false));
        CHECK(world.version() == version);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.speakerId, true));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get_enabled<speaker>(target)).sound == "changed");
        CHECK_FALSE(world.has_raw(target, fixture.off(fixture.speakerId)));

        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, component_id{MAX_COMPONENTS - 1}, false),
          ecs_error::UNKNOWN_COMPONENT
        );
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, fixture.id<position>(), false),
          ecs_error::COMPONENT_NOT_SWITCHABLE
        );
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, fixture.off(fixture.speakerId), false),
          ecs_error::COMPONENT_NOT_SWITCHABLE
        );
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, fixture.lampId, false),
          ecs_error::COMPONENT_NOT_PRESENT
        );
        CONJURE_CHECK_ERROR(world.add_raw(target, fixture.off(fixture.lampId)), ecs_error::COMPONENT_NOT_PRESENT);
        CHECK_FALSE(world.is_component_enabled(target, fixture.lampId));
        {
            const iteration_scope scope = world.lock_iteration();
            testing::expect_assert asserts = {};
            CONJURE_CHECK_ERROR(
              world.set_component_enabled(target, fixture.speakerId, false),
              ecs_error::STRUCTURE_LOCKED
            );
            CHECK(asserts.count() == ASSERTS_PER_VIOLATION);
        }
        CONJURE_REQUIRE_OK(world.destroy_entity(target));
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, fixture.speakerId, false),
          ecs_error::ENTITY_NOT_ALIVE
        );
        CHECK_FALSE(world.is_component_enabled(target, fixture.speakerId));
        CHECK(world.active_mask_of(target).none());
        CHECK(world.get_enabled<speaker>(target) == nullptr);
    }

    TEST_CASE("component switch - a view skips an entity whose component is off") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const entity on = fixture.make_lamp(1.0f, true);
        const entity off = fixture.make_lamp(2.0f, false);
        const core::result<entity> without = world.create_entity(fixture.mask<position>());
        CONJURE_REQUIRE_OK(without);

        CHECK(visited(world.view<const lamp>()) == std::vector<entity>{on});
        CHECK(world.view<const lamp>().entity_count() == 1);
        // A type that is not switchable is visited as always.
        CHECK(visited(world.view<const position>()) == std::vector<entity>{on, off, without.value()});
        // Off is still held: "without" excludes it, so a loop that adds what is missing leaves it alone.
        CHECK(visited(world.view<const position>().without<lamp>()) == std::vector<entity>{without.value()});

        // maybe: the entity stays, the component is absent.
        u32 rows = 0;
        world.view<const position, maybe<const lamp>>().for_each([&](entity id, const position &, const lamp *value) {
            ++rows;
            CHECK((value != nullptr) == (id == on));
        });
        CHECK(rows == 3);

        // withoutEnabled: only the entity where the component is on is left out.
        query_desc desc = {};
        desc.with = fixture.mask<position>();
        desc.withoutEnabled = fixture.mask<lamp>();
        query notOn = world.create_query(desc);
        CHECK(notOn.entity_count() == 2);
        notOn.for_each_chunk([&](chunk_view &chunk) {
            for (const entity id : chunk.entities()) {
                CHECK(id != on);
            }
        });

        // Switching back brings it into every kind of view again, in a query that has matched before too.
        query kept = world.create_query(world.view<const lamp>().underlying().desc());
        CHECK(kept.entity_count() == 1);
        CONJURE_REQUIRE_OK(world.set_component_enabled(off, fixture.lampId, true));
        CONJURE_REQUIRE_OK(world.set_component_enabled(on, fixture.lampId, false));
        CHECK(visited(world.view<const lamp>()) == std::vector<entity>{off});
        CHECK(kept.entity_count() == 1);
        CHECK(kept.chunk(0).entities()[0] == off);
    }

    TEST_CASE("component switch - a chunk view does not show an off column") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const entity off = fixture.make_lamp(7.0f, false);
        const auto check = [&](chunk_view &chunk, bool included) {
            CHECK(chunk.has(fixture.lampId) == included);
            CHECK((chunk.column_data(fixture.lampId, false) != nullptr) == included);
            CHECK((std::as_const(chunk).column_data(fixture.lampId) != nullptr) == included);
            CHECK(chunk.column_stride(fixture.lampId) == (included ? sizeof(lamp) : 0u));
            CHECK((chunk.column_version(fixture.lampId) != 0) == included);
            CHECK(chunk.get_optional<const lamp>().empty() == !included);
            // These answer the same either way.
            CHECK_FALSE(chunk.is_enabled(fixture.lampId));
            CHECK(chunk.is_enabled(fixture.id<position>()));
            CHECK(chunk.has(fixture.off(fixture.lampId)));
        };
        query_desc desc = {};
        desc.with = fixture.mask<position>();
        query plain = world.create_query(desc);
        plain.for_each_chunk([&](chunk_view &chunk) {
            check(chunk, false);
        });
        chunk_view direct = plain.chunk(0);
        REQUIRE(direct.is_valid());
        check(direct, false);

        desc.includeSwitchedOff = true;
        query all = world.create_query(desc);
        all.for_each_chunk([&](chunk_view &chunk) {
            check(chunk, true);
        });
        chunk_view directAll = all.chunk(0);
        REQUIRE(directAll.is_valid());
        check(directAll, true);
        CHECK(directAll.get<const lamp>()[0].power == 7.0f);
        CHECK(directAll.entities()[0] == off);
        CHECK_FALSE(chunk_view().is_enabled(fixture.lampId));
    }

    TEST_CASE("component switch - including_off visits every holder in every kind of loop [parallel]") {
        for_each_job_mode([](core::jobs::job_system *jobs) {
            switch_fixture fixture = {};
            world &world = fixture.world;
            const entity on = fixture.make_lamp(1.0f, true);
            const entity off = fixture.make_lamp(2.0f, false);
            const std::vector<entity> both = {on, off};

            f32 power = 0.0f;
            world.view<const lamp>().including_off().for_each([&power](entity, const lamp &value) {
                power += value.power;
            });
            CHECK(power == 3.0f);
            CHECK(visited(world.view<const lamp>().including_off()) == both);
            // On a named view it stands alone, and a later refinement keeps it.
            auto named = world.view<const lamp>();
            named.including_off();
            named.with<position>();
            CHECK(visited(named) == both);

            frame_info frame = {};
            system_desc desc = {};
            desc.reads = ~component_mask{};
            system_scratch scratch = {};
            command_buffer commands(world);
            system_context context(world, frame, 0, world.bump_version(), commands, jobs, desc, scratch, true, 1);
            std::atomic<u32> plainRows = 0;
            world.view<const lamp>().parallel_for_each_chunk(context, [&](chunk_view &chunk, command_buffer &) {
                CHECK(chunk.get<const lamp>().size() == chunk.count());
                plainRows.fetch_add(chunk.count(), std::memory_order_relaxed);
            });
            CHECK(plainRows.load() == 1);
            std::atomic<u32> allRows = 0;
            world.view<const lamp>().including_off().parallel_for_each_chunk(
              context,
              [&](chunk_view &chunk, command_buffer &) {
                  CHECK(chunk.get<const lamp>().size() == chunk.count());
                  allRows.fetch_add(chunk.count(), std::memory_order_relaxed);
              }
            );
            CHECK(allRows.load() == 2);
        });
    }

    TEST_CASE("component switch - an add-where-missing loop leaves an off component and its value alone") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const entity off = fixture.make_lamp(5.0f, false);
        const core::result<entity> missing = world.create_entity(fixture.mask<position>());
        CONJURE_REQUIRE_OK(missing);
        for (u32 pass = 0; pass < 2; ++pass) {
            command_buffer commands(world);
            world.view<const position>().without<lamp>().for_each([&commands](entity id, const position &) {
                commands.add<lamp>(id, lamp{9.0f});
            });
            CONJURE_UNUSED(world.flush(commands));
        }
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const lamp>(off)).power == 5.0f);
        CHECK_FALSE(world.is_component_enabled(off, fixture.lampId));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get_enabled<lamp>(missing.value())).power == 9.0f);

        // A recorded add on a held component is a set: the value changes, the switch stays.
        command_buffer commands(world);
        commands.add<lamp>(off, lamp{6.0f});
        CONJURE_UNUSED(world.flush(commands));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const lamp>(off)).power == 6.0f);
        CHECK_FALSE(world.is_component_enabled(off, fixture.lampId));
    }

    TEST_CASE("component switch - observers hear off as REMOVED and on as ADDED") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        event_log log = {};
        log.watch(fixture);
        const entity target = fixture.make_lamp(3.0f, true);
        CHECK(log.take() == lines{"+lamp 1"});

        SUBCASE("directly") {
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, false));
            CHECK(log.take() == lines{"-lamp 3"});
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, false));
            CHECK(log.take().empty());
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, true));
            CHECK(log.take() == lines{"+lamp 3"});
        }
        SUBCASE("through the off tag, as a binding records it") {
            CONJURE_REQUIRE_OK(world.add_raw(target, fixture.off(fixture.lampId)));
            CHECK(log.take() == lines{"-lamp 3"});
            CHECK_FALSE(world.is_component_enabled(target, fixture.lampId));
            CONJURE_REQUIRE_OK(world.remove_raw(target, fixture.off(fixture.lampId)));
            CHECK(log.take() == lines{"+lamp 3"});
            CHECK(world.is_component_enabled(target, fixture.lampId));
        }
        SUBCASE("through a command buffer") {
            command_buffer commands(world);
            commands.set_component_enabled(target, fixture.lampId, false);
            CHECK(world.is_component_enabled(target, fixture.lampId));
            CONJURE_UNUSED(world.flush(commands));
            CHECK(log.take() == lines{"-lamp 3"});
            CHECK_FALSE(world.is_component_enabled(target, fixture.lampId));
            // The new value is in place when ADDED fires.
            commands.set<lamp>(target, lamp{4.0f});
            commands.set_component_enabled(target, fixture.lampId, true);
            CONJURE_UNUSED(world.flush(commands));
            CHECK(log.take() == lines{"+lamp 4"});
            // Off and on in one buffer is no change.
            commands.set_component_enabled(target, fixture.lampId, false);
            commands.set_component_enabled(target, fixture.lampId, true);
            CONJURE_UNUSED(world.flush(commands));
            CHECK(log.take().empty());
        }
        SUBCASE("by taking the component away or destroying the entity") {
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, false));
            CHECK(log.take() == lines{"-lamp 3"});
            SUBCASE("removed") {
                CONJURE_REQUIRE_OK(world.remove<lamp>(target));
                CHECK_FALSE(world.has<lamp>(target));
            }
            SUBCASE("removed from all") {
                CONJURE_REQUIRE_OK(world.remove_from_all(fixture.lampId));
                CHECK_FALSE(world.has<lamp>(target));
            }
            SUBCASE("destroyed") {
                CONJURE_REQUIRE_OK(world.destroy_entity(target));
            }
            SUBCASE("destroyed by a buffer") {
                command_buffer commands(world);
                commands.destroy_entity(target);
                CONJURE_UNUSED(world.flush(commands));
            }
            CHECK(log.take().empty());
        }
        SUBCASE("only for the component that is switched") {
            CONJURE_REQUIRE_OK(world.add<speaker>(target, speaker{"hum"}));
            CHECK(log.take() == lines{"+speaker hum"});
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.speakerId, false));
            CHECK(log.take() == lines{"-speaker hum"});
            CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, false));
            CHECK(log.take() == lines{"-lamp 3"});
            CONJURE_REQUIRE_OK(world.remove<position>(target));
            CHECK(log.take().empty());
        }
    }

    TEST_CASE("component switch - what is created off is not announced") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        event_log log = {};
        log.watch(fixture);
        component_mask mask = fixture.mask<position, lamp, speaker>();
        mask.set(fixture.off(fixture.lampId));

        SUBCASE("create_entity") {
            const core::result<entity> made = world.create_entity(mask);
            CONJURE_REQUIRE_OK(made);
            CHECK_FALSE(world.is_component_enabled(made.value(), fixture.lampId));
        }
        SUBCASE("create_entities") {
            std::array<entity, 1> made = {};
            CONJURE_REQUIRE_OK(world.create_entities(mask, made));
            CHECK_FALSE(world.is_component_enabled(made[0], fixture.lampId));
        }
        SUBCASE("command buffer") {
            command_buffer commands(world);
            const entity made = commands.create_entity();
            commands.add<lamp>(made);
            commands.add<speaker>(made);
            commands.set_component_enabled(made, fixture.lampId, false);
            CONJURE_UNUSED(world.flush(commands));
            CHECK(world.has<lamp>(made));
            CHECK_FALSE(world.is_component_enabled(made, fixture.lampId));
        }
        SUBCASE("instantiate") {
            const core::result<entity> source = world.create_entity(mask);
            CONJURE_REQUIRE_OK(source);
            const std::array<entity, 1> captured = {source.value()};
            core::result<entity_archive> archive = entity_archive::capture(world, captured);
            CONJURE_REQUIRE_OK(archive);
            CHECK(log.take() == lines{"+speaker default"});
            const core::result<entity> copy =
              world.instantiate(std::make_shared<const entity_archive>(std::move(archive).value()));
            CONJURE_REQUIRE_OK(copy);
            CHECK(world.has<lamp>(copy.value()));
            CHECK_FALSE(world.is_component_enabled(copy.value(), fixture.lampId));
        }
        CHECK(log.take() == lines{"+speaker default"});
    }

    TEST_CASE("component switch - a component that is added is on") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const entity target = fixture.make_lamp(3.0f, false);
        event_log log = {};
        log.watch(fixture);

        SUBCASE("removed and added directly") {
            CONJURE_REQUIRE_OK(world.remove<lamp>(target));
            CHECK_FALSE(world.has_raw(target, fixture.off(fixture.lampId)));
            CONJURE_REQUIRE_OK(world.add<lamp>(target, lamp{8.0f}));
        }
        SUBCASE("removed and added in one buffer") {
            command_buffer commands(world);
            commands.remove<lamp>(target);
            commands.add<lamp>(target, lamp{8.0f});
            CONJURE_UNUSED(world.flush(commands));
        }
        SUBCASE("switched off, removed and added in one buffer") {
            command_buffer commands(world);
            commands.set_component_enabled(target, fixture.lampId, false);
            commands.remove<lamp>(target);
            commands.add<lamp>(target, lamp{8.0f});
            CONJURE_UNUSED(world.flush(commands));
        }
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get_enabled<lamp>(target)).power == 8.0f);
        CHECK(log.take() == lines{"+lamp 8"});

        // Unless the same buffer switches it off afterwards.
        command_buffer commands(world);
        commands.remove<lamp>(target);
        commands.add<lamp>(target, lamp{9.0f});
        commands.set_component_enabled(target, fixture.lampId, false);
        CONJURE_UNUSED(world.flush(commands));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const lamp>(target)).power == 9.0f);
        CHECK_FALSE(world.is_component_enabled(target, fixture.lampId));
    }

    TEST_CASE("component switch - no off tag stays without its component") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const component_id tag = fixture.off(fixture.lampId);

        // Created with the tag alone, by itself and through an archive.
        component_mask stray = fixture.mask<position>();
        stray.set(tag);
        const core::result<entity> made = world.create_entity(stray);
        CONJURE_REQUIRE_OK(made);
        CHECK(world.mask_of(made.value()) == fixture.mask<position>());
        entity_archive archive(fixture.registry);
        archive_entry entry = {};
        entry.mask.set(tag);
        entry.components.push_back(archive_component{tag, {}});
        archive.push_entry(std::move(entry));
        const core::result<entity> copy = world.instantiate(std::make_shared<const entity_archive>(std::move(archive)));
        CONJURE_REQUIRE_OK(copy);
        CHECK(world.mask_of(copy.value()).none());

        // Recorded for a component that the same buffer removes, before and after, or that was never there.
        const entity target = fixture.make_lamp(1.0f, true);
        command_buffer commands(world);
        SUBCASE("switched, then removed") {
            commands.set_component_enabled(target, fixture.lampId, false);
            commands.remove<lamp>(target);
        }
        SUBCASE("removed, then switched") {
            commands.remove<lamp>(target);
            commands.set_component_enabled(target, fixture.lampId, false);
        }
        SUBCASE("never there") {
            CONJURE_REQUIRE_OK(world.remove<lamp>(target));
            commands.set_component_enabled(target, fixture.lampId, false);
        }
        const entity reserved = commands.create_entity();
        commands.set_component_enabled(reserved, fixture.lampId, false);
        CONJURE_UNUSED(world.flush(commands));
        CHECK(world.mask_of(target) == fixture.mask<position>());
        CHECK(world.is_alive(reserved));
        CHECK(world.mask_of(reserved).none());
        CHECK(world.instance_count(tag) == 0);

        // A type without a switch asserts and records nothing.
        testing::expect_assert asserts = {};
        commands.set_component_enabled(target, fixture.id<position>(), false);
        CHECK(asserts.count() == ASSERTS_PER_VIOLATION);
        CHECK(commands.empty());
    }

    TEST_CASE("component switch - random operations agree with a model") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const component_id tag = fixture.off(fixture.lampId);

        // Per entity: no lamp, or its power and whether it is on. The balance of ADDED and REMOVED must match.
        struct model {
            entity id = {};
            std::optional<f32> power = std::nullopt;
            bool enabled = false;
        };
        i32 announced = 0;
        CHECK(world.observe(fixture.lampId, component_event::ADDED,
          [&announced](ecs::world &, entity, component_id, command_buffer &) {
              ++announced;
          }).is_valid());
        CHECK(world.observe(fixture.lampId, component_event::REMOVED,
          [&announced](ecs::world &, entity, component_id, command_buffer &) {
              --announced;
          }).is_valid());

        core::random::engine random(427);
        std::vector<model> models(24);
        for (model &entry : models) {
            const core::result<entity> made = world.create_entity(fixture.mask<position>());
            CONJURE_REQUIRE_OK(made);
            entry.id = made.value();
        }
        for (u32 step = 0; step < 4000; ++step) {
            model &entry = models[random() % models.size()];
            const u32 operation = static_cast<u32>(random() % 5);
            const f32 power = static_cast<f32>(step);
            const bool deferred = random() % 2 == 0;
            command_buffer commands(world);
            if (operation == 0) {
                if (deferred) {
                    commands.add<lamp>(entry.id, lamp{power});
                } else if (entry.power.has_value()) {
                    CONJURE_CHECK_OK(world.set(entry.id, lamp{power}));
                } else {
                    CONJURE_CHECK_OK(world.add<lamp>(entry.id, lamp{power}));
                }
                entry.enabled = entry.power.has_value() ? entry.enabled : true;
                entry.power = power;
            } else if (operation == 1) {
                if (deferred) {
                    commands.remove<lamp>(entry.id);
                } else if (entry.power.has_value()) {
                    CONJURE_CHECK_OK(world.remove<lamp>(entry.id));
                }
                entry.power = std::nullopt;
            } else if (operation == 2 || operation == 3) {
                const bool enabled = operation == 2;
                if (deferred) {
                    commands.set_component_enabled(entry.id, fixture.lampId, enabled);
                } else if (entry.power.has_value()) {
                    CONJURE_CHECK_OK(world.set_component_enabled(entry.id, fixture.lampId, enabled));
                }
                entry.enabled = enabled;
            } else {
                // Unrelated moves carry the switch along.
                if (world.has<player_tag>(entry.id)) {
                    CONJURE_CHECK_OK(world.remove<player_tag>(entry.id));
                } else {
                    CONJURE_CHECK_OK(world.add<player_tag>(entry.id));
                }
            }
            CONJURE_UNUSED(world.flush(commands));
            CAPTURE(step);
            CAPTURE(operation);
            REQUIRE(world.has<lamp>(entry.id) == entry.power.has_value());
            REQUIRE(world.is_component_enabled(entry.id, fixture.lampId) == (entry.power.has_value() && entry.enabled));
            REQUIRE(world.has_raw(entry.id, tag) == (entry.power.has_value() && !entry.enabled));
            if (entry.power.has_value()) {
                REQUIRE(world.get<const lamp>(entry.id)->power == *entry.power);
            }
        }
        i32 on = 0;
        for (const model &entry : models) {
            on += static_cast<i32>(world.is_component_enabled(entry.id, fixture.lampId));
        }
        CHECK(announced == on);
        CHECK(static_cast<i32>(world.view<const lamp>().entity_count()) == on);
    }

    TEST_CASE("component switch - a changed filter sees a switched entity") {
        switch_fixture fixture = {};
        world &world = fixture.world;
        const entity target = fixture.make_lamp(1.0f, false);
        const u64 since = world.version();
        CHECK(world.view<const lamp>().changed<lamp>(since).entity_count() == 0);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, true));
        CHECK(world.view<const lamp>().changed<lamp>(since).entity_count() == 1);
        const u64 later = world.version();
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, fixture.lampId, false));
        CHECK(world.view<const lamp>().changed<lamp>(later).entity_count() == 0);
        CHECK(world.view<const lamp>().including_off().changed<lamp>(later).entity_count() == 1);
    }

    TEST_CASE("component switch - rebind_ops gives a type its switch, and takes it away with everything on") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        component_registry &registry = fixture.registry;
        const core::result<component_id> id = registry.register_described(lamp_desc(false));
        CONJURE_REQUIRE_OK(id);
        const core::result<entity> made = world.create_entity(fixture.mask<position, lamp>());
        CONJURE_REQUIRE_OK(made);
        const entity target = made.value();
        CONJURE_REQUIRE_OK(world.set(target, lamp{4.0f}));

        // Gained while an entity holds the type.
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), lamp_desc(true)));
        const component_id tag = registry.info(id.value()).offTag;
        REQUIRE(tag.is_valid());
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, id.value(), false));
        const std::array<entity, 1> captured = {target};
        core::result<entity_archive> capture = entity_archive::capture(world, captured);
        CONJURE_REQUIRE_OK(capture);
        const auto archive = std::make_shared<const entity_archive>(std::move(capture).value());

        // Kept: the switch and the tag stay.
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), lamp_desc(true)));
        CHECK(registry.info(id.value()).offTag == tag);
        CHECK_FALSE(world.is_component_enabled(target, id.value()));

        // Lost: nothing stays off that nobody can switch on, and a copy made earlier comes in on.
        u32 added = 0;
        CHECK(world.observe(id.value(), component_event::ADDED,
          [&added](ecs::world &, entity, component_id, command_buffer &) {
              ++added;
          }).is_valid());
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), lamp_desc(false)));
        CHECK(world.is_component_enabled(target, id.value()));
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<const lamp>(target)).power == 4.0f);
        CHECK(added == 1);
        const core::result<entity> copy = world.instantiate(archive);
        CONJURE_REQUIRE_OK(copy);
        CHECK(world.is_component_enabled(copy.value(), id.value()));
        CHECK_FALSE(world.has_raw(copy.value(), tag));
        CHECK(added == 2);
        CONJURE_CHECK_ERROR(
          world.set_component_enabled(target, id.value(), false),
          ecs_error::COMPONENT_NOT_SWITCHABLE
        );
        CONJURE_CHECK_ERROR(world.add_raw(target, tag), ecs_error::COMPONENT_NOT_SWITCHABLE);

        // And back again with the same tag.
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), lamp_desc(true)));
        CHECK(registry.info(id.value()).offTag == tag);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, id.value(), false));
        CHECK_FALSE(world.is_component_enabled(target, id.value()));
    }

    TEST_CASE("component switch - descriptions are read while types register [parallel]") {
        // A reader sees a type only together with its tag, whatever thread registers it.
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = dynamic_field();
        std::atomic<bool> started = false;
        std::atomic<bool> done = false;
        std::atomic<u32> torn = 0;
        std::atomic<u32> pairs = 0;
        core::jobs::dedicated_thread reader("description reader", [&](std::stop_token) {
            bool last = false;
            while (!last) {
                last = done.load(std::memory_order_acquire);
                u32 seen = 0;
                const std::span<const component_info> types = registry.types();
                for (const component_info &info : types) {
                    if (!info.is_switchable()) {
                        continue;
                    }
                    ++seen;
                    if (info.offTag.value >= types.size() || types[info.offTag.value].switches != info.id) {
                        torn.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                component_mask mask = {};
                mask.set(component_id{static_cast<u16>(types.size() - 1)});
                if (types.back().switches.is_valid() && !registry.tidied(mask).none()) {
                    torn.fetch_add(1, std::memory_order_relaxed);
                }
                pairs.store(seen, std::memory_order_relaxed);
                started.store(true, std::memory_order_release);
            }
        });
        while (!started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (u32 index = 0; index < 400; ++index) {
            dynamic_component_desc desc = dynamic_lamp(fields, component_flags::SWITCHABLE);
            desc.name = core::string_id("test.switch.thread." + std::to_string(index));
            CONJURE_CHECK_OK(registry.register_dynamic(desc));
        }
        done.store(true, std::memory_order_release);
        reader.join();
        CHECK(torn.load() == 0);
        CHECK(pairs.load() == 400);
    }
}
