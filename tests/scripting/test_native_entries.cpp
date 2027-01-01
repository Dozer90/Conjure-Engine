#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "scripting_test_support.h"

#include "conjure/core/delegate.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/scripting/scripting_error.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The core-owned entries of the native table (03_scripting.md 2.1, R26) driven directly through the
// function pointers over the null host, as the managed SDK drives them: no .NET needed. The query_*
// entries need a phase, which the null host's phase hook provides.

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    /// <summary>
    /// A tag component: no column, so get_raw has nothing to hand out.
    /// </summary>
    struct entries_tag {};
}

CONJURE_COMPONENT(entries_tag, "test.scripting.entries_tag");

namespace {

    constexpr std::string_view PLAYER = "Game.Player";

    struct entries_fixture : scripting_fixture {
        entries_fixture() {
            load_fake_classes({
              make_class(PLAYER, {script_callback::UPDATE}),
              make_class("Game.Friend", {script_callback::UPDATE}),
            });
            runtime.set_mode(script_mode::PLAY);
        }

        [[nodiscard]] const conjure_native_api &api() noexcept {
            return runtime.native_api();
        }

        [[nodiscard]] u32 position_id() const noexcept {
            return registry.id_of<test_position>().value;
        }

        [[nodiscard]] u64 position_layout_hash() const noexcept {
            return core::reflect::type_info_of<test_position>()->layout_hash();
        }
    };

    /// <summary>
    /// Runs 'body' inside a query scope over test_position opened in an UPDATE phase, as a managed
    /// ComponentQuery would; the scope closes, and the runtime flushes its deferred buffer, right after it.
    /// </summary>
    template <typename Body>
    void run_in_scope(entries_fixture &fixture, Body body) {
        const std::array<u32, 1> ids = {fixture.position_id()};
        bool opened = false;
        fixture.null_host().set_phase_hook([&fixture, &ids, &body, &opened](script_phase, f32) {
            conjure_query_scope scope = {};
            opened = fixture.api().query_begin(ids.data(), 1, nullptr, 0, &scope) == 0;
            if (!opened) {
                return;
            }
            body();
            fixture.api().query_end(scope.scope_id);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        CHECK(opened);
    }

    [[nodiscard]] std::string schema_json(std::string_view fields) {
        return "{\"fields\":[" + std::string(fields) + "]}";
    }

    [[nodiscard]] conjure_managed_component_desc managed_desc(
      const std::string &name,
      const std::string &schema,
      u32 size,
      u32 alignment
    ) {
        conjure_managed_component_desc desc = {};
        desc.name_hash = core::string_id(name).hash();
        desc.full_name = name.c_str();
        desc.name_length = static_cast<int32_t>(name.size());
        desc.size = size;
        desc.alignment = alignment;
        desc.layout_hash = 0;
        desc.schema_json = schema.c_str();
        desc.schema_length = static_cast<int32_t>(schema.size());
        return desc;
    }
}

TEST_SUITE("scripting/native_entries") {

    TEST_CASE("native entries - entity create, name, find, is_alive and destroy") {
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const std::string name = "hero";
        const u64 created = api.entity_create(name.data(), static_cast<int32_t>(name.size()));
        REQUIRE(created != 0);
        const ecs::entity entity = ecs::entity::from_u64(created);
        CHECK(fixture.world.is_alive(entity));
        CHECK(api.entity_is_alive(created) == 1);
        CHECK(api.entity_find_by_name(name.data(), static_cast<int32_t>(name.size())) == created);
        CHECK(api.entity_find_by_name("nobody", 6) == 0);

        std::array<char, 8> buffer = {};
        CHECK(api.entity_get_name(created, buffer.data(), static_cast<int32_t>(buffer.size())) == 4);
        CHECK(std::string_view(buffer.data(), 4) == "hero");
        CHECK(api.entity_get_name(created, nullptr, 0) == 4);           // the needed length, nothing written
        CHECK(api.entity_get_name(created, buffer.data(), 2) == 4);     // too small: unchanged, length reported
        CHECK(api.entity_get_name(999, buffer.data(), 8) == 0);

        const u64 unnamed = api.entity_create(nullptr, 0);
        CHECK(unnamed != 0);
        CHECK(api.entity_get_name(unnamed, buffer.data(), 8) == 0);

        CHECK(api.entity_destroy(created) == 1);                        // no scripts: gone at once
        CHECK_FALSE(fixture.world.is_alive(entity));
        CHECK(api.entity_destroy(created) == 0);
        CHECK(api.entity_is_alive(created) == 0);
        CHECK(api.entity_find_by_name(name.data(), static_cast<int32_t>(name.size())) == 0);
    }

    TEST_CASE("native entries - script_add refuses an existing class before and after creation") {
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const auto owner = fixture.create_entity();
        const u64 raw = owner.to_u64();
        REQUIRE(api.script_add(raw, hash_of(PLAYER)) == 0);
        const u64 revision = fixture.runtime.asset_revision();
        const auto duplicate = status_of(scripting_error::SCRIPT_ALREADY_ATTACHED);
        CHECK(duplicate == -18);
        CHECK(api.script_add(raw, hash_of(PLAYER)) == duplicate);
        CHECK(fixture.runtime.asset_revision() == revision);
        fixture.runtime.flush_pending();
        CONJURE_REQUIRE_OK(fixture.runtime.set_entry_enabled(owner, 0, false));
        CHECK(api.script_add(raw, hash_of(PLAYER)) == duplicate);
        CHECK(fixture.runtime.scripts_of(owner).size() == 1);
        CHECK(fixture.runtime.stats().liveInstances == 1);
    }

    TEST_CASE("native entries - script_add follows removals in query order on held and reserved entities") {
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const auto owner = fixture.create_entity();
        u64 raw = owner.to_u64();
        SUBCASE("the first add waits on the lock") {}
        SUBCASE("the object has a live script") {
            REQUIRE(api.script_add(raw, hash_of(PLAYER)) == 0);
            fixture.runtime.flush_pending();
        }
        SUBCASE("the query reserves a new object") {
            raw = 0;
        }
        run_in_scope(fixture, [&]() {
            if (raw == 0) {
                raw = api.entity_create("Staged", 6);
            }
            if (!fixture.runtime.has_script(ecs::entity::from_u64(raw), hash_of(PLAYER))) {
                CHECK(api.script_add(raw, hash_of(PLAYER)) == 0);
            }
            const auto duplicate = status_of(scripting_error::SCRIPT_ALREADY_ATTACHED);
            CHECK(api.script_add(raw, hash_of(PLAYER)) == duplicate);
            CHECK(api.component_remove(raw, fixture.runtime.script_component_id().value) == 1);
            CHECK(api.script_add(raw, hash_of(PLAYER)) == 0);
            CHECK(api.script_add(raw, hash_of(PLAYER)) == duplicate);
        });
        CHECK(fixture.runtime.scripts_of(ecs::entity::from_u64(raw)).size() == 1);
        CHECK(fixture.runtime.stats().liveInstances == 1);
    }

    TEST_CASE("native entries - script_add queues a script and script_get_slots lists the live ones") {
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const ecs::entity entity = fixture.create_entity();
        CHECK(api.script_add(entity.to_u64(), hash_of(PLAYER)) == 0);   // the entry index
        CHECK(api.script_add(entity.to_u64(), hash_of("Game.Friend")) == 1);
        CHECK(api.script_add(999, hash_of(PLAYER)) == status_of(scripting_error::INSTANCE_NOT_FOUND));
        std::array<int32_t, 8> slots = {};
        CHECK(api.script_get_slots(entity.to_u64(), slots.data(), 8) == 0);     // nothing live before the flush
        fixture.runtime.flush_pending();
        CHECK(api.script_get_slots(entity.to_u64(), slots.data(), 8) == 2);
        CHECK(slots[0] != slots[1]);
        CHECK(fixture.runtime.entry_of_slot(slots[0]).entryIndex == 0);
        CHECK(fixture.runtime.entry_of_slot(slots[1]).entryIndex == 1);
        CHECK(api.script_get_slots(entity.to_u64(), slots.data(), 1) == 2);     // count reported, one written
        CHECK(api.script_get_slots(entity.to_u64(), nullptr, 0) == 2);
        CHECK(api.script_get_slots(fixture.create_entity().to_u64(), slots.data(), 8) == 0);
    }

    TEST_CASE("native entries - script_get_slots allocates nothing") {
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const ecs::entity entity = fixture.create_entity();
        REQUIRE(api.script_add(entity.to_u64(), hash_of(PLAYER)) == 0);
        REQUIRE(api.script_add(entity.to_u64(), hash_of("Game.Friend")) == 1);
        fixture.runtime.flush_pending();

        // Every managed GetScript<T>() lands here: the set is read in place.
        std::array<int32_t, 8> slots = {};
        int32_t count = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(count = api.script_get_slots(entity.to_u64(), slots.data(), 8));
        CHECK(count == 2);
        CHECK(slots[0] != slots[1]);
    }

    TEST_CASE("native entries - script_register_class outside an assembly load is ignored with a warning") {
        log_capture logs = {};
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const std::string name = "Game.Stray";
        conjure_script_class_desc desc = {};
        desc.hash = hash_of(name);
        desc.full_name = name.c_str();
        desc.name_length = static_cast<int32_t>(name.size());
        api.script_register_class(&desc);
        CHECK_FALSE(fixture.runtime.classes().is_staging_open());
        CHECK(fixture.runtime.classes().find(hash_of(name)) == nullptr);
        CHECK(fixture.runtime.classes().find_staged(hash_of(name)) == nullptr);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "Game.Stray"));

        // The next load stages and commits its own classes as usual.
        CONJURE_REQUIRE_OK(fixture.runtime.load_game_assembly({}));
        CHECK(fixture.runtime.classes().find(PLAYER) != nullptr);
        CHECK(fixture.runtime.classes().find(hash_of(name)) == nullptr);
        CHECK_FALSE(fixture.runtime.classes().is_staging_open());
    }

    TEST_CASE("native entries - component lookup, has, add, get, set and remove on a native type") {
        log_capture logs = {};
        logs.allow_errors();
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const u64 nameHash = core::string_id("test.scripting.position").hash();
        const u32 typeId = api.component_lookup_type(nameHash, sizeof(test_position), fixture.position_layout_hash());
        CHECK(typeId == fixture.position_id());
        CHECK(api.component_lookup_type(nameHash, sizeof(test_position) + 4, fixture.position_layout_hash()) == 0);
        CHECK(api.component_lookup_type(nameHash, sizeof(test_position), 1) == 0);
        CHECK(api.component_lookup_type(core::string_id("no.such").hash(), 4, 1) == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);                   // the mismatch is reported once per name
        CHECK(logs.count(core::log_level::WARN) == 1);                  // the unknown name once

        const ecs::entity entity = fixture.create_entity();
        const test_position initial = {1.0f, 2.0f, 3.0f};
        CHECK(api.component_has(entity.to_u64(), typeId) == 0);
        CHECK(api.component_add(entity.to_u64(), typeId, &initial) == 1);
        CHECK(api.component_has(entity.to_u64(), typeId) == 1);
        CHECK(api.component_add(entity.to_u64(), typeId, &initial) == 0);   // already present
        test_position read = {};
        CHECK(api.component_get(entity.to_u64(), typeId, &read) == 1);
        CHECK(read == initial);
        const test_position changed = {4.0f, 5.0f, 6.0f};
        CHECK(api.component_set(entity.to_u64(), typeId, &changed) == 1);
        CHECK(*std::as_const(fixture.world).get<test_position>(entity) == changed);
        CHECK(api.component_remove(entity.to_u64(), typeId) == 1);
        CHECK(api.component_remove(entity.to_u64(), typeId) == 0);
        CHECK(api.component_get(entity.to_u64(), typeId, &read) == 0);
        CHECK(api.component_set(entity.to_u64(), typeId, &changed) == 0);
        CHECK(api.component_add(entity.to_u64(), typeId, nullptr) == 1);    // default value
        CHECK(api.component_get(entity.to_u64(), typeId, &read) == 1);
        CHECK(read == test_position{});

        // Id 0 (unresolved_components) and ids out of range are refused everywhere.
        CHECK(api.component_has(entity.to_u64(), 0) == 0);
        CHECK(api.component_add(entity.to_u64(), 0, &initial) == 0);
        CHECK(api.component_get(entity.to_u64(), 0, &read) == 0);
        CHECK(api.component_set(entity.to_u64(), 0, &changed) == 0);
        CHECK(api.component_remove(entity.to_u64(), 0) == 0);
        CHECK(api.component_has(entity.to_u64(), 60000) == 0);
        CHECK(api.component_get(entity.to_u64(), typeId, nullptr) == 0);
        CHECK(api.component_add(999, typeId, &initial) == 0);
    }

    TEST_CASE("regression - sweep-2026-11-12 F631: component_get and component_set answer for a held tag") {
        // C# SetComponent and GetComponent now throw when these entries fail, so a tag the entity holds must not
        // read as missing only because it has no column.
        log_capture logs = {};
        entries_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.registry.register_component<entries_tag>());
        const u32 tagId = fixture.registry.id_of<entries_tag>().value;
        const conjure_native_api &api = fixture.api();
        const ecs::entity entity = fixture.create_entity();
        std::array<std::byte, 4> scratch = {};

        SUBCASE("absent: both fail") {
            CHECK(api.component_get(entity.to_u64(), tagId, scratch.data()) == 0);
            CHECK(api.component_set(entity.to_u64(), tagId, scratch.data()) == 0);
        }
        SUBCASE("held: both succeed and write nothing") {
            REQUIRE(api.component_add(entity.to_u64(), tagId, nullptr) == 1);
            scratch.fill(std::byte{0x5A});
            CHECK(api.component_get(entity.to_u64(), tagId, scratch.data()) == 1);
            CHECK(scratch[0] == std::byte{0x5A});                         // zero bytes copied
            CHECK(api.component_set(entity.to_u64(), tagId, scratch.data()) == 1);
            CHECK(fixture.world.has_raw(entity, fixture.registry.id_of<entries_tag>()));
        }
        SUBCASE("removed: both fail again") {
            REQUIRE(api.component_add(entity.to_u64(), tagId, nullptr) == 1);
            REQUIRE(api.component_remove(entity.to_u64(), tagId) == 1);
            CHECK(api.component_get(entity.to_u64(), tagId, scratch.data()) == 0);
            CHECK(api.component_set(entity.to_u64(), tagId, scratch.data()) == 0);
        }
        SUBCASE("dead entity: both fail") {
            REQUIRE(api.component_add(entity.to_u64(), tagId, nullptr) == 1);
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(entity));
            CHECK(api.component_get(entity.to_u64(), tagId, scratch.data()) == 0);
            CHECK(api.component_set(entity.to_u64(), tagId, scratch.data()) == 0);
        }
        SUBCASE("null pointers are still refused") {
            REQUIRE(api.component_add(entity.to_u64(), tagId, nullptr) == 1);
            CHECK(api.component_get(entity.to_u64(), tagId, nullptr) == 0);
            CHECK(api.component_set(entity.to_u64(), tagId, nullptr) == 0);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("native entries - query scopes expose chunk columns inside a phase and defer structural requests") {
        log_capture logs = {};
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        std::vector<ecs::entity> entities = {};
        for (u32 index = 0; index < 50; ++index) {
            const ecs::entity entity = fixture.create_entity();
            const test_position initial = {static_cast<f32>(index), 0.0f, 0.0f};
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity, initial));
            if (index % 2 == 0) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
            }
            entities.push_back(entity);
        }
        const std::array<u32, 2> ids = {fixture.position_id(), fixture.registry.id_of<test_velocity>().value};

        // Outside a phase the scope is refused (as managed Begin would be told).
        conjure_query_scope scope = {};
        CHECK(api.query_begin(ids.data(), 2, nullptr, 0, &scope) == status_of(scripting_error::NOT_IN_PHASE));
        CHECK(api.query_begin(nullptr, 2, nullptr, 0, &scope) == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(api.query_begin(ids.data(), 0, nullptr, 0, &scope) == status_of(scripting_error::NOT_SUPPORTED));
        const std::array<u32, 1> zero = {0};
        api.query_end(77);                                              // unknown scopes are ignored

        u64 reserved = 0;
        bool aliveInside = true;
        bool addedInside = false;
        u32 rows = 0;
        u32 chunks = 0;
        i32 beginError = 0;
        bool missingChunks = false;
        bool missingPositions = false;
        bool missingEntities = false;
        const u64 versionBefore = fixture.world.version();
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            CHECK(api.query_begin(zero.data(), 1, nullptr, 0, &scope) == status_of(scripting_error::NOT_SUPPORTED));
            const i32 status = api.query_begin(ids.data(), 1, nullptr, 0, &scope);
            if (status != 0) {
                beginError = status;
                return;
            }
            CHECK(fixture.world.is_locked());
            CHECK(fixture.runtime.open_query_scope_count() == 1);
            if (scope.chunks == nullptr) {
                missingChunks = true;
                api.query_end(scope.scope_id);
                return;
            }
            chunks = static_cast<u32>(scope.chunk_count);
            for (int32_t chunk = 0; chunk < scope.chunk_count; ++chunk) {
                const conjure_chunk_view &view = scope.chunks[static_cast<usize>(chunk)];
                auto *positions = static_cast<test_position *>(view.columns[0]);
                if (positions == nullptr) {
                    missingPositions = true;
                    api.query_end(scope.scope_id);
                    return;
                }
                if (view.entities == nullptr) {
                    missingEntities = true;
                    api.query_end(scope.scope_id);
                    return;
                }
                for (int32_t row = 0; row < view.count; ++row) {
                    positions[row].y = positions[row].x + 1.0f;
                    CHECK(fixture.world.is_alive(ecs::entity::from_u64(view.entities[row])));
                    ++rows;
                }
            }
            // Structural requests inside the scope are deferred to its end (R5).
            reserved = api.entity_create("later", 5);
            aliveInside = api.entity_is_alive(reserved) != 0;
            addedInside = api.component_add(entities[1].to_u64(), ids[1], nullptr) != 0;
            CHECK(api.component_remove(entities[0].to_u64(), ids[1]) == 1);
            CHECK(fixture.world.has<test_velocity>(entities[0]));       // still there until query_end
            api.query_end(scope.scope_id);
            CHECK_FALSE(fixture.world.is_locked());
            CHECK(fixture.runtime.open_query_scope_count() == 0);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});

        REQUIRE(beginError == 0);
        REQUIRE_FALSE(missingChunks);
        REQUIRE_FALSE(missingPositions);
        REQUIRE_FALSE(missingEntities);
        CHECK(rows == 50);
        CHECK(chunks == 2);                                             // two archetypes
        for (u32 index = 0; index < entities.size(); ++index) {
            CAPTURE(index);
            const test_position *position = std::as_const(fixture.world).get<test_position>(entities[index]);
            REQUIRE(position != nullptr);
            CHECK(position->y == doctest::Approx(static_cast<f32>(index) + 1.0f));
        }
        CHECK(fixture.world.version() > versionBefore);
        CHECK(reserved != 0);
        CHECK_FALSE(aliveInside);
        CHECK(addedInside);
        CHECK(fixture.world.is_alive(ecs::entity::from_u64(reserved)));
        CHECK(fixture.runtime.entity_name(ecs::entity::from_u64(reserved)) == "later");
        CHECK(fixture.world.has<test_velocity>(entities[1]));
        CHECK_FALSE(fixture.world.has<test_velocity>(entities[0]));
        CHECK(logs.count(core::log_level::WARN) == 1);                  // the id-0 request (R4)
        CHECK(logs.contains(core::log_level::WARN, "out of range"));

        // A scope left open is force-closed at phase end with a warning naming the phase.
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            const i32 status = api.query_begin(ids.data(), 2, nullptr, 0, &scope);
            if (status != 0) {
                beginError = status;
            }
        });
        fixture.runtime.run_phase(script_phase::LATE_UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        REQUIRE(beginError == 0);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.contains(core::log_level::WARN, "LATE_UPDATE"));
        CHECK(logs.contains(core::log_level::WARN, "force-closed"));
    }

    TEST_CASE("regression - code sweep OWN-P2 requests on an id entity_create reserved in a scope apply at its end") {
        // Entity.Create inside a ComponentQuery scope reserves the id; component_add refused it (it tested
        // is_alive first), so C# could not spawn with components through the deferred buffer (17_demo_games.md P2).
        log_capture logs = {};
        entries_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.registry.register_component<entries_tag>());
        const conjure_native_api &api = fixture.api();
        const u32 positionType = fixture.position_id();
        const u32 velocityType = fixture.registry.id_of<test_velocity>().value;
        const u32 tagType = fixture.registry.id_of<entries_tag>().value;
        const test_position first = {1.0f, 2.0f, 3.0f};
        const test_position second = {4.0f, 5.0f, 6.0f};
        const test_velocity speed = {7.0f, 8.0f};
        const u32 before = fixture.world.entity_count();
        u64 reserved = 0;

        SUBCASE("two components land with their values while reads inside the scope answer as for a dead entity") {
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create("spawned", 7);
                CHECK(reserved != 0);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
                CHECK(api.component_add(reserved, velocityType, &speed) == 1);
                test_position read = {};
                CHECK(api.entity_is_alive(reserved) == 0);
                CHECK(api.component_has(reserved, positionType) == 0);
                CHECK(api.component_get(reserved, positionType, &read) == 0);
                CHECK(fixture.runtime.is_deferred_reserved(ecs::entity::from_u64(reserved)));
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.is_alive(created));
            CHECK(fixture.world.entity_count() == before + 1);
            REQUIRE(fixture.world.has<test_position>(created));
            CHECK(*std::as_const(fixture.world).get<test_position>(created) == first);
            REQUIRE(fixture.world.has<test_velocity>(created));
            CHECK(*std::as_const(fixture.world).get<test_velocity>(created) == speed);
            CHECK(fixture.runtime.entity_name(created) == "spawned");
            CHECK_FALSE(fixture.runtime.is_deferred_reserved(created));
            // An ordinary entity after the flush: requests apply at once.
            CHECK(api.component_remove(reserved, velocityType) == 1);
            CHECK_FALSE(fixture.world.has<test_velocity>(created));
        }
        SUBCASE("add then remove leaves the removed component out") {
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
                CHECK(api.component_add(reserved, velocityType, &speed) == 1);
                CHECK(api.component_remove(reserved, velocityType) == 1);
                CHECK(api.component_remove(reserved, velocityType) == 0);       // nothing left to remove
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.is_alive(created));
            CHECK(fixture.world.has<test_position>(created));
            CHECK_FALSE(fixture.world.has<test_velocity>(created));
        }
        SUBCASE("a second add overwrites the first, as a set would") {
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
                CHECK(api.component_add(reserved, positionType, &second) == 1);
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.has<test_position>(created));
            CHECK(*std::as_const(fixture.world).get<test_position>(created) == second);
        }
        SUBCASE("a set after the add writes its value") {
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
                CHECK(api.component_set(reserved, positionType, &second) == 1);
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.has<test_position>(created));
            CHECK(*std::as_const(fixture.world).get<test_position>(created) == second);
        }
        SUBCASE("a set without an add never throws and is skipped; a remove with nothing added answers 0") {
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_set(reserved, positionType, &first) == 1);
                CHECK(api.component_remove(reserved, velocityType) == 0);
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.is_alive(created));
            CHECK_FALSE(fixture.world.has<test_position>(created));
            CHECK_FALSE(fixture.world.has<test_velocity>(created));
        }
        SUBCASE("a tag is added and set like any component") {
            std::array<std::byte, 4> scratch = {};
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_add(reserved, tagType, nullptr) == 1);
                CHECK(api.component_set(reserved, tagType, scratch.data()) == 1);
                CHECK(api.component_get(reserved, tagType, scratch.data()) == 0);
            });
            CHECK(fixture.world.has<entries_tag>(ecs::entity::from_u64(reserved)));
        }
        SUBCASE("script_add stages scripts the flush creates") {
            std::array<int32_t, 8> slots = {};
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.script_add(reserved, hash_of(PLAYER)) == 0);
                CHECK(api.script_add(reserved, hash_of("Game.Friend")) == 1);
                CHECK(api.script_get_slots(reserved, slots.data(), 8) == 0);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
            });
            const ecs::entity created = ecs::entity::from_u64(reserved);
            REQUIRE(fixture.world.is_alive(created));
            CHECK(fixture.world.has<test_position>(created));
            CHECK(api.script_get_slots(reserved, slots.data(), 8) == 2);        // created by the phase's flush
            CHECK(fixture.runtime.stats().liveInstances == 2);
        }
        SUBCASE("destroy wins over every request on the id, before or after it, and the id's name goes with it") {
            const usize namesBefore = fixture.runtime.entity_name_count();
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create("doomed", 6);
                CHECK(api.component_add(reserved, positionType, &first) == 1);
                CHECK(api.script_add(reserved, hash_of(PLAYER)) == 0);
                CHECK(api.entity_destroy(reserved) == 1);
                CHECK(api.entity_destroy(reserved) == 1);                       // still reserved until the flush
                CHECK(api.component_add(reserved, velocityType, &speed) == 1);
            });
            CHECK_FALSE(fixture.world.is_alive(ecs::entity::from_u64(reserved)));
            CHECK(fixture.world.entity_count() == before);
            CHECK(fixture.runtime.stats().liveInstances == 0);
            CHECK(api.entity_destroy(reserved) == 0);
            CHECK(api.entity_find_by_name("doomed", 6) == 0);
            // The flush hands the id back without a destroyed observer: the runtime forgets the name itself.
            CHECK(fixture.runtime.entity_name_count() == namesBefore);
        }
        SUBCASE("refusals keep their statuses: the script limit, a dead id; a live entity's first script is deferred") {
            const ecs::entity live = fixture.create_entity();
            const ecs::entity dead = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(dead));
            run_in_scope(fixture, [&]() {
                reserved = api.entity_create(nullptr, 0);
                for (u32 index = 0; index < MAX_SCRIPTS_PER_ENTITY; ++index) {
                    CAPTURE(index);
                    CHECK(api.script_add(reserved, index + 1) == static_cast<int32_t>(index));
                }
                CHECK(api.script_add(reserved, hash_of(PLAYER)) == status_of(scripting_error::NOT_SUPPORTED));
                CHECK(api.script_add(live.to_u64(), hash_of(PLAYER)) == 0);   // deferred to the scope's end (F069)
                CHECK(api.script_add(dead.to_u64(), hash_of(PLAYER)) == status_of(scripting_error::INSTANCE_NOT_FOUND));
                CHECK(api.component_add(dead.to_u64(), positionType, &first) == 0);
                CHECK(api.component_set(dead.to_u64(), positionType, &first) == 0);
                CHECK(api.component_remove(dead.to_u64(), positionType) == 0);
                CHECK(api.entity_destroy(dead.to_u64()) == 0);
                CHECK(api.component_add(reserved, 0, &first) == 0);
                CHECK(api.component_set(reserved, 0, &first) == 0);
                CHECK(api.component_remove(reserved, 0) == 0);
            });
            CHECK(fixture.runtime.scripts_of(ecs::entity::from_u64(reserved)).size() == MAX_SCRIPTS_PER_ENTITY);
            CHECK(fixture.runtime.scripts_of(live).size() == 1);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "no script_component"));   // the deferral is silent
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("native entries - a script switch targets one live slot and rejects a freed one") {
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const auto entity = fixture.create_entity();
        REQUIRE(api.script_add(entity.to_u64(), hash_of(PLAYER)) == 0);
        REQUIRE(api.script_add(entity.to_u64(), hash_of("Game.Friend")) == 1);
        fixture.runtime.flush_pending();
        std::array<i32, 2> slots = {};
        REQUIRE(api.script_get_slots(entity.to_u64(), slots.data(), 2) == 2);
        REQUIRE(api.script_set_enabled(slots[0], 0) == 1);
        CHECK(api.script_is_enabled(slots[0]) == 0);
        CHECK(api.script_is_enabled(slots[1]) == 1);
        CHECK(fixture.null_host().is_slot_active(slots[0]));
        fixture.runtime.flush_pending();
        CHECK_FALSE(fixture.null_host().is_slot_active(slots[0]));
        CHECK(api.script_set_enabled(slots[0], 1) == 1);
        fixture.runtime.flush_pending();
        CHECK(fixture.null_host().is_slot_active(slots[0]));
        const auto first = fixture.runtime.scripts_of(entity).front();
        fixture.runtime.remove_script(entity, first);
        fixture.runtime.flush_pending();
        CHECK(api.script_is_enabled(slots[0]) == 0);
        CHECK(api.script_set_enabled(slots[0], 1) == 0);
    }

    TEST_CASE("native entries - query flags reject unknown bits and preserve the legacy default") {
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const std::string name = "Game.Counter";
        const auto schema = schema_json(R"({"name":"count","type":"i32","offset":0})");
        const auto desc = managed_desc(name, schema, 4, 4);
        const u32 id = api.component_register_managed(&desc);
        REQUIRE(id != 0);
        const auto entity = fixture.create_entity().to_u64();
        REQUIRE(api.component_add(entity, id, nullptr) == 1);
        REQUIRE(api.component_set_enabled(entity, id, 0) == 1);
        run_in_scope(fixture, [&] {
            conjure_query_scope scope = {};
            const i32 refused = api.query_begin_access(&id, 1, 1, nullptr, 0, 3, &scope);
            CHECK(refused == status_of(scripting_error::NOT_SUPPORTED));
            CHECK(fixture.runtime.open_query_scope_count() == 1);
            REQUIRE(api.query_begin_access(&id, 1, 1, nullptr, 0, 1, &scope) == 0);
            CHECK(scope.chunk_count == 1);
            api.query_end(scope.scope_id);
            REQUIRE(api.query_begin(&id, 1, nullptr, 0, &scope) == 0);
            CHECK(scope.chunk_count == 0);
            api.query_end(scope.scope_id);
        });
    }

    TEST_CASE("native entries - component switches defer in call order for live and reserved entities") {
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const std::string name = "Game.Health";
        const auto schema = schema_json(R"({"name":"hp","type":"i32","offset":0})");
        const auto desc = managed_desc(name, schema, 4, 4);
        const u32 id = api.component_register_managed(&desc);
        REQUIRE(id != 0);
        const u64 live = fixture.create_entity().to_u64();
        const u64 added = fixture.create_entity().to_u64();
        const i32 hp = 25;
        CHECK(api.component_is_enabled(live, id) == 0);
        CHECK(api.component_set_enabled(live, id, 0) == 0);
        CHECK(api.component_set_enabled(0, id, 1) == 0);
        REQUIRE(api.component_add(live, fixture.position_id(), nullptr) == 1);
        CHECK(api.component_set_enabled(live, fixture.position_id(), 0) == 0);
        CHECK(api.component_is_enabled(live, fixture.position_id()) == 0);
        REQUIRE(api.component_add(live, id, &hp) == 1);
        REQUIRE(api.component_is_enabled(live, id) == 1);
        u64 reserved = 0;
        run_in_scope(fixture, [&] {
            reserved = api.entity_create(nullptr, 0);
            CHECK(api.component_set_enabled(reserved, id, 0) == 0);
            for (const u64 target : {added, reserved}) {
                CHECK(api.component_add(target, id, &hp) == 1);
                CHECK(api.component_set_enabled(target, id, 0) == 1);
                CHECK(api.component_is_enabled(target, id) == 0);
            }
            CHECK(api.component_set_enabled(live, id, 0) == 1);
            CHECK(api.component_is_enabled(live, id) == 1);
            CHECK(api.component_set_enabled(live, id, 1) == 1);
            CHECK(api.component_set_enabled(reserved, id, 1) == 1);
        });
        CHECK(api.component_is_enabled(live, id) == 1);
        CHECK(api.component_is_enabled(reserved, id) == 1);
        CHECK(api.component_is_enabled(added, id) == 0);
        CHECK(api.component_has(added, id) == 1);
        const i32 replacement = 37;
        CHECK(api.component_set(added, id, &replacement) == 1);
        i32 read = 0;
        CHECK(api.component_get(added, id, &read) == 1);
        CHECK(read == replacement);
        CHECK(api.component_set_enabled(added, id, 1) == 1);
        CHECK(api.component_is_enabled(added, id) == 1);
        CHECK(api.component_remove(added, id) == 1);
        CHECK(api.component_set_enabled(added, id, 0) == 0);
    }

    TEST_CASE("native entries - reloading an off struct preserves matching fields and only eligible switches") {
        log_capture logs = {};
        entries_fixture fixture = {};
        const auto &api = fixture.api();
        const std::string name = "Game.Score";
        const auto schema = schema_json(R"({"name":"points","type":"i32","offset":0})");
        const auto first = managed_desc(name, schema, 4, 4);
        const auto changed = schema_json(
          R"({"name":"other","type":"i32","offset":0},{"name":"points","type":"i32","offset":4})"
        );
        const auto second = managed_desc(name, changed, 8, 4);
        const auto noFields = schema_json("");
        const auto empty = managed_desc(name, noFields, 1, 1);
        const u32 id = api.component_register_managed(&first);
        REQUIRE(id != 0);
        const ecs::component_id type{static_cast<u16>(id)};
        const auto off = fixture.create_entity();
        const auto on = fixture.create_entity();
        const i32 points = 42;
        REQUIRE(api.component_add(off.to_u64(), id, &points) == 1);
        REQUIRE(api.component_add(on.to_u64(), id, &points) == 1);
        REQUIRE(api.component_set_enabled(off.to_u64(), id, 0) == 1);
        const auto tag = fixture.registry.info(type).offTag;
        REQUIRE(tag.is_valid());
        SUBCASE("failed redefinition restores the old switch and data") {
            ecs::world other(fixture.registry);
            const auto holder = other.create_entity();
            CONJURE_REQUIRE_OK(holder);
            CONJURE_REQUIRE_OK(other.add_raw(holder.value(), type));
            CHECK(api.component_register_managed(&second) == 0);
            CHECK(fixture.world.has_raw(off, tag));
            i32 value = 0;
            REQUIRE(api.component_get(off.to_u64(), id, &value) == 1);
            CHECK(value == points);
        }
        SUBCASE("changed layout, then no fields, then fields again") {
            REQUIRE(api.component_register_managed(&second) == id);
            CHECK(api.component_is_enabled(off.to_u64(), id) == 0);
            CHECK(api.component_is_enabled(on.to_u64(), id) == 1);
            std::array<i32, 2> values = {};
            REQUIRE(api.component_get(off.to_u64(), id, values.data()) == 1);
            CHECK(values[0] == 0);
            CHECK(values[1] == points);
            REQUIRE(api.component_register_managed(&empty) == id);
            CHECK_FALSE(fixture.registry.info(type).is_switchable());
            CHECK_FALSE(fixture.world.has_raw(off, tag));
            CHECK(api.component_set_enabled(off.to_u64(), id, 0) == 0);
            REQUIRE(api.component_register_managed(&first) == id);
            CHECK(api.component_is_enabled(off.to_u64(), id) == 1);
        }
    }

    TEST_CASE("native entries - component_register_managed refuses native names and keeps equal layouts") {
        log_capture logs = {};
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const ecs::entity entity = fixture.create_entity();
        const test_position before = {7.0f, 8.0f, 9.0f};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity, before));

        // A game struct named like a native component: refused before any instance is touched (R4).
        const std::string nativeName = "test.scripting.position";
        const std::string nativeSchema = schema_json(R"({"name":"x","type":"f32","offset":0})");
        const conjure_managed_component_desc collision = managed_desc(nativeName, nativeSchema, 4, 4);
        CHECK(api.component_register_managed(&collision) == 0);
        CHECK(logs.contains(core::log_level::WARN, "name of the native component"));
        CHECK(*std::as_const(fixture.world).get<test_position>(entity) == before);

        // A dynamic type: registered, re-registered with the same layout (same id, no reset), then with a
        // changed layout while an instance exists (same id, the value kept and the new field 0).
        const std::string dynamicName = "Game.Dyn";
        const std::string schemaV1 = schema_json(R"({"name":"value","type":"i32","offset":0})");
        const conjure_managed_component_desc first = managed_desc(dynamicName, schemaV1, 4, 4);
        const u32 id = api.component_register_managed(&first);
        REQUIRE(id != 0);
        CHECK(fixture.registry.find(core::string_id(dynamicName)).value == id);
        const int32_t value = 42;
        CHECK(api.component_add(entity.to_u64(), id, &value) == 1);
        const u32 warningsBefore = logs.count(core::log_level::WARN);
        CHECK(api.component_register_managed(&first) == id);
        CHECK(logs.count(core::log_level::WARN) == warningsBefore);
        int32_t read = 0;
        CHECK(api.component_get(entity.to_u64(), id, &read) == 1);
        CHECK(read == 42);

        const std::string schemaV2 = schema_json(
          R"({"name":"value","type":"i32","offset":0},{"name":"extra","type":"f32","offset":4})"
        );
        const conjure_managed_component_desc second = managed_desc(dynamicName, schemaV2, 8, 4);
        CHECK(api.component_register_managed(&second) == id);
        CHECK(logs.count(core::log_level::WARN) == warningsBefore);
        CHECK(fixture.registry.info(ecs::component_id{static_cast<u16>(id)}).size == 8);
        CHECK(fixture.world.has_raw(entity, ecs::component_id{static_cast<u16>(id)}));
        std::array<std::byte, 8> bytes = {};
        CHECK(api.component_get(entity.to_u64(), id, bytes.data()) == 1);
        int32_t keptValue = 0;
        f32 extra = -1.0f;
        std::memcpy(&keptValue, bytes.data(), sizeof(keptValue));
        std::memcpy(&extra, bytes.data() + 4, sizeof(extra));
        CHECK(keptValue == 42);
        CHECK(extra == 0.0f);

        // Malformed descriptors are refused.
        const std::string noFields = "{}";
        const conjure_managed_component_desc bare = managed_desc(dynamicName, noFields, 4, 4);
        CHECK(api.component_register_managed(&bare) == 0);
        CHECK(api.component_register_managed(nullptr) == 0);
    }

    TEST_CASE("regression - #424 a changed [EcsComponent] struct keeps the values of the fields it still has") {
        struct old_image {
            i32 points = 0;
            f32 speed = 0.0f;
            ecs::entity target = {};
        };
        struct expected_field {
            std::string_view name = {};
            std::string_view type = {};
            u32 offset = 0;
            std::string_view from = {};     // the old field its value comes from; none is 0
        };
        struct change {
            std::string_view what = {};
            std::vector<expected_field> fields = {};
            u32 size = 0;
            std::string_view dropped = {};      // as the WARN names them; none without one
        };
        constexpr std::string_view ENTITY = "conjure.ecs.entity";
        const std::array<change, 6> changes = {
            change{
              "a field added",
              {{"points", "i32", 0, "points"}, {"speed", "f32", 4, "speed"}, {"target", ENTITY, 8, "target"},
                {"armour", "i32", 16, ""}},
              20, "",
            },
            change{"a field removed", {{"points", "i32", 0, "points"}, {"target", ENTITY, 4, "target"}}, 12, "'speed'"},
            change{
              "a field renamed",
              {{"points", "i32", 0, "points"}, {"pace", "f32", 4, ""}, {"target", ENTITY, 8, "target"}},
              16, "'speed'",
            },
            change{
              "the fields in another order",
              {{"target", ENTITY, 0, "target"}, {"speed", "f32", 8, "speed"}, {"points", "i32", 12, "points"}},
              16, "",
            },
            change{
              "a field of another type",
              {{"points", "f32", 0, ""}, {"speed", "f32", 4, "speed"}, {"target", ENTITY, 8, "target"}},
              16, "'points'",
            },
            change{"every field another one", {{"armour", "i32", 0, ""}}, 4, "'points', 'speed', 'target'"},
        };
        for (const change &changed : changes) {
            CAPTURE(changed.what);
            log_capture logs = {};
            entries_fixture fixture = {};
            u32 told = 0;
            fixture.runtime.on_component_values_dropped = core::delegate<void()>::bind([&told]() {
                ++told;
            });
            const conjure_native_api &api = fixture.api();
            const std::string name = "Game.Changed";
            const std::string before = schema_json(
              R"({"name":"points","type":"i32","offset":0},{"name":"speed","type":"f32","offset":4},)"
              R"({"name":"target","type":"conjure.ecs.entity","offset":8})"
            );
            const conjure_managed_component_desc first = managed_desc(name, before, 16, 4);
            const u32 id = api.component_register_managed(&first);
            REQUIRE(id != 0);
            const std::array<ecs::entity, 2> holders = {fixture.create_entity(), fixture.create_entity()};
            const std::array<old_image, 2> images = {
                old_image{42, 1.5f, holders[1]},
                old_image{-7, 2.5f, holders[0]},
            };
            for (usize index = 0; index < holders.size(); ++index) {
                REQUIRE(api.component_add(holders[index].to_u64(), id, &images[index]) == 1);
            }

            std::string fields = "";
            for (const expected_field &field : changed.fields) {
                fields += std::format(
                  R"({}{{"name":"{}","type":"{}","offset":{}}})",
                  fields.empty() ? "" : ",", field.name, field.type, field.offset
                );
            }
            const std::string after = schema_json(fields);
            const conjure_managed_component_desc second = managed_desc(name, after, changed.size, 4);
            CHECK(api.component_register_managed(&second) == id);

            for (usize index = 0; index < holders.size(); ++index) {
                CAPTURE(index);
                std::vector<std::byte> bytes(changed.size);
                REQUIRE(api.component_get(holders[index].to_u64(), id, bytes.data()) == 1);
                const auto *old = reinterpret_cast<const std::byte *>(&images[index]);
                for (const expected_field &field : changed.fields) {
                    CAPTURE(field.name);
                    const usize size = field.type == ENTITY ? sizeof(ecs::entity) : 4;
                    std::array<std::byte, sizeof(ecs::entity)> expected = {};
                    if (!field.from.empty()) {
                        const usize offset = field.from == "points" ? 0 : field.from == "speed" ? 4 : 8;
                        std::memcpy(expected.data(), old + offset, size);
                    }
                    CHECK(std::memcmp(bytes.data() + field.offset, expected.data(), size) == 0);
                }
            }
            CHECK(logs.count(core::log_level::WARN) == (changed.dropped.empty() ? 0u : 1u));
            CHECK(told == (changed.dropped.empty() ? 0u : 1u));
            if (!changed.dropped.empty()) {
                CHECK(logs.contains(
                  core::log_level::WARN,
                  std::format(
                    "'Game.Changed' no longer has {} with the same type: 2 object(s) lost the value",
                    changed.dropped
                  )
                ));
            }
        }
    }

    TEST_CASE("regression - #424 a struct that cannot be redefined leaves its objects their values") {
        // Another world on the registry holds one as well, so the redefinition is refused after this world gave up
        // its own.
        log_capture logs = {};
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const std::string name = "Game.Shared";
        const std::string before = schema_json(R"({"name":"points","type":"i32","offset":0})");
        const conjure_managed_component_desc first = managed_desc(name, before, 4, 4);
        const u32 id = api.component_register_managed(&first);
        REQUIRE(id != 0);
        const ecs::component_id componentId{static_cast<u16>(id)};
        const int32_t points = 42;
        const ecs::entity holder = fixture.create_entity();
        REQUIRE(api.component_add(holder.to_u64(), id, &points) == 1);
        ecs::world other(fixture.registry);
        const core::result<ecs::entity> elsewhere = other.create_entity();
        CONJURE_REQUIRE_OK(elsewhere);
        CONJURE_REQUIRE_OK(other.add_raw(elsewhere.value(), componentId));

        const std::string after = schema_json(
          R"({"name":"points","type":"i32","offset":0},{"name":"armour","type":"i32","offset":4})"
        );
        const conjure_managed_component_desc second = managed_desc(name, after, 8, 4);
        CHECK(api.component_register_managed(&second) == 0);
        int32_t read = 0;
        CHECK(api.component_get(holder.to_u64(), id, &read) == 1);
        CHECK(read == 42);
    }

    TEST_CASE("native entries - without a runtime every entry fails softly") {
        REQUIRE(script_runtime::active() == nullptr);
        conjure_native_api api = make_native_api(nullptr);
        fill_core_native_entries(api);
        api.log_write(2, "no runtime", 10);
        conjure_script_class_desc classDesc = {};
        api.script_register_class(&classDesc);
        api.script_mark_faulted(0, 0);
        CHECK(api.script_add(1, 1) == status_of(scripting_error::NOT_INITIALISED));
        CHECK(api.script_get_slots(1, nullptr, 0) == status_of(scripting_error::NOT_INITIALISED));
        CHECK(api.entity_create("x", 1) == 0);
        CHECK(api.entity_destroy(1) == 0);
        CHECK(api.entity_is_alive(1) == 0);
        CHECK(api.entity_get_name(1, nullptr, 0) == 0);
        CHECK(api.entity_find_by_name("x", 1) == 0);
        CHECK(api.component_lookup_type(1, 4, 1) == 0);
        CHECK(api.component_register_managed(nullptr) == 0);
        CHECK(api.component_has(1, 1) == 0);
        CHECK(api.component_add(1, 1, nullptr) == 0);
        CHECK(api.component_remove(1, 1) == 0);
        CHECK(api.component_get(1, 1, nullptr) == 0);
        CHECK(api.component_set(1, 1, nullptr) == 0);
        conjure_query_scope scope = {};
        const std::array<u32, 1> ids = {1};
        CHECK(api.query_begin(ids.data(), 1, nullptr, 0, &scope) == status_of(scripting_error::NOT_INITIALISED));
        api.query_end(1);
    }

    TEST_CASE("regression - review 12 native entries reject calls off the main thread") {
        entries_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        const ecs::entity entity = fixture.create_entity();
        expect_assert guard = {};
        int32_t alive = -1;
        int32_t added = -1;
        u64 created = 1;
        {
            // A Task that captured the raw function pointers (the managed guard was bypassed, D10).
            core::jobs::dedicated_thread worker("scripting-wrong-thread", [&](std::stop_token) {
                alive = api.entity_is_alive(entity.to_u64());
                added = api.script_add(entity.to_u64(), hash_of(PLAYER));
                created = api.entity_create("x", 1);
            });
            worker.join();
        }
        CHECK(alive == 0);
        CHECK(added == status_of(scripting_error::NOT_INITIALISED));
        CHECK(created == 0);
        CHECK(fixture.world.is_alive(entity));
        CHECK(fixture.runtime.scripts_of(entity).empty());
#if CONJURE_ASSERTS_ENABLED
        CHECK(guard.count() == 3);
#endif
    }
}
