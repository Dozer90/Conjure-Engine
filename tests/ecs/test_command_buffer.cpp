#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/memory_guard.h"

#include "conjure/core/log.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/world.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

TEST_SUITE("ecs/command_buffer") {

    TEST_CASE("command_buffer - deferred create alive after flush not before") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        command_buffer commands(world);
        CHECK(commands.empty());
        CHECK(&commands.target() == &world);

        const entity created = commands.create_entity();
        CHECK_FALSE(created.is_null());
        CHECK_FALSE(world.is_alive(created));
        CHECK(world.entity_count() == 0);
        CHECK(commands.command_count() == 1);
        CHECK_FALSE(commands.empty());

        const flush_report report = world.flush(commands);
        CHECK(report.applied == 1);
        CHECK(report.skipped == 0);
        CHECK(world.is_alive(created));
        CHECK(world.entity_count() == 1);
        CHECK(world.mask_of(created).none());
        CHECK(commands.empty());
    }

    TEST_CASE("command_buffer - create add set on same id") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        command_buffer commands(world);
        const entity created = commands.create_entity();
        commands.add<position>(created, position{1.0f, 2.0f, 3.0f});
        commands.add<name_component>(created, name_component{"spawned"});
        commands.set<position>(created, position{4.0f, 5.0f, 6.0f});
        commands.add<player_tag>(created);
        CHECK(commands.command_count() == 5);

        const flush_report report = world.flush(commands);
        CHECK(report.applied == 5);
        CHECK(report.skipped == 0);
        REQUIRE(world.is_alive(created));
        CHECK(world.mask_of(created) == fixture.mask<position, name_component, player_tag>());
        CHECK(*world.get<position>(created) == position{4.0f, 5.0f, 6.0f});
        CHECK(world.get<name_component>(created)->value == "spawned");
        // One archetype for the final mask, none for the intermediate steps.
        CHECK(world.archetypes().size() == 2);
    }

    TEST_CASE("command_buffer - multiple add remove cause one move") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity(fixture.mask<position, health>());
        CONJURE_REQUIRE_OK(created);
        const entity id = created.value();
        CONJURE_REQUIRE_OK(world.set(id, position{9.0f, 9.0f, 9.0f}));
        const usize archetypesBefore = world.archetypes().size();

        u32 moves = 0;
        CHECK(world.observe(fixture.id<velocity>(), component_event::ADDED,
          [&](ecs::world &, entity, component_id, command_buffer &) {
              ++moves;
          }).is_valid());

        command_buffer commands(world);
        commands.add<velocity>(id, velocity{1.0f, 0.0f, 0.0f});
        commands.add<name_component>(id, name_component{"x"});
        commands.remove<health>(id);
        commands.add<player_tag>(id);
        CHECK(world.flush(commands).applied == 4);

        CHECK(world.mask_of(id) == fixture.mask<position, velocity, name_component, player_tag>());
        CHECK(*world.get<position>(id) == position{9.0f, 9.0f, 9.0f});
        CHECK(world.get<velocity>(id)->x == 1.0f);
        CHECK(world.get<name_component>(id)->value == "x");
        CHECK(world.archetypes().size() == archetypesBefore + 1);
        CHECK(moves == 1);
    }

    TEST_CASE("command_buffer - add then remove cancels") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        tracked::reset_counters();
        command_buffer commands(world);
        commands.add<tracked>(created.value(), tracked(5));
        commands.remove<tracked>(created.value());
        CHECK(world.flush(commands).applied == 2);
        CHECK(world.mask_of(created.value()).none());
        CHECK_FALSE(world.has<tracked>(created.value()));
        CHECK(tracked::live() == 0);
        CHECK(world.archetypes().size() == 1);
    }

    TEST_CASE("command_buffer - remove then add keeps new payload") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity(fixture.mask<position>());
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.set(created.value(), position{1.0f, 1.0f, 1.0f}));
        command_buffer commands(world);
        commands.remove<position>(created.value());
        commands.add<position>(created.value(), position{2.0f, 2.0f, 2.0f});
        CHECK(world.flush(commands).applied == 2);
        CHECK(world.has<position>(created.value()));
        CHECK(*world.get<position>(created.value()) == position{2.0f, 2.0f, 2.0f});
    }

    TEST_CASE("command_buffer - remove_raw then add_raw without payload keeps the held value") {
        // An untyped add without bytes records no value: an entity that holds the component at flush
        // keeps its value, and since its mask does not change no observer fires. The typed pair carries a
        // default-constructed payload and resets the value, still without observers.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity(fixture.mask<health>());
        CONJURE_REQUIRE_OK(created);
        const entity id = created.value();
        CONJURE_REQUIRE_OK(world.set(id, health{7, 50}));
        u32 removed = 0;
        u32 added = 0;
        CHECK(world.observe(fixture.id<health>(), component_event::REMOVED,
          [&](ecs::world &, entity, component_id, command_buffer &) {
              ++removed;
          }).is_valid());
        CHECK(world.observe(fixture.id<health>(), component_event::ADDED,
          [&](ecs::world &, entity, component_id, command_buffer &) {
              ++added;
          }).is_valid());

        command_buffer commands(world);
        commands.remove_raw(id, fixture.id<health>());
        commands.add_raw(id, fixture.id<health>());
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 2);
        CHECK(report.skipped == 0);
        CHECK(*world.get<const health>(id) == health{7, 50});
        CHECK(removed == 0);
        CHECK(added == 0);

        commands.remove<health>(id);
        commands.add<health>(id);
        CHECK(world.flush(commands).applied == 2);
        CHECK(*world.get<const health>(id) == health{});
        CHECK(removed == 0);
        CHECK(added == 0);
    }

    TEST_CASE("command_buffer - a discarded instantiate never lets its root alias a new entity") {
        // instantiate() hands out the root at once. When the instantiation never applies (the buffer is
        // cleared, or destroyed unflushed) its ids come back with a bumped generation; returned unused,
        // the next reservations would reissue exactly the handle the caller still holds.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::array<entity, 3> sources = {};
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), sources));
        core::result<entity_archive> captured = entity_archive::capture(world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const entity_archive> archive =
          std::make_shared<const entity_archive>(std::move(captured).value());

        // Fresh indices past the record table: the release must grow the table to record the generation.
        command_buffer commands(world);
        const core::result<entity> cleared = commands.instantiate(archive);
        CONJURE_REQUIRE_OK(cleared);
        commands.clear();
        CHECK(commands.empty());
        CHECK_FALSE(world.is_alive(cleared.value()));
        CONJURE_CHECK_OK(world.validate());

        entity destroyed = {};
        {
            testing::log_capture logs = {};
            command_buffer unflushed(world);
            const core::result<entity> root = unflushed.instantiate(archive);
            CONJURE_REQUIRE_OK(root);
            destroyed = root.value();
        }
        // Reusing part of the released indices keeps the record table and the free list in step.
        CONJURE_REQUIRE_OK(world.create_entity(fixture.mask<position>()));
        CONJURE_CHECK_OK(world.validate());

        std::vector<entity> fresh(64);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), fresh));
        CHECK_FALSE(world.is_alive(cleared.value()));
        CHECK_FALSE(world.is_alive(destroyed));
        for (const entity id : fresh) {
            CHECK(id != cleared.value());
            CHECK(id != destroyed);
        }
        CHECK(world.entity_count() == 3 + 1 + 64);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("command_buffer - discarding an instantiate off the owner thread asserts and keeps its ids") {
        // Releasing the ids writes the world's record table, which belongs to the owner thread: off it,
        // clear() asserts and leaves them reserved, so nothing races and the root still never aliases.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::array<entity, 2> sources = {};
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), sources));
        core::result<entity_archive> captured = entity_archive::capture(world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const entity_archive> archive =
          std::make_shared<const entity_archive>(std::move(captured).value());

        command_buffer commands(world);
        const core::result<entity> root = commands.instantiate(archive);
        CONJURE_REQUIRE_OK(root);
        const std::thread::id owner = world.owner_thread();
        CONJURE_REQUIRE_OK(world.set_owner_thread(std::thread::id()));
        {
            testing::expect_assert guard = {};
            commands.clear();
            CHECK(guard.count() == ASSERTS_PER_VIOLATION);
        }
        CHECK(commands.empty());
        CONJURE_REQUIRE_OK(world.set_owner_thread(owner));

        // The ids stayed reserved: no fresh entity reuses the root's index.
        std::vector<entity> fresh(64);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), fresh));
        CHECK_FALSE(world.is_alive(root.value()));
        for (const entity id : fresh) {
            CHECK(id.index != root.value().index);
        }
        CHECK(world.entity_count() == 2 + 64);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("regression - code sweep OWN-P2 a destroy of an instantiation root in the same buffer cancels the copy") {
        // A scene links the archive's inner entities to the root only after the flush, so the root's destroy cascade
        // could not reach them in it: the copy is never placed, its ids come back and the root never becomes alive,
        // as for a create the same buffer destroys. The other copies, of this record or another, are placed.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::array<entity, 3> sources = {};
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), sources));
        core::result<entity_archive> captured = entity_archive::capture(world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const entity_archive> archive =
          std::make_shared<const entity_archive>(std::move(captured).value());
        u32 destroyedEvents = 0;
        const observer_id watcher = world.observe_destroyed([&destroyedEvents](ecs::world &, entity, command_buffer &) {
            ++destroyedEvents;
        });
        tracked::reset_counters();

        command_buffer commands(world);
        const core::result<entity> doomed = commands.instantiate(archive);
        CONJURE_REQUIRE_OK(doomed);
        commands.add<tracked>(doomed.value(), tracked(1));
        commands.destroy_entity(doomed.value());
        const core::result<entity> kept = commands.instantiate(archive);
        CONJURE_REQUIRE_OK(kept);
        std::array<entity, 3> batchRoots = {};
        std::vector<entity> batchIds = {};
        CONJURE_REQUIRE_OK(world.instantiate_batch(archive, batchRoots, &commands, &batchIds));
        REQUIRE(batchIds.size() == 9);
        commands.destroy_entity(batchRoots[1]);

        const flush_report report = world.flush(commands);
        CHECK(report.skipped == 0);
        CHECK(destroyedEvents == 0);                 // nothing was placed for the cancelled copies
        CHECK(tracked::live() == 0);                 // the add's payload went with the root
        CHECK_FALSE(world.is_alive(doomed.value()));
        CHECK_FALSE(world.is_alive(batchRoots[1]));
        for (usize index = 3; index < 6; ++index) {
            CAPTURE(index);
            CHECK_FALSE(world.is_alive(batchIds[index]));
        }
        CHECK(world.is_alive(kept.value()));
        CHECK(world.is_alive(batchRoots[0]));
        CHECK(world.is_alive(batchRoots[2]));
        CHECK(world.is_alive(batchIds[8]));
        CHECK(world.entity_count() == 3 + 3 + 2 * 3);
        CHECK(commands.empty());
        CONJURE_CHECK_OK(world.validate());

        // The cancelled ids were handed back with a bumped generation: no new entity aliases them.
        std::vector<entity> fresh(64);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), fresh));
        for (const entity id : fresh) {
            CHECK(id != doomed.value());
            CHECK(id != batchRoots[1]);
        }
        CHECK_FALSE(world.is_alive(doomed.value()));
        CONJURE_CHECK_OK(world.validate());
        world.unobserve(watcher);
    }

    TEST_CASE("command_buffer - instantiate entry points still refuse a corrupt archive") {
        // push_instantiate trusts its callers to validate; both entry points still do, before any id is
        // reserved or any command recorded.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        entity_archive corrupt(fixture.registry);
        archive_entry entry = {};
        entry.mask = fixture.mask<entity_link>();
        archive_component linkBytes = {};
        linkBytes.id = fixture.id<entity_link>();
        const entity_link outOfRange{entity::archive_local(5), NULL_ENTITY};
        linkBytes.bytes.resize(sizeof(entity_link));
        std::memcpy(linkBytes.bytes.data(), &outOfRange, sizeof(entity_link));
        entry.components.push_back(std::move(linkBytes));
        corrupt.push_entry(std::move(entry));
        const std::shared_ptr<const entity_archive> shared = std::make_shared<const entity_archive>(std::move(corrupt));

        command_buffer commands(world);
        const u32 reservedBefore = commands.reserved_count();
        CONJURE_CHECK_ERROR(commands.instantiate(shared), ecs_error::ARCHIVE_CORRUPT);
        CONJURE_CHECK_ERROR(world.instantiate(shared, &commands), ecs_error::ARCHIVE_CORRUPT);
        CHECK(commands.empty());
        CHECK(commands.reserved_count() == reservedBefore);
        CHECK(world.flush(commands).applied == 0);

        // No id was reserved: the first entity still gets index 0.
        const core::result<entity> next = world.create_entity();
        CONJURE_REQUIRE_OK(next);
        CHECK(next.value() == entity{0, 1});
        CHECK(world.entity_count() == 1);
    }

    TEST_CASE("command_buffer - destroy wins over later add") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        tracked::reset_counters();
        command_buffer commands(world);
        commands.destroy_entity(created.value());
        commands.add<tracked>(created.value(), tracked(1));
        commands.add<position>(created.value());
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 3);
        CHECK_FALSE(world.is_alive(created.value()));
        CHECK(world.entity_count() == 0);
        CHECK(tracked::live() == 0);

        // A deferred create followed by a destroy never becomes alive but frees its id.
        const entity ghost = commands.create_entity();
        commands.add<position>(ghost);
        commands.destroy_entity(ghost);
        CHECK(world.flush(commands).applied == 3);
        CHECK_FALSE(world.is_alive(ghost));
        CHECK(world.entity_count() == 0);
        const core::result<entity> next = world.create_entity();
        CONJURE_REQUIRE_OK(next);
        CHECK(next.value().index == ghost.index);
        CHECK(next.value().generation == ghost.generation + 1);
    }

    TEST_CASE("command_buffer - stale generation skipped and counted") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> first = world.create_entity();
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(world.destroy_entity(first.value()));
        const core::result<entity> second = world.create_entity();
        CONJURE_REQUIRE_OK(second);
        REQUIRE(second.value().index == first.value().index);

        tracked::reset_counters();
        testing::log_capture logs = {};
        command_buffer commands(world);
        commands.add<tracked>(first.value(), tracked(3));
        commands.destroy_entity(first.value());
        commands.set<position>(second.value(), position{});
        commands.add<velocity>(second.value());
        commands.destroy_entity(entity{5000, 9});
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 1);
        CHECK(report.skipped == 4);
        CHECK(world.is_alive(second.value()));
        CHECK(world.has<velocity>(second.value()));
        CHECK_FALSE(world.has<position>(second.value()));
        CHECK(tracked::live() == 0);
#if !CONJURE_DISTRIBUTION
        CHECK(logs.count(core::log_level::DEBUG) >= 2);
#endif
    }

    TEST_CASE("command_buffer - payload destructors run on clear") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        tracked::reset_counters();
        {
            command_buffer commands(world);
            commands.add<tracked>(created.value(), tracked(1));
            commands.set<tracked>(created.value(), tracked(2));
            commands.add<name_component>(created.value(), name_component{"text"});
            CHECK(tracked::live() == 2);
            commands.clear();
            CHECK(tracked::live() == 0);
            CHECK(commands.empty());
            CHECK(commands.command_count() == 0);

            // The destructor discards and destroys as well, with a warning.
            commands.add<tracked>(created.value(), tracked(3));
            CHECK(tracked::live() == 1);
            testing::log_capture logs = {};
            {
                command_buffer moved = std::move(commands);
                CHECK(moved.command_count() == 1);
                CHECK(commands.empty());
            }
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        CHECK(tracked::live() == 0);
        CHECK_FALSE(world.has<tracked>(created.value()));
    }

    TEST_CASE("command_buffer - append preserves order") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> target = world.create_entity();
        CONJURE_REQUIRE_OK(target);
        tracked::reset_counters();

        command_buffer first(world);
        command_buffer second(world);
        first.add<tracked>(target.value(), tracked(1));
        second.set<tracked>(target.value(), tracked(2));
        const entity spawned = second.create_entity();
        second.add<name_component>(spawned, name_component{"second"});

        first.append(std::move(second));
        CHECK(first.command_count() == 4);
        CHECK(second.empty());
        CHECK(tracked::live() == 2);

        const flush_report report = world.flush(first);
        CHECK(report.applied == 4);
        CHECK(report.skipped == 0);
        REQUIRE(world.has<tracked>(target.value()));
        CHECK(world.get<tracked>(target.value())->value == 2);
        CHECK(world.is_alive(spawned));
        CHECK(world.get<name_component>(spawned)->value == "second");
        CHECK(tracked::live() == 1);

        // Appending an empty buffer or itself changes nothing.
        first.append(std::move(second));
        CHECK(first.empty());
    }

    TEST_CASE("command_buffer - reservation across 200 creates") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        command_buffer commands(world);
        std::unordered_set<u64> unique = {};
        std::vector<entity> created = {};
        for (u32 index = 0; index < 200; ++index) {
            const entity id = commands.create_entity();
            CHECK(unique.insert(id.to_u64()).second);
            created.push_back(id);
        }
        CHECK(commands.reserved_count() == 4 * command_buffer::RESERVE_BLOCK - 200);
        CHECK(world.flush(commands).applied == 200);
        CHECK(world.entity_count() == 200);
        for (const entity id : created) {
            CHECK(world.is_alive(id));
        }

        // Ids a direct create hands out never collide with ones still reserved by the buffer.
        const core::result<entity> direct = world.create_entity();
        CONJURE_REQUIRE_OK(direct);
        CHECK(unique.insert(direct.value().to_u64()).second);
        const entity late = commands.create_entity();
        CHECK(unique.insert(late.to_u64()).second);
        CHECK(world.flush(commands).applied == 1);
        CHECK(world.entity_count() == 202);
    }

    TEST_CASE("command_buffer - unused reserved ids returned on destruction") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        entity reservedButUnused = {};
        {
            command_buffer commands(world);
            const entity used = commands.create_entity();
            CHECK(world.flush(commands).applied == 1);
            CHECK(commands.reserved_count() == command_buffer::RESERVE_BLOCK - 1);
            // Peek at the next id the buffer would hand out and give it back unused.
            reservedButUnused = commands.create_entity();
            commands.clear();
            CHECK(commands.reserved_count() == command_buffer::RESERVE_BLOCK - 2);
            CHECK(world.is_alive(used));
        }
        // The 62 ids still reserved come back: 70 creations reuse them and take 8 fresh indices
        // (64..71). Without the return they would start at index 64 and reach 133.
        std::vector<entity> fresh(70);
        CONJURE_REQUIRE_OK(world.create_entities(component_mask{}, fresh));
        u32 highest = 0;
        for (const entity id : fresh) {
            highest = std::max(highest, id.index);
        }
        CHECK(highest == 71);
        CHECK(world.entity_count() == 71);
        CHECK_FALSE(world.is_alive(reservedButUnused));
    }

    TEST_CASE("command_buffer - raw commands and tag payloads") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        const entity id = created.value();
        command_buffer commands(world);

        const position value{3.0f, 2.0f, 1.0f};
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(&value), sizeof(value));
        commands.add_raw(id, fixture.id<position>(), bytes);
        commands.add_raw(id, fixture.id<player_tag>());
        commands.add_raw(id, fixture.id<health>());
        const name_component named{"raw"};
        commands.add_raw(id, fixture.id<name_component>(),
          std::span<const std::byte>(reinterpret_cast<const std::byte *>(&named), sizeof(named)));
        CHECK(world.flush(commands).applied == 4);
        CHECK(*world.get<position>(id) == value);
        CHECK(world.has<player_tag>(id));
        CHECK(world.get<health>(id)->value == 100);
        CHECK(world.get<name_component>(id)->value == "raw");

        const position replaced{7.0f, 7.0f, 7.0f};
        commands.set_raw(id, fixture.id<position>(),
          std::span<const std::byte>(reinterpret_cast<const std::byte *>(&replaced), sizeof(replaced)));
        commands.remove_raw(id, fixture.id<health>());
        commands.set_raw(id, fixture.id<player_tag>(), std::span<const std::byte>());
        CHECK(world.flush(commands).applied == 2);
        CHECK(*world.get<position>(id) == replaced);
        CHECK_FALSE(world.has<health>(id));

        testing::expect_assert guard = {};
        commands.add_raw(id, component_id{900});
        commands.set_raw(id, component_id{900}, bytes);
        commands.remove_raw(id, component_id{900});
        commands.add_raw(id, fixture.id<velocity>(), std::span<const std::byte>(bytes.data(), 3));
        commands.set_raw(id, fixture.id<velocity>(), std::span<const std::byte>(bytes.data(), 3));
        CHECK(guard.count() == 5 * ASSERTS_PER_VIOLATION);
        CHECK(commands.empty());
    }

    TEST_CASE("regression - review 5 unregistered typed add asserts and records nothing") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        REQUIRE_FALSE(fixture.registry.id_of<unreflected_component>().is_valid());

        command_buffer commands(world);
        testing::expect_assert guard = {};
        commands.add<unreflected_component>(created.value());
        commands.set<unreflected_component>(created.value(), unreflected_component{7});
        commands.remove<unreflected_component>(created.value());
        CHECK(guard.count() == 3 * ASSERTS_PER_VIOLATION);
        CHECK(commands.empty());

        // Nothing to apply and nothing to destroy: the flush and the destructor see an empty buffer.
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 0);
        CHECK(report.skipped == 0);
        CHECK(world.mask_of(created.value()).none());
    }

    TEST_CASE("regression - review 14 flush releases a reserved id it could not place") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const zero_capacity_archetype zero = make_zero_capacity_archetype(fixture);

        command_buffer commands(world);
        const entity reserved = commands.create_entity();
        for (const component_id id : zero.ids) {
            commands.add_raw(reserved, id);
        }
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 0);
        CHECK(report.skipped == 5);
        CHECK_FALSE(world.is_alive(reserved));
        CHECK(world.entity_count() == 0);
        CONJURE_CHECK_OK(world.validate());

        // The index is free again with a bumped generation: the stale handle can never alias it.
        const core::result<entity> next = world.create_entity();
        CONJURE_REQUIRE_OK(next);
        CHECK(next.value().index == reserved.index);
        CHECK(next.value().generation == reserved.generation + 1);
        CHECK_FALSE(world.is_alive(reserved));
        commands.destroy_entity(reserved);
        CHECK(world.flush(commands).skipped == 1);
        CHECK(world.is_alive(next.value()));
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("command_buffer - recording within capacity allocates nothing") {
        ecs_fixture fixture = {};
        world &world = fixture.world;
        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        command_buffer commands(world);
        // Warm the arena, the reserved block and the per-type id caches.
        commands.add<position>(created.value());
        commands.set<velocity>(created.value(), velocity{});
        static_cast<void>(commands.create_entity());
        commands.clear();

        testing::allocation_scope allocations = {};
        for (u32 index = 0; index < 20; ++index) {
            commands.add<position>(created.value(), position{1.0f, 0.0f, 0.0f});
            commands.set<velocity>(created.value(), velocity{});
            static_cast<void>(commands.create_entity());
        }
        const u64 allocated = allocations.allocation_count();
        CHECK(allocated == 0);
        commands.clear();
    }

    TEST_CASE("command_buffer - a recording that outgrew the arena keeps its room across clear") {
        // Recording 4,000 commands spills the 16 KiB arena block many times over. clear() keeps room for
        // that peak like a vector keeps capacity: the next recording of the same size acquires its one
        // block, every later one allocates nothing.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> targets(1000);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), targets));
        command_buffer commands(world);
        const auto record = [&commands, &targets]() {
            for (const entity id : targets) {
                commands.set<position>(id, position{1.0f, 2.0f, 3.0f});
                commands.add<velocity>(id, velocity{0.5f, 0.0f, 0.0f});
                commands.add<player_tag>(id);
                commands.remove<player_tag>(id);
            }
        };

        testing::allocation_scope first = {};
        record();
        CHECK(first.allocation_count() > 4);
        CHECK(commands.command_count() == 4000);
        commands.clear();

        testing::allocation_scope second = {};
        record();
        const u64 secondCount = second.allocation_count();
        CHECK(secondCount <= 1);
        commands.clear();

        CONJURE_CHECK_NO_ALLOCATIONS(record());
        CHECK(commands.command_count() == 4000);
        const flush_report report = world.flush(commands);
        CHECK(report.applied == 4000);
        CHECK(world.get<position>(targets[999])->y == 2.0f);
        CHECK(world.has<velocity>(targets[0]));
        CHECK_FALSE(world.has<player_tag>(targets[0]));
    }

    TEST_CASE("command_buffer - flush into another world asserts") {
        ecs_fixture fixture = {};
        world other(fixture.registry);
        command_buffer commands(fixture.world);
        commands.destroy_entity(NULL_ENTITY);
        testing::expect_assert guard = {};
        const flush_report report = other.flush(commands);
        CHECK(report.applied == 0);
        CHECK(guard.count() == 1 * ASSERTS_PER_VIOLATION);
        CHECK(commands.command_count() == 1);
        commands.clear();
    }

    TEST_CASE("command_buffer - no leaks across moves and flushes") {
        // Reflection descriptions and interned names are registered process-wide on first use.
        {
            const ecs_fixture warmUp = {};
        }
        testing::memory_guard guard = {};
        {
            ecs_fixture fixture = {};
            command_buffer a(fixture.world);
            for (u32 index = 0; index < 100; ++index) {
                const entity id = a.create_entity();
                a.add<name_component>(id, name_component{std::to_string(index)});
            }
            command_buffer b(std::move(a));
            command_buffer c(fixture.world);
            c = std::move(b);
            CHECK(fixture.world.flush(c).applied == 200);
            CHECK(fixture.world.entity_count() == 100);
        }
        guard.check();
    }

    TEST_CASE("command_buffer - shrink_to_fit returns the room of an idle buffer and keeps pending commands") {
        // clear() keeps the arena room a recording grew to (vector-style capacity); shrink_to_fit() is the
        // release path world::clear and scheduler::remove_system use. With commands pending it changes
        // nothing; once the buffer is empty every block goes back and the next recording starts afresh.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::vector<entity> targets(1000);
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), targets));
        command_buffer commands(world);
        const auto record = [&commands, &targets]() {
            for (const entity id : targets) {
                commands.set<position>(id, position{1.0f, 2.0f, 3.0f});
                commands.add<velocity>(id, velocity{0.5f, 0.0f, 0.0f});
                commands.add<player_tag>(id);
                commands.remove<player_tag>(id);
            }
        };
        // Warm everything that is kept on purpose: the per-type id caches, the world's flush plan and
        // slot table, the velocity archetype the first flush moves the entities into.
        record();
        CHECK(world.flush(commands).applied == 4000);

        testing::memory_guard guard = {};
        record();
        CHECK(commands.command_count() == 4000);
        commands.shrink_to_fit();
        CHECK(commands.command_count() == 4000);
        CHECK(world.flush(commands).applied == 4000);
        CHECK(commands.empty());
        commands.shrink_to_fit();
        guard.check();

        // Still a working buffer: the next recording acquires a fresh block and applies.
        testing::allocation_scope fresh = {};
        record();
        CHECK(fresh.allocation_count() >= 1);
        CHECK(world.flush(commands).applied == 4000);
        CHECK(world.get<position>(targets[0])->z == 3.0f);
        CHECK(world.has<velocity>(targets[999]));
        CHECK_FALSE(world.has<player_tag>(targets[999]));
    }

    TEST_CASE("command_buffer - instantiate_entities hands out every id of the copy, root first") {
        // The scene names a deferred copy's inner entities before the flush (code sweep F164): one id per archive
        // entry in entry order, entry 0 being the root instantiate() returns. A later record in the same buffer
        // leaves an earlier span readable, since one buffer may hold several copies.
        ecs_fixture fixture = {};
        world &world = fixture.world;
        std::array<entity, 3> sources = {};
        CONJURE_REQUIRE_OK(world.create_entities(fixture.mask<position>(), sources));
        for (usize index = 0; index < sources.size(); ++index) {
            const f32 value = static_cast<f32>(index + 1);
            CONJURE_REQUIRE_OK(world.set(sources[index], position{value, value, value}));
        }
        core::result<entity_archive> captured = entity_archive::capture(world, sources);
        CONJURE_REQUIRE_OK(captured);
        const std::shared_ptr<const entity_archive> archive =
          std::make_shared<const entity_archive>(std::move(captured).value());

        command_buffer commands(world);
        const core::result<std::span<const entity>> first = commands.instantiate_entities(archive);
        CONJURE_REQUIRE_OK(first);
        REQUIRE(first.value().size() == archive->entity_count());
        const std::vector<entity> firstIds(first.value().begin(), first.value().end());
        const core::result<entity> root = commands.instantiate(archive);
        CONJURE_REQUIRE_OK(root);
        const core::result<std::span<const entity>> second = commands.instantiate_entities(archive);
        CONJURE_REQUIRE_OK(second);
        REQUIRE(second.value().size() == archive->entity_count());
        CHECK(std::vector<entity>(first.value().begin(), first.value().end()) == firstIds);

        std::unordered_set<u64> unique = {root.value().to_u64()};
        for (usize index = 0; index < firstIds.size(); ++index) {
            CHECK(unique.insert(firstIds[index].to_u64()).second);
            CHECK(unique.insert(second.value()[index].to_u64()).second);
        }
        const std::vector<entity> secondIds(second.value().begin(), second.value().end());

        const flush_report report = world.flush(commands);
        CHECK(report.skipped == 0);
        CHECK(world.entity_count() == 3 + 3 * 3);
        for (usize index = 0; index < sources.size(); ++index) {
            CAPTURE(index);
            const f32 value = static_cast<f32>(index + 1);
            REQUIRE(world.is_alive(firstIds[index]));
            REQUIRE(world.is_alive(secondIds[index]));
            CHECK(*world.get<position>(firstIds[index]) == position{value, value, value});
            CHECK(*world.get<position>(secondIds[index]) == position{value, value, value});
        }
        REQUIRE(world.is_alive(root.value()));
        CHECK(*world.get<position>(root.value()) == position{1.0f, 1.0f, 1.0f});

        // An empty archive reserves nothing; instantiate() answers NULL_ENTITY for it.
        const std::shared_ptr<const entity_archive> empty = std::make_shared<const entity_archive>(fixture.registry);
        const u32 reservedBefore = commands.reserved_count();
        const core::result<std::span<const entity>> none = commands.instantiate_entities(empty);
        CONJURE_REQUIRE_OK(none);
        CHECK(none.value().empty());
        const core::result<entity> noRoot = commands.instantiate(empty);
        CONJURE_REQUIRE_OK(noRoot);
        CHECK(noRoot.value() == NULL_ENTITY);
        CHECK(commands.empty());
        CHECK(commands.reserved_count() == reservedBefore);

        // A null archive and one of another registry are refused before any id is reserved.
        CONJURE_CHECK_ERROR(commands.instantiate_entities(nullptr), core::error_code::INVALID_ARGUMENT);
        component_registry otherRegistry = {};
        register_test_components(otherRegistry);
        const std::shared_ptr<const entity_archive> foreign = std::make_shared<const entity_archive>(otherRegistry);
        CONJURE_CHECK_ERROR(commands.instantiate_entities(foreign), ecs_error::ARCHIVE_CORRUPT);
        CHECK(commands.empty());
        CHECK(commands.reserved_count() == reservedBefore);
    }
}
