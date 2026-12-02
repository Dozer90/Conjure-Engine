#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/random.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/world.h"

#include <algorithm>
#include <span>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace {

    /// <summary>
    /// A component whose default construction is counted through its registered ops.constructDefault.
    /// </summary>
    struct counted_component {
        f32 value = 0.0f;
    };
}

CONJURE_REFLECT_STRUCT(counted_component, "test.counted", CONJURE_FIELD(value));
CONJURE_COMPONENT(counted_component, "test.counted");

namespace {

    constexpr f32 COUNTED_DEFAULT = 7.5f;

    u32 sConstructCalls = 0;
    usize sConstructedRows = 0;

    /// <summary>
    /// ops.constructDefault of counted_component: counts the calls and the rows they cover.
    /// </summary>
    void construct_counted(void *destination, u32 count) {
        ++sConstructCalls;
        sConstructedRows += count;
        counted_component *values = static_cast<counted_component *>(destination);
        for (u32 index = 0; index < count; ++index) {
            values[index].value = COUNTED_DEFAULT;
        }
    }

    /// <summary>
    /// Registers counted_component with the counting constructor and resets the counters.
    /// </summary>
    [[nodiscard]] component_id register_counted(component_registry &registry) {
        component_type_desc desc = describe_component<counted_component>();
        desc.ops.constructDefault = &construct_counted;
        const core::result<component_id> registered = registry.register_described(desc);
        sConstructCalls = 0;
        sConstructedRows = 0;
        return registered.has_value() ? registered.value() : component_id{};
    }

    /// <summary>
    /// Rows per chunk of the archetype that holds only 'id'.
    /// </summary>
    [[nodiscard]] u32 capacity_of(const component_registry &registry, component_id id) {
        component_mask mask = {};
        mask.set(id);
        const core::result<chunk_layout> layout = chunk_layout::compute(mask, registry);
        return layout.has_value() ? layout.value().capacity : 0;
    }

    /// <summary>
    /// Every entity of 'ids' holds the counting constructor's value.
    /// </summary>
    void check_counted_defaults(world &target, std::span<const entity> ids) {
        for (const entity id : ids) {
            const counted_component *value = target.get<counted_component>(id);
            REQUIRE(value != nullptr);
            CHECK(value->value == COUNTED_DEFAULT);
        }
    }
}

TEST_SUITE("ecs/world_entities") {

    TEST_CASE("world - create destroy alive") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CHECK_FALSE(created.value().is_null());
        CHECK(created.value().generation == 1);
        CHECK(world.is_alive(created.value()));
        CHECK(world.entity_count() == 1);
        CHECK(world.mask_of(created.value()).none());

        CONJURE_REQUIRE_OK(world.destroy_entity(created.value()));
        CHECK_FALSE(world.is_alive(created.value()));
        CHECK(world.entity_count() == 0);
        CHECK_FALSE(world.is_alive(NULL_ENTITY));
        CHECK_FALSE(world.is_alive(entity{9999, 1}));
    }

    TEST_CASE("world - destroy twice is ENTITY_NOT_ALIVE") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.destroy_entity(created.value()));
        CONJURE_CHECK_ERROR(world.destroy_entity(created.value()), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.destroy_entity(NULL_ENTITY), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.destroy_entity(entity{12345, 3}), ecs_error::ENTITY_NOT_ALIVE);
    }

    TEST_CASE("world - stale id operations fail") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> first = world.create_entity();
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(world.destroy_entity(first.value()));
        const core::result<entity> second = world.create_entity();
        CONJURE_REQUIRE_OK(second);
        REQUIRE(second.value().index == first.value().index);
        CHECK(second.value().generation == 2);

        const entity stale = first.value();
        CHECK_FALSE(world.is_alive(stale));
        CHECK(world.is_alive(second.value()));
        CONJURE_CHECK_ERROR(world.add<position>(stale), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.remove<position>(stale), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.set(stale, position{}), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.destroy_entity(stale), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.add_raw(stale, fixture.id<position>()), ecs_error::ENTITY_NOT_ALIVE);
        CONJURE_CHECK_ERROR(world.remove_raw(stale, fixture.id<position>()), ecs_error::ENTITY_NOT_ALIVE);
        CHECK(world.get<position>(stale) == nullptr);
        CHECK(world.get_raw(stale, fixture.id<position>(), true) == nullptr);
        CHECK_FALSE(world.has<position>(stale));
        CHECK(world.mask_of(stale).none());
        CHECK(world.is_alive(second.value()));
    }

    TEST_CASE("world - index reuse after destroy") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> ids(10);
        CONJURE_REQUIRE_OK(world.create_entities(component_mask{}, ids));
        CONJURE_REQUIRE_OK(world.destroy_entity(ids[3]));
        CONJURE_REQUIRE_OK(world.destroy_entity(ids[7]));

        const core::result<entity> a = world.create_entity();
        const core::result<entity> b = world.create_entity();
        const core::result<entity> c = world.create_entity();
        CONJURE_REQUIRE_OK(a);
        CONJURE_REQUIRE_OK(b);
        CONJURE_REQUIRE_OK(c);
        CHECK(a.value().index == 7);
        CHECK(a.value().generation == 2);
        CHECK(b.value().index == 3);
        CHECK(b.value().generation == 2);
        CHECK(c.value().index == 10);
        CHECK(c.value().generation == 1);
        CHECK(world.entity_count() == 11);
    }

    TEST_CASE("world - 100k churn keeps record vector at peak") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> ids(1000);
        u32 highestIndex = 0;
        for (u32 round = 0; round < 100; ++round) {
            CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), ids));
            for (const entity id : ids) {
                highestIndex = std::max(highestIndex, id.index);
            }
            for (const entity id : ids) {
                CONJURE_REQUIRE_OK(world.destroy_entity(id));
            }
        }
        CHECK(highestIndex == 999);
        CHECK(world.entity_count() == 0);
        CHECK(ids[0].generation == 100);
        CHECK(world.stats().chunks <= 2);
    }

    TEST_CASE("world - entity_count and stats") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> ids(300);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position, velocity>(), ids));
        CHECK(world.entity_count() == 300);
        CHECK(world.stats().aliveEntities == 300);
        CHECK(world.stats().archetypes == 2);
        for (u32 index = 0; index < 100; ++index) {
            CONJURE_REQUIRE_OK(world.destroy_entity(ids[index]));
        }
        CHECK(world.entity_count() == 200);
        CHECK(world.instance_count(fixture.id<position>()) == 200);
        CHECK(world.instance_count(fixture.id<health>()) == 0);
    }

    TEST_CASE("world - clear fires observers and keeps the id space") {
        tracked::reset_counters();
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> ids(50);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<tracked, position>(), ids));
        CONJURE_REQUIRE_OK(world.create_entity(fixture.mask<velocity>()));

        u32 removedPositions = 0;
        u32 destroyed = 0;
        const observer_id removed = world.observe(
          fixture.id<position>(),
          component_event::REMOVED,
          [&](ecs::world &, entity, component_id, command_buffer &) {
              ++removedPositions;
          }
        );
        const observer_id onDestroyed = world.observe_destroyed([&](ecs::world &, entity, command_buffer &) {
            ++destroyed;
        });
        CHECK(removed.is_valid());
        CHECK(onDestroyed.is_valid());

        world.clear();
        CHECK(removedPositions == 50);
        CHECK(destroyed == 51);
        CHECK(world.entity_count() == 0);
        CHECK(tracked::live() == 0);
        CHECK(world.stats().chunks == 0);
        CHECK(world.archetypes().size() == 3);
        for (const entity id : ids) {
            CHECK_FALSE(world.is_alive(id));
        }

        // Destroyed indices come back with a bumped generation (the old handles stay stale) and the
        // observers survive.
        const core::result<entity> fresh = world.create_entity(fixture.mask<position>());
        CONJURE_REQUIRE_OK(fresh);
        CHECK(fresh.value().generation == 2);
        for (const entity id : ids) {
            CHECK_FALSE(world.is_alive(id));
        }
        CONJURE_REQUIRE_OK(world.destroy_entity(fresh.value()));
        CHECK(removedPositions == 51);
        CHECK(destroyed == 52);
    }

    TEST_CASE("regression - review 12 clear keeps ids reserved by command buffers valid") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> ids(10);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), ids));

        // A buffer that outlives clear() (a scheduler system's, a script runtime's) holds reserved ids
        // and commands against them.
        command_buffer commands(world);
        const entity reserved = commands.create_entity();
        commands.add<health>(reserved, health{3, 3});
        world.clear();
        CHECK(world.entity_count() == 0);

        // Entities created after the clear never alias the reservation, and the flush still lands.
        std::vector<entity> fresh(70);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<velocity>(), fresh));
        for (const entity id : fresh) {
            CHECK_FALSE(id == reserved);
            CHECK_FALSE(world.has<health>(id));
        }
        CHECK(world.flush(commands).applied == 2);
        REQUIRE(world.is_alive(reserved));
        CHECK(world.get<health>(reserved)->value == 3);
        CHECK(world.entity_count() == 71);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("world - wrong thread is refused") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.set_owner_thread(std::thread::id()));

        testing::expect_assert guard = {};
        CONJURE_CHECK_ERROR(world.create_entity(), ecs_error::WRONG_THREAD);
        CONJURE_CHECK_ERROR(world.destroy_entity(created.value()), ecs_error::WRONG_THREAD);
        CONJURE_CHECK_ERROR(world.add<position>(created.value()), ecs_error::WRONG_THREAD);
        CONJURE_CHECK_ERROR(world.remove_raw(created.value(), fixture.id<position>()), ecs_error::WRONG_THREAD);
        command_buffer commands(world);
        commands.destroy_entity(created.value());
        CHECK(world.flush(commands).applied == 0);
        CHECK(world.observe_destroyed([](ecs::world &, entity, command_buffer &) {}).is_valid() == false);
        CHECK(guard.count() == 6 * ASSERTS_PER_VIOLATION);
        CHECK(world.is_alive(created.value()));

        CONJURE_REQUIRE_OK(world.set_owner_thread(std::this_thread::get_id()));
        commands.clear();
    }

    TEST_CASE("world - validate after seeded random churn") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        core::random::engine engine(testing::environment().seed);
        std::vector<entity> alive = {};
        const component_mask masks[] = {
            component_mask{},
            fixture.mask<position>(),
            fixture.mask<position, velocity>(),
            fixture.mask<name_component, player_tag>(),
            fixture.mask<tracked, health, odd_component>(),
        };

        for (u32 step = 0; step < 20000; ++step) {
            const u32 action = core::random::uniform(engine, 0u, 9u);
            if (action < 4 || alive.empty()) {
                const u32 which = core::random::uniform(engine, 0u, 4u);
                const core::result<entity> created = world.create_entity(masks[which]);
                CONJURE_REQUIRE_OK(created);
                alive.push_back(created.value());
            } else if (action < 7) {
                const usize victim = core::random::uniform(engine, usize{0}, alive.size() - 1);
                CONJURE_REQUIRE_OK(world.destroy_entity(alive[victim]));
                alive[victim] = alive.back();
                alive.pop_back();
            } else if (action < 9) {
                const usize target = core::random::uniform(engine, usize{0}, alive.size() - 1);
                if (world.has<velocity>(alive[target])) {
                    CONJURE_REQUIRE_OK(world.remove<velocity>(alive[target]));
                } else {
                    CONJURE_REQUIRE_OK(world.add<velocity>(alive[target], velocity{1.0f, 2.0f, 3.0f}));
                }
            } else {
                const usize target = core::random::uniform(engine, usize{0}, alive.size() - 1);
                if (world.has<tracked>(alive[target])) {
                    CONJURE_REQUIRE_OK(world.remove<tracked>(alive[target]));
                } else {
                    CONJURE_REQUIRE_OK(world.add<tracked>(alive[target], tracked(7)));
                }
            }
            if (step % 2500 == 0) {
                CONJURE_CHECK_OK(world.validate());
            }
        }
        CHECK(world.entity_count() == alive.size());
        std::unordered_set<u64> unique = {};
        for (const entity id : alive) {
            CHECK(world.is_alive(id));
            CHECK(unique.insert(id.to_u64()).second);
        }
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("world - create_entities fills a span and tolerates empty") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), std::span<entity>()));
        CHECK(world.entity_count() == 0);
        std::vector<entity> ids(700);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), ids));
        std::unordered_set<u64> unique = {};
        for (const entity id : ids) {
            CHECK(world.is_alive(id));
            CHECK(world.has<position>(id));
            CHECK(unique.insert(id.to_u64()).second);
        }
        CHECK(world.entity_count() == 700);
    }

    TEST_CASE("world - create_entities constructs defaults once per chunk") {
        component_registry registry = {};
        const component_id countedId = register_counted(registry);
        REQUIRE(countedId.is_valid());
        const u32 capacity = capacity_of(registry, countedId);
        REQUIRE(capacity > 1);
        world world(registry);
        component_mask mask = {};
        mask.set(countedId);

        // Two full chunks and one row of a third: one construction per chunk, every row covered once.
        std::vector<entity> ids(static_cast<usize>(capacity) * 2 + 1);
        CONJURE_REQUIRE_OK(world.create_entities(mask, ids));
        CHECK(sConstructCalls == 3);
        CHECK(sConstructedRows == ids.size());
        CHECK(world.stats().chunks == 3);

        // The next batch fills the partial chunk's free rows first, then starts a fourth chunk.
        std::vector<entity> more(capacity);
        CONJURE_REQUIRE_OK(world.create_entities(mask, more));
        CHECK(sConstructCalls == 5);
        CHECK(sConstructedRows == ids.size() + more.size());
        CHECK(world.stats().chunks == 4);

        check_counted_defaults(world, ids);
        check_counted_defaults(world, more);
        CHECK(world.entity_count() == ids.size() + more.size());
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("world - create_entities constructs the defaults of every column") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const component_mask mask = fixture.mask<position, velocity, health>();
        const core::result<chunk_layout> layout = chunk_layout::compute(mask, fixture.registry);
        REQUIRE(layout.has_value());
        REQUIRE(layout.value().column_count() == 3);
        const u32 capacity = layout.value().capacity;
        REQUIRE(capacity > 1);

        // The second batch starts in the first batch's partial chunk, so its first span begins past row 0.
        std::vector<entity> ids(static_cast<usize>(capacity) + 1);
        CONJURE_REQUIRE_OK(world.create_entities(mask, ids));
        std::vector<entity> more(capacity);
        CONJURE_REQUIRE_OK(world.create_entities(mask, more));

        // health defaults to 100, unlike zeroed memory, so a column left unconstructed shows here.
        ids.insert(ids.end(), more.begin(), more.end());
        for (const entity id : ids) {
            const health *life = world.get<health>(id);
            const position *place = world.get<position>(id);
            const velocity *speed = world.get<velocity>(id);
            REQUIRE(life != nullptr);
            REQUIRE(place != nullptr);
            REQUIRE(speed != nullptr);
            CHECK(*life == health{});
            CHECK(*place == position{});
            CHECK(*speed == velocity{});
        }
        CHECK(world.entity_count() == ids.size());
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("world - create_entities undoes every filled chunk when the pool runs out") {
        component_registry registry = {};
        const component_id countedId = register_counted(registry);
        REQUIRE(countedId.is_valid());
        const u32 capacity = capacity_of(registry, countedId);
        REQUIRE(capacity > 1);
        world_desc desc = {};
        desc.chunksPerSlab = 2;
        desc.maxChunkSlabs = 1;
        world world(registry, desc);
        component_mask mask = {};
        mask.set(countedId);

        // Two blocks in total: both chunks are filled, the third is refused and both are undone.
        std::vector<entity> ids(static_cast<usize>(capacity) * 2 + 1);
        CONJURE_CHECK_ERROR(world.create_entities(mask, ids), ecs_error::OUT_OF_MEMORY);
        CHECK(sConstructCalls == 2);
        CHECK(world.entity_count() == 0);
        CONJURE_CHECK_OK(world.validate());

        // The undo gave the rows back: the same two blocks hold a batch that fits.
        std::vector<entity> fits(static_cast<usize>(capacity) * 2);
        CONJURE_REQUIRE_OK(world.create_entities(mask, fits));
        CHECK(world.entity_count() == fits.size());
        check_counted_defaults(world, fits);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("world - unknown component in a mask is UNKNOWN_COMPONENT") {
        ecs_fixture fixture = {};
        component_mask mask = {};
        mask.set(component_id{500});
        CONJURE_CHECK_ERROR(fixture.world.create_entity(mask), ecs_error::UNKNOWN_COMPONENT);
        CHECK(fixture.world.entity_count() == 0);
    }
}
