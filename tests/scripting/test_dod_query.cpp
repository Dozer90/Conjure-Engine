#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/chunk_view.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/world.h"
#include "conjure/physics/character_controller.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/scripting/scripting_error.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    constexpr std::string_view POSITION_WRITER = "Conjure.TestScripts.PositionWriter";
    constexpr std::string_view BAD_MIRROR_USER = "Conjure.TestScripts.BadMirrorUser";
    constexpr std::string_view FORGETFUL = "Conjure.TestScripts.ForgetfulQuery";
    constexpr std::string_view DEFERRED_CREATOR = "Conjure.TestScripts.DeferredCreator";
    constexpr std::string_view DEFERRED_SPAWNER = "Conjure.TestScripts.DeferredSpawner";
    constexpr std::string_view SCORE_USER = "Conjure.TestScripts.ScoreUser";
    constexpr std::string_view UNGUARDED_SCORE_USER = "Conjure.TestScripts.UnguardedScoreUser";
    constexpr std::string_view FLAGS_USER = "Conjure.TestScripts.FlagsMirrorUser";
    constexpr std::string_view TOGGLE_USER = "Conjure.TestScripts.ToggleUser";
    constexpr std::string_view WRONG_COLUMN_USER = "Conjure.TestScripts.WrongColumnUser";
    constexpr std::string_view QUERY_IN_CREATE = "Conjure.TestScripts.QueryInCreate";
    constexpr std::string_view UNDESCRIBABLE_MIRROR_USER = "Conjure.TestScripts.UndescribableMirrorUser";
    constexpr std::string_view SQUAD_USER = "Conjure.TestScripts.SquadUser";
    constexpr std::string_view DYNAMIC_SCHEMA_PROBE = "Conjure.TestScripts.DynamicSchemaProbe";
    constexpr std::string_view FACADE_EXISTS_PROBE = "Conjure.TestScripts.FacadeExistsProbe";
    constexpr std::string_view EXCLUDE_VELOCITY_PROBE = "Conjure.TestScripts.ExcludeVelocityProbe";
    constexpr std::string_view EXCLUDE_INACTIVE_PROBE = "Conjure.TestScripts.ExcludeInactiveProbe";
    constexpr std::string_view READ_ONLY_COLUMN_WRITER = "Conjure.TestScripts.ReadOnlyColumnWriter";

    /// <summary>
    /// The Score {int Value; float Bonus} an entity holds, read from its column; nullopt without one.
    /// </summary>
    struct score_value {
        i32 value = 0;
        f32 bonus = 0.0f;
    };

    [[nodiscard]] std::optional<score_value> score_of(const dotnet_fixture &fixture, ecs::entity entity) {
        const ecs::component_id scoreId = fixture.registry.find(core::string_id("Conjure.TestScripts.Score"));
        const void *raw = scoreId.is_valid() ? fixture.world.get_raw(entity, scoreId) : nullptr;
        if (raw == nullptr) {
            return std::nullopt;
        }
        score_value read = {};
        std::memcpy(&read.value, raw, sizeof(read.value));
        std::memcpy(&read.bonus, static_cast<const std::byte *>(raw) + sizeof(read.value), sizeof(read.bonus));
        return read;
    }

    /// <summary>
    /// Stand-ins for the scene's disabled and inactive tags in a world without the scene module: the same
    /// registered names and the same empty layout, so Conjure.Components.Disabled and QueryExclude.Inactive
    /// resolve to them.
    /// </summary>
    struct test_disabled_tag {};
    struct test_inactive_tag {};
}

CONJURE_COMPONENT(test_disabled_tag, "conjure.scene.disabled");
CONJURE_COMPONENT(test_inactive_tag, "conjure.scene.inactive");

namespace {

    /// <summary>
    /// The rows a scope visits, over every chunk.
    /// </summary>
    [[nodiscard]] i32 row_count(const conjure_query_scope &scope) {
        i32 rows = 0;
        for (i32 chunk = 0; chunk < scope.chunk_count; ++chunk) {
            rows += scope.chunks[chunk].count;
        }
        return rows;
    }

    /// <summary>
    /// Guard the scope id and the first chunk inside a phase hook. A later success cannot erase an earlier
    /// failure, and only the test, after run_phase returns, can end the case.
    /// </summary>
    struct scope_checks {
        core::status opening = {};
        bool singleChunk = true;

        [[nodiscard]] bool opened(const core::result<u32> &id) {
            if (!id.has_value()) {
                opening = id.get_error();
                return false;
            }
            return true;
        }

        [[nodiscard]] bool one_chunk(const conjure_query_scope &scope) {
            if (scope.chunk_count != 1 || scope.chunks == nullptr) {
                singleChunk = false;
                return false;
            }
            return true;
        }

        void require_success() const {
            CONJURE_REQUIRE_OK(opening);
            REQUIRE(singleChunk);
        }
    };

    /// <summary>
    /// The change version of the column of 'id' in every chunk holding it, in chunk order.
    /// </summary>
    [[nodiscard]] std::vector<u64> column_versions(ecs::world &world, ecs::component_id id) {
        ecs::query_desc desc = {};
        desc.with.set(id);
        std::vector<u64> versions = {};
        world.create_query(desc).for_each_chunk([&versions, id](ecs::chunk_view &view) {
            versions.push_back(view.column_version(id));
        });
        return versions;
    }

    /// <summary>
    /// The schema JSON a managed [EcsComponent] description carries, around the given field objects.
    /// </summary>
    [[nodiscard]] std::string managed_schema(std::string_view fields) {
        return "{\"fields\":[" + std::string(fields) + "]}";
    }

    /// <summary>
    /// A managed component description over 'name' and 'schema', which must outlive it.
    /// </summary>
    [[nodiscard]] conjure_managed_component_desc managed_component(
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
        desc.schema_json = schema.c_str();
        desc.schema_length = static_cast<int32_t>(schema.size());
        return desc;
    }

    /// <summary>
    /// 'plain' entities with test_position only and 'moving' ones with test_position and test_velocity.
    /// </summary>
    void add_positions(scripting_fixture &fixture, u32 plain, u32 moving) {
        for (u32 index = 0; index < plain; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        }
        for (u32 index = 0; index < moving; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
        }
    }
}

TEST_SUITE("scripting/dod_query") {

    TEST_CASE("dod query - span writes through the mirror are visible to native [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        std::vector<ecs::entity> entities = {};
        for (u32 index = 0; index < 100; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(
              fixture.world.add<test_position>(entity, test_position{static_cast<f32>(index), 1.0f, 2.0f})
            );
            if (index % 2 == 0) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));     // a second archetype
            }
            entities.push_back(entity);
        }
        const script_entry_id writer = fixture.add_script(fixture.create_entity(), POSITION_WRITER);
        const u64 versionBefore = fixture.world.version();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(writer, "Rows") == 100);
        CHECK(fixture.field_i64(writer, "Chunks") == 2);
        for (u32 index = 0; index < entities.size(); ++index) {
            CAPTURE(index);
            const test_position *position = std::as_const(fixture.world).get<test_position>(entities[index]);
            REQUIRE(position != nullptr);
            CHECK(position->x == doctest::Approx(static_cast<f32>(index) + 1.0f));
            CHECK(position->y == doctest::Approx(1.0f));
        }
        CHECK(fixture.world.version() > versionBefore);           // the written column was stamped
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - a mirror layout mismatch throws and is logged once [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        const script_entry_id user = fixture.add_script(fixture.create_entity(), BAD_MIRROR_USER);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "Attempts") == 2);
        // Native reports the mismatch once; every attempt still throws into the guard.
        u32 mismatchLogs = 0;
        for (const std::string &message : logs.messages(core::log_level::ERR)) {
            if (message.find("mirror of 'test.scripting.position' does not match") != std::string::npos) {
                ++mismatchLogs;
            }
        }
        CHECK(mismatchLogs == 1);
        CHECK(logs.contains(core::log_level::ERR, "InvalidOperationException"));
        CHECK(fixture.runtime.open_query_scope_count() == 0);
    }

    TEST_CASE(
      "dod query - a forgotten dispose is force-closed with a warning at phase end [dotnet]" * doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        const script_entry_id forgetful = fixture.add_script(fixture.create_entity(), FORGETFUL);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(forgetful, "Opened") == 1);
        CHECK(logs.contains(core::log_level::WARN, "force-closed"));
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        // The world is usable again: structural changes succeed.
        CONJURE_CHECK_OK(fixture.world.create_entity());
    }

    TEST_CASE(
      "dod query - a structural request inside a scope is deferred to the scope end [dotnet]" * doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        const script_entry_id creator = fixture.add_script(fixture.create_entity(), DEFERRED_CREATOR);
        const u32 before = fixture.world.entity_count();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.world.entity_count() == before + 1);
        const ecs::entity created = ecs::entity::from_u64(fixture.fields_of(creator).root()["Created"].as_u64());
        CHECK_FALSE(created.is_null());
        CHECK(fixture.world.is_alive(created));
        CHECK(fixture.field_i64(creator, "AliveInsideScope") == 0);   // reserved, not yet alive inside the scope
        CHECK(fixture.runtime.entity_name(created) == "deferred");
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep OWN-P2 an entity created in a ComponentQuery scope takes components, scripts and a "
      "destroy that apply when the scope closes [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        const script_entry_id spawner = fixture.add_script(fixture.create_entity(), DEFERRED_SPAWNER);
        const u32 before = fixture.world.entity_count();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        REQUIRE(fixture.field_i64(spawner, "Completed") == 1);         // no call inside the scope threw
        const core::json::document fields = fixture.fields_of(spawner);
        const auto entityField = [&fields](std::string_view name) {
            return ecs::entity::from_u64(fields.root()[name].as_u64());
        };

        // Inside the scope the reserved entity read as not alive yet.
        CHECK(fixture.field_i64(spawner, "AliveInside") == 0);
        CHECK(fixture.field_i64(spawner, "HasInside") == 0);
        CHECK(fixture.field_i64(spawner, "TryGetInside") == 0);
        CHECK(fixture.field_i64(spawner, "NameInside") == 0);
        CHECK(fixture.field_i64(spawner, "GetThrewNotAlive") == 1);
        CHECK(fixture.field_i64(spawner, "RemovedAdded") == 1);
        CHECK(fixture.field_i64(spawner, "RemovedMissing") == 0);
        CHECK(fixture.field_i64(spawner, "DestroyAnswer") == 1);
        CHECK(fixture.world.entity_count() == before + 6);             // seven created, one destroyed

        SUBCASE("two components") {
            const ecs::entity two = entityField("TwoComponents");
            REQUIRE(fixture.world.is_alive(two));
            const test_position *position = std::as_const(fixture.world).get<test_position>(two);
            REQUIRE(position != nullptr);
            CHECK(*position == test_position{1.0f, 2.0f, 3.0f});
            const std::optional<score_value> score = score_of(fixture, two);
            REQUIRE(score.has_value());
            CHECK(score->value == 7);
            CHECK(score->bonus == doctest::Approx(0.5f));
            CHECK(fixture.runtime.entity_name(two) == "two");
        }
        SUBCASE("add then remove") {
            const ecs::entity added = entityField("AddRemove");
            REQUIRE(fixture.world.is_alive(added));
            REQUIRE(fixture.world.has<test_position>(added));
            CHECK(std::as_const(fixture.world).get<test_position>(added)->x == doctest::Approx(4.0f));
            CHECK_FALSE(score_of(fixture, added).has_value());
        }
        SUBCASE("a second add overwrites the first and a set after an add writes") {
            const std::optional<score_value> overwritten = score_of(fixture, entityField("Overwritten"));
            REQUIRE(overwritten.has_value());
            CHECK(overwritten->value == 2);
            const std::optional<score_value> set = score_of(fixture, entityField("SetAfterAdd"));
            REQUIRE(set.has_value());
            CHECK(set->value == 3);
            CHECK(set->bonus == doctest::Approx(1.5f));
        }
        SUBCASE("a set without an add did not throw and is skipped") {
            const ecs::entity setOnly = entityField("SetOnly");
            REQUIRE(fixture.world.is_alive(setOnly));
            CHECK_FALSE(score_of(fixture, setOnly).has_value());
        }
        SUBCASE("a script added in the scope is created by the phase's flush") {
            const ecs::entity scripted = entityField("Scripted");
            REQUIRE(fixture.world.is_alive(scripted));
            CHECK(fixture.world.has<test_position>(scripted));
            const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(scripted);
            REQUIRE(scripts.size() == 1);
            CHECK(fixture.field_i64(scripts[0], "Created") == 1);
            CHECK(fixture.runtime.stats().liveInstances == 2);         // the spawner and this marker
        }
        SUBCASE("a destroy wins: the entity never exists and its script is never created") {
            const ecs::entity destroyed = entityField("Destroyed");
            CHECK_FALSE(destroyed.is_null());
            CHECK_FALSE(fixture.world.is_alive(destroyed));
            CHECK(fixture.runtime.find_entity_by_name("destroyed").is_null());
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - an [EcsComponent] struct becomes a dynamic component [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        const ecs::component_id scoreId = fixture.registry.find(core::string_id("Conjure.TestScripts.Score"));
        REQUIRE(scoreId.is_valid());
        const ecs::component_info &info = fixture.registry.info(scoreId);
        CHECK(info.size == 8);
        CHECK(info.alignment == 4);
        CHECK(has_flag(info.flags, ecs::component_flags::DYNAMIC));
        REQUIRE(info.reflection != nullptr);
        REQUIRE(info.reflection->fields.size() == 2);
        CHECK(info.reflection->fields[0].name == "value");
        CHECK(info.reflection->fields[1].name == "bonus");
        CHECK(info.reflection->fields[1].offset == 4);

        const ecs::entity entity = fixture.create_entity();
        const script_entry_id user = fixture.add_script(entity, SCORE_USER);
        CHECK(fixture.world.has_raw(entity, scoreId));                 // OnCreate added it
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "HasScore") == 1);
        CHECK(fixture.field_i64(user, "LastValue") == 3);
        CHECK(fixture.field_f64(user, "LastBonus") == doctest::Approx(1.5));
        const void *raw = std::as_const(fixture.world).get_raw(entity, scoreId);
        REQUIRE(raw != nullptr);
        i32 value = 0;
        f32 bonus = 0.0f;
        std::memcpy(&value, raw, sizeof(value));
        std::memcpy(&bonus, static_cast<const std::byte *>(raw) + 4, sizeof(bonus));
        CHECK(value == 3);
        CHECK(bonus == doctest::Approx(1.5f));

        // Reloading re-registers the same name under the same id.
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(fixture.registry.find(core::string_id("Conjure.TestScripts.Score")) == scoreId);
        CHECK(fixture.world.has_raw(entity, scoreId));
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "LastValue") == 4);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F631: an unguarded AddComponent in OnCreate survives a hot reload and only a "
      "copy of the entity faults on it [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();                                            // the copy's OnCreate throws on purpose
        dotnet_fixture fixture = {};
        const ecs::component_id scoreId = fixture.registry.find(core::string_id("Conjure.TestScripts.Score"));
        REQUIRE(scoreId.is_valid());
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id user = fixture.add_script(entity, UNGUARDED_SCORE_USER);
        REQUIRE(fixture.world.has_raw(entity, scoreId));                // OnCreate added it
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        REQUIRE(fixture.field_i64(user, "Updates") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);

        SUBCASE("a hot reload recreates the instance without OnCreate: nothing throws and it keeps updating") {
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
            CHECK(logs.count(core::log_level::ERR) == 0);
            CHECK_FALSE(fixture.runtime.entry(user)->has_flag(script_entry_flags::FAULTED));
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(fixture.field_i64(user, "Updates") == 2);
            const std::optional<score_value> score = score_of(fixture, entity);
            REQUIRE(score.has_value());
            CHECK(score->value == 10);                                  // the Score OnCreate added, untouched
        }
        SUBCASE("a copy of the entity runs OnCreate on the Score it was copied with: the add throws") {
            const std::array<ecs::entity, 1> captured = {entity};
            core::result<ecs::entity_archive> archive = ecs::entity_archive::capture(fixture.world, captured);
            CONJURE_REQUIRE_OK(archive);
            const std::shared_ptr<const ecs::entity_archive> shared =
              std::make_shared<const ecs::entity_archive>(std::move(archive).value());
            const core::result<ecs::entity> copy = fixture.world.instantiate(shared);
            CONJURE_REQUIRE_OK(copy);
            fixture.runtime.flush_pending();
            const std::vector<script_entry_id> copied = fixture.runtime.scripts_of(copy.value());
            REQUIRE(copied.size() == 1);
            const script_entry_id copyUser = copied[0];
            CHECK(logs.contains(core::log_level::ERR, "UnguardedScoreUser.Create threw"));
            CHECK(logs.contains(core::log_level::ERR, "already has Score"));
            CHECK(logs.contains(core::log_level::WARN, "OnCreate of 'Conjure.TestScripts.UnguardedScoreUser'"));
            CHECK(fixture.runtime.entry(copyUser)->has_flag(script_entry_flags::FAULTED));

            // Every callback of the copy's instance is off; the original keeps updating.
            const i64 copyUpdates = fixture.field_i64(copyUser, "Updates");
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(fixture.field_i64(copyUser, "Updates") == copyUpdates);
            CHECK(fixture.field_i64(user, "Updates") == 2);
            CHECK_FALSE(fixture.runtime.entry(user)->has_flag(script_entry_flags::FAULTED));
        }
    }

    TEST_CASE("dod query - C# reads and writes both slide settings [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        // Register the real header-only component layout. No physics world or simulation step is needed.
        CONJURE_REQUIRE_OK(fixture.registry.register_component<physics::character_controller>());
        const auto rider = fixture.create_entity();
        physics::character_controller initial = {};
        initial.slideOnMovingGround = true;
        initial.counterSlide = 0.25f;
        initial.ground = physics::ground_state::ON_STEEP_GROUND;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(rider, initial));
        const auto probe = fixture.add_script(rider, "Conjure.TestScripts.SlideSettingsProbe");
        for (const bool first : {true, false}) {
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(fixture.field_i64(probe, "Defaults") == 1);
            CHECK(fixture.field_i64(probe, "SlideSeen") == (first ? 1 : 0));
            CHECK(fixture.field_f64(probe, "CounterSeen") == (first ? 0.25 : 0.75));
            const auto *written = std::as_const(fixture.world).get<physics::character_controller>(rider);
            REQUIRE(written != nullptr);
            CHECK(written->slideOnMovingGround == !first);
            CHECK(written->counterSlide == (first ? 0.75f : 0.25f));
            CHECK(written->ground == initial.ground);
            CHECK(written->groundNormal == initial.groundNormal);
        }
    }

    TEST_CASE(
      "regression - review 3 mirrors and [EcsComponent]s with bool fields use the managed layout [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};

        // The mirror: Marshal.OffsetOf would put layer at 4 and the size at 12; the managed layout is 8 bytes.
        const ecs::entity flagged = fixture.create_entity();
        test_flags flags = {};
        flags.active = true;
        flags.layer = 3;
        flags.mask = 0x0F0F;
        flags.weight = 2.5f;
        CONJURE_REQUIRE_OK(fixture.world.add<test_flags>(flagged, flags));
        const script_entry_id user = fixture.add_script(flagged, FLAGS_USER);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "Resolved") == 1);
        CHECK(fixture.field_i64(user, "ActiveSeen") == 1);
        CHECK(fixture.field_i64(user, "LayerSeen") == 3);
        CHECK(fixture.field_i64(user, "MaskSeen") == 0x0F0F);
        CHECK(fixture.field_f64(user, "WeightSeen") == doctest::Approx(2.5));
        const test_flags *written = std::as_const(fixture.world).get<test_flags>(flagged);
        REQUIRE(written != nullptr);
        CHECK_FALSE(written->active);
        CHECK(written->layer == 3);
        CHECK(written->mask == 0x0F0F);
        CHECK(written->weight == doctest::Approx(3.5f));

        // The [EcsComponent]: registered with the managed size and offsets, read and written through them.
        const ecs::component_id toggleId = fixture.registry.find(core::string_id("Conjure.TestScripts.Toggle"));
        REQUIRE(toggleId.is_valid());
        const ecs::component_info &info = fixture.registry.info(toggleId);
        CHECK(info.size == 8);
        CHECK(info.alignment == 4);
        REQUIRE(info.reflection != nullptr);
        REQUIRE(info.reflection->fields.size() == 4);
        CHECK(info.reflection->fields[0].name == "on");
        CHECK(info.reflection->fields[0].offset == 0);
        CHECK(info.reflection->fields[1].name == "level");
        CHECK(info.reflection->fields[1].offset == 1);
        CHECK(info.reflection->fields[2].name == "mask");
        CHECK(info.reflection->fields[2].offset == 2);
        CHECK(info.reflection->fields[3].name == "weight");
        CHECK(info.reflection->fields[3].offset == 4);
        const ecs::entity toggled = fixture.create_entity();
        const script_entry_id toggleUser = fixture.add_script(toggled, TOGGLE_USER);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(toggleUser, "LastOn") == 1);
        CHECK(fixture.field_i64(toggleUser, "LastLevel") == 2);
        CHECK(fixture.field_i64(toggleUser, "LastMask") == 0x0101);
        CHECK(fixture.field_f64(toggleUser, "LastWeight") == doctest::Approx(1.5));
        const auto *raw = static_cast<const std::byte *>(std::as_const(fixture.world).get_raw(toggled, toggleId));
        REQUIRE(raw != nullptr);
        CHECK(raw[0] == std::byte{0});                                  // flipped by the script
        CHECK(raw[1] == std::byte{3});                                  // incremented
        u16 mask = 0;
        f32 weight = 0.0f;
        std::memcpy(&mask, raw + 2, sizeof(mask));
        std::memcpy(&weight, raw + 4, sizeof(weight));
        CHECK(mask == 0x0101);
        CHECK(weight == doctest::Approx(1.5f));
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE(
      "regression - review 16 mirror ids are resolved again after a new handshake [dotnet]" * doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        {
            dotnet_fixture first = {};
            CONJURE_REQUIRE_OK(first.world.add<test_position>(first.create_entity()));
            const script_entry_id writer = first.add_script(first.create_entity(), POSITION_WRITER);
            first.runtime.run_phase(script_phase::UPDATE, 0.1f);
            CHECK(first.field_i64(writer, "Rows") == 1);
        }

        // A registry where test_position has another id: a cached ComponentType<TestPosition>.Id would
        // point at the wrong column.
        ecs::component_registry registry = {};
        CONJURE_REQUIRE_OK(register_script_component(registry));
        CONJURE_REQUIRE_OK(registry.register_component<test_velocity>());
        CONJURE_REQUIRE_OK(registry.register_component<test_flags>());
        CONJURE_REQUIRE_OK(registry.register_component<test_position>());
        ecs::world world(registry);
        script_runtime runtime(create_script_host(script_backend::DOTNET));
        runtime.attach_registry(&registry);
        runtime.attach_world(&world);
        script_runtime_config config = {};
        config.host.backend = script_backend::DOTNET;
        config.host.managedDirectory = managed_directory();
        config.gameAssemblyPath = test_scripts_assembly("v1");
        config.initialMode = script_mode::PLAY;
        CONJURE_REQUIRE_OK(runtime.initialise(config));
        const core::result<ecs::entity> positioned = world.create_entity();
        CONJURE_REQUIRE_OK(positioned);
        CONJURE_REQUIRE_OK(world.add<test_position>(positioned.value(), test_position{5.0f, 0.0f, 0.0f}));
        const core::result<ecs::entity> scripted = world.create_entity();
        CONJURE_REQUIRE_OK(scripted);
        const script_entry_id writer = runtime.add_script(scripted.value(), hash_of(POSITION_WRITER), {});
        runtime.flush_pending();
        runtime.run_phase(script_phase::UPDATE, 0.1f);
        core::result<core::json::document> collected = runtime.collect_entry_fields(writer);
        CONJURE_REQUIRE_OK(collected);
        CHECK(collected.value().root()["Rows"].as_i64() == 1);
        CHECK(std::as_const(world).get<test_position>(positioned.value())->x == doctest::Approx(6.0f));
        CHECK(logs.count(core::log_level::ERR) == 0);
        runtime.destroy_all(false);
        runtime.shutdown();
        runtime.attach_world(nullptr);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F161: ChunkView.Get with the wrong component type throws [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        std::vector<ecs::entity> entities = {};
        for (u32 index = 0; index < 3; ++index) {
            const ecs::entity entity = fixture.create_entity();
            const test_position position{static_cast<f32>(index) + 0.5f, 2.0f, 3.0f};
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity, position));
            entities.push_back(entity);
        }
        const script_entry_id user = fixture.add_script(fixture.create_entity(), WRONG_COLUMN_USER);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_string(user, "Caught") == "InvalidOperationException");
        for (u32 index = 0; index < entities.size(); ++index) {
            CAPTURE(index);
            const test_position *position = std::as_const(fixture.world).get<test_position>(entities[index]);
            REQUIRE(position != nullptr);
            CHECK(*position == test_position{static_cast<f32>(index) + 0.5f, 2.0f, 3.0f});
        }
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - F610 ChunkView.Get throws on a read-only column [dotnet]" * doctest::timeout(60)) {
        // QueryReadOnly.Of<TestPosition>() on a TestPosition + TestVelocity query: the managed write mask leaves
        // column 0 unstamped and Get on it throws, while column 1 stays writable and is stamped. QueryReadOnly.All
        // makes every column read-only, and a read-only component the query does not require is refused.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        std::vector<ecs::entity> entities = {};
        for (u32 index = 0; index < 3; ++index) {
            const ecs::entity entity = fixture.create_entity();
            const test_position position{static_cast<f32>(index) + 0.5f, 2.0f, 3.0f};
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity, position));
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
            entities.push_back(entity);
        }
        const ecs::component_id positionId = fixture.registry.id_of<test_position>();
        const ecs::component_id velocityId = fixture.registry.id_of<test_velocity>();
        const script_entry_id user = fixture.add_script(fixture.create_entity(), READ_ONLY_COLUMN_WRITER);
        const std::vector<u64> positionBefore = column_versions(fixture.world, positionId);
        const std::vector<u64> velocityBefore = column_versions(fixture.world, velocityId);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);

        CHECK(fixture.field_string(user, "Caught") == "InvalidOperationException");
        CHECK(fixture.field_string(user, "CaughtAll") == "InvalidOperationException");
        CHECK(fixture.field_string(user, "CaughtForeign") == "ArgumentException");
        CHECK(fixture.field_i64(user, "PositionWritable") == 0);
        CHECK(fixture.field_i64(user, "VelocityWritable") == 1);
        CHECK(fixture.field_f64(user, "FirstX") == doctest::Approx(0.5));
        CHECK(fixture.field_i64(user, "AllRows") == 3);
        CHECK(column_versions(fixture.world, positionId) == positionBefore);
        const std::vector<u64> velocityAfter = column_versions(fixture.world, velocityId);
        REQUIRE(velocityAfter.size() == velocityBefore.size());
        REQUIRE_FALSE(velocityAfter.empty());
        CHECK(velocityAfter[0] > velocityBefore[0]);
        for (u32 index = 0; index < entities.size(); ++index) {
            CAPTURE(index);
            const test_position &position = CONJURE_REQUIRE_NOT_NULL(
              std::as_const(fixture.world).get<test_position>(entities[index])
            );
            CHECK(position == test_position{static_cast<f32>(index) + 0.5f, 2.0f, 3.0f});
            const test_velocity &velocity = CONJURE_REQUIRE_NOT_NULL(
              std::as_const(fixture.world).get<test_velocity>(entities[index])
            );
            CHECK(velocity.x == doctest::Approx(1.0f));
        }
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F448: ComponentQuery.Begin outside a script phase names NOT_IN_PHASE [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        // add_script flushes outside any phase: OnCreate runs there and the scope is refused.
        const script_entry_id probe = fixture.add_script(fixture.create_entity(), QUERY_IN_CREATE);
        const std::string message = fixture.field_string(probe, "Message");
        CHECK(message.find("NOT_IN_PHASE") != std::string::npos);
        CHECK(message.find("OnUpdate") != std::string::npos);
        CHECK(message.find("scripting status") == std::string::npos);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F449: an undescribable mirror is reflected and logged once [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        dotnet_fixture fixture = {};
        const script_entry_id user = fixture.add_script(fixture.create_entity(), UNDESCRIBABLE_MIRROR_USER);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "Zeros") == 6);
        u32 describeErrors = 0;
        for (const std::string &message : logs.messages(core::log_level::ERR)) {
            if (message.find("AutoLayoutPosition") != std::string::npos) {
                ++describeErrors;
            }
        }
        CHECK(describeErrors == 1);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F662: an [EcsComponent] enum field registers as its integer [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        const ecs::component_id squadId = fixture.registry.find(core::string_id("Conjure.TestScripts.Squad"));
        REQUIRE(squadId.is_valid());
        const ecs::component_info &info = fixture.registry.info(squadId);
        CHECK(info.size == 8);
        REQUIRE(info.reflection != nullptr);
        REQUIRE(info.reflection->fields.size() == 2);
        CHECK(info.reflection->fields[1].name == "team");
        CHECK(info.reflection->fields[1].kind == core::reflect::field_kind::I32);
        CHECK(info.reflection->fields[1].offset == 4);

        const script_entry_id user = fixture.add_script(fixture.create_entity(), SQUAD_USER);
        const script_entry_id probe = fixture.add_script(fixture.create_entity(), DYNAMIC_SCHEMA_PROBE);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(user, "LastTeam") == 2);               // Mode.Jump
        // A field a dynamic component cannot hold is refused by name before it reaches native.
        CHECK(fixture.field_i64(probe, "SchemaIsNull") == 1);
        const std::string refusal = fixture.field_string(probe, "Refusal");
        CHECK(refusal.find("Clip") != std::string::npos);
        CHECK(refusal.find("AssetRef") != std::string::npos);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F663: an [EcsComponent] keeps Pad<digits> fields and their alignment [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        const ecs::component_id seatsId = fixture.registry.find(core::string_id("Conjure.TestScripts.Seats"));
        REQUIRE(seatsId.is_valid());
        const ecs::component_info &info = fixture.registry.info(seatsId);
        CHECK(info.size == 16);
        CHECK(info.alignment == 8);
        REQUIRE(info.reflection != nullptr);
        REQUIRE(info.reflection->fields.size() == 2);
        CHECK(info.reflection->fields[0].name == "row");
        CHECK(info.reflection->fields[1].name == "pad1");
        CHECK(info.reflection->fields[1].offset == 8);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - reopening a scope over the same types allocates nothing after warm-up") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        // More rows than one chunk holds, in two archetypes, so a scope spans several chunk views.
        constexpr u32 POSITION_COUNT = 2000;
        for (u32 index = 0; index < POSITION_COUNT; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            if (index % 4 == 0) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
            }
        }
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        u32 failures = 0;
        u32 chunksSeen = 0;
        const auto openAndClose = [&](u32 repetitions) {
            for (u32 repetition = 0; repetition < repetitions; ++repetition) {
                conjure_query_scope scope = {};
                const core::result<u32> opened = fixture.runtime.begin_query_scope(position, scope);
                if (!opened.has_value()) {
                    ++failures;
                    continue;
                }
                chunksSeen = static_cast<u32>(scope.chunk_count);
                fixture.runtime.end_query_scope(opened.value());
            }
        };

        // Warm-up: the first scope builds the cached query and the reusable scope state.
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            openAndClose(1);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(failures == 0);
        CHECK(chunksSeen >= 2);                                         // at least one chunk per archetype
        CHECK(fixture.runtime.stats().cachedQueries == 1);

        // Steady state: 100 scopes over the same type set take no heap block (08_testing.md 7.1).
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            CONJURE_CHECK_NO_ALLOCATIONS(openAndClose(100));
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        CHECK(failures == 0);
        CHECK(fixture.runtime.stats().cachedQueries == 1);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - a cached query follows new archetypes and is dropped with the world") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        const ecs::entity first = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(first));
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        const std::array<u32, 2> both = {position[0], fixture.registry.id_of<test_velocity>().value};
        const std::array<u32, 2> swapped = {both[1], both[0]};
        const std::array<std::span<const u32>, 3> requests = {position, both, swapped};
        std::vector<i32> chunkCounts = {};
        std::array<void *, 2> bothColumns = {};
        std::array<void *, 2> swappedColumns = {};
        scope_checks checks = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            for (usize request = 0; request < requests.size(); ++request) {
                conjure_query_scope scope = {};
                const core::result<u32> opened = fixture.runtime.begin_query_scope(requests[request], scope);
                if (!checks.opened(opened)) {
                    return;
                }
                chunkCounts.push_back(scope.chunk_count);
                if (scope.chunk_count > 0 && request == 1) {
                    bothColumns = {scope.chunks[0].columns[0], scope.chunks[0].columns[1]};
                }
                if (scope.chunk_count > 0 && request == 2) {
                    swappedColumns = {scope.chunks[0].columns[0], scope.chunks[0].columns[1]};
                }
                fixture.runtime.end_query_scope(opened.value());
            }
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        checks.require_success();
        REQUIRE(chunkCounts.size() == 3);
        CHECK(chunkCounts[0] == 1);
        CHECK(chunkCounts[1] == 0);
        CHECK(chunkCounts[2] == 0);
        CHECK(fixture.runtime.stats().cachedQueries == 2);              // {position} and {position, velocity}

        // An archetype created after the first scope is picked up by the cached query; the columns keep
        // the order of the request even though both orders share one cached query.
        const ecs::entity second = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(second));
        CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(second));
        chunkCounts.clear();
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        REQUIRE(chunkCounts.size() == 3);
        CHECK(chunkCounts[0] == 2);
        CHECK(chunkCounts[1] == 1);
        CHECK(chunkCounts[2] == 1);
        CHECK(bothColumns[0] != nullptr);
        CHECK(bothColumns[0] == swappedColumns[1]);
        CHECK(bothColumns[1] == swappedColumns[0]);
        CHECK(fixture.runtime.stats().cachedQueries == 2);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // The cache belongs to the world: detaching drops it.
        fixture.runtime.attach_world(nullptr);
        CHECK(fixture.runtime.stats().cachedQueries == 0);
        fixture.runtime.attach_world(&fixture.world);
    }

    TEST_CASE("dod query - a scope's chunk views stay put while other scopes open and close around it") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        for (u32 index = 0; index < 50; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        }
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        bool viewsStable = false;
        scope_checks checks = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            conjure_query_scope outer = {};
            const core::result<u32> outerId = fixture.runtime.begin_query_scope(position, outer);
            if (!checks.opened(outerId) || !checks.one_chunk(outer)) {
                return;
            }
            const conjure_chunk_view *outerViews = outer.chunks;
            const void *outerColumn = outer.chunks[0].columns[0];

            // Nested scopes beyond the reserved count, then the outer one closed first (not LIFO).
            std::array<conjure_query_scope, script_runtime::QUERY_SCOPE_RESERVE + 2> inner = {};
            std::array<u32, script_runtime::QUERY_SCOPE_RESERVE + 2> innerIds = {};
            for (usize index = 0; index < inner.size(); ++index) {
                const core::result<u32> opened = fixture.runtime.begin_query_scope(position, inner[index]);
                if (!checks.opened(opened)) {
                    return;
                }
                innerIds[index] = opened.value();
            }
            fixture.runtime.end_query_scope(outerId.value());
            viewsStable = true;
            for (usize index = 0; index < inner.size(); ++index) {
                CAPTURE(index);
                if (!checks.one_chunk(inner[index])) {
                    return;
                }
                CHECK(inner[index].chunks[0].columns[0] == outerColumn);
                CHECK(inner[index].chunks[0].count == 50);
                viewsStable = viewsStable && inner[index].chunks != outerViews;
                fixture.runtime.end_query_scope(innerIds[index]);
            }
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        CHECK(viewsStable);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - review 4 a request with a repeated id shares the cached query of its set") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        for (u32 index = 0; index < 10; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        }
        const u32 positionId = fixture.registry.id_of<test_position>().value;
        const std::array<u32, 1> single = {positionId};
        const std::array<u32, 2> repeated = {positionId, positionId};
        std::array<i32, 2> chunkCounts = {};
        std::array<const void *, 2> repeatedColumns = {};
        const void *singleColumn = nullptr;
        scope_checks checks = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            conjure_query_scope scope = {};
            const core::result<u32> singleId = fixture.runtime.begin_query_scope(single, scope);
            if (!checks.opened(singleId) || !checks.one_chunk(scope)) {
                return;
            }
            chunkCounts[0] = scope.chunk_count;
            singleColumn = scope.chunks[0].columns[0];
            fixture.runtime.end_query_scope(singleId.value());

            const core::result<u32> repeatedId = fixture.runtime.begin_query_scope(repeated, scope);
            if (!checks.opened(repeatedId) || !checks.one_chunk(scope)) {
                return;
            }
            chunkCounts[1] = scope.chunk_count;
            repeatedColumns = {scope.chunks[0].columns[0], scope.chunks[0].columns[1]};
            fixture.runtime.end_query_scope(repeatedId.value());
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        CHECK(chunkCounts[0] == 1);
        CHECK(chunkCounts[1] == 1);
        // The columns follow the request, so both name the one position column ...
        CHECK(singleColumn != nullptr);
        CHECK(repeatedColumns[0] == singleColumn);
        CHECK(repeatedColumns[1] == singleColumn);
        // ... and {a, a} is the component set {a}: one cached query, not two.
        CHECK(fixture.runtime.stats().cachedQueries == 1);
        CHECK(fixture.runtime.cached_query_count() == 1);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - review 4 nested scopes closed outer-first reuse the spilled state without allocating") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        // More chunks than a state holds inline: 14,000 rows of {position} are 18 chunks of 819, plus the one
        // chunk of the {position, velocity} archetype, which is also the whole small scope.
        constexpr u32 POSITION_COUNT = 14000;
        constexpr u32 MOVING_COUNT = 10;
        for (u32 index = 0; index < POSITION_COUNT; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(fixture.create_entity()));
        }
        for (u32 index = 0; index < MOVING_COUNT; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
        }
        const std::array<u32, 1> large = {fixture.registry.id_of<test_position>().value};
        const std::array<u32, 2> small = {large[0], fixture.registry.id_of<test_velocity>().value};
        std::span<const u32> outerRequest = large;
        std::span<const u32> innerRequest = small;
        SUBCASE("the large scope is the outer one") {
        }
        SUBCASE("the large scope is the inner one") {
            outerRequest = small;
            innerRequest = large;
        }

        // Closing the outer scope first puts its state on the free list below the inner one's, so a last-in
        // first-out reuse would hand the inline-only state to the large scope on the next frame.
        u32 failures = 0;
        i32 largeChunks = 0;
        i32 smallChunks = 0;
        const auto nestClosedOuterFirst = [&]() {
            conjure_query_scope outer = {};
            conjure_query_scope inner = {};
            const core::result<u32> outerId = fixture.runtime.begin_query_scope(outerRequest, outer);
            const core::result<u32> innerId = fixture.runtime.begin_query_scope(innerRequest, inner);
            if (!outerId.has_value() || !innerId.has_value()) {
                ++failures;
                return;                                                 // force-closed at phase end
            }
            largeChunks = std::max(outer.chunk_count, inner.chunk_count);
            smallChunks = std::min(outer.chunk_count, inner.chunk_count);
            fixture.runtime.end_query_scope(outerId.value());
            fixture.runtime.end_query_scope(innerId.value());
        };

        // Warm-up: both states exist and the one that carried the large scope has spilled.
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            nestClosedOuterFirst();
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(failures == 0);
        CHECK(largeChunks > static_cast<i32>(script_runtime::QUERY_SCOPE_INLINE_CHUNKS));
        CHECK(smallChunks == 1);

        // Steady state: the large scope finds the spilled state again, whatever the close order was.
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            CONJURE_CHECK_NO_ALLOCATIONS(nestClosedOuterFirst());
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        CHECK(failures == 0);
        CHECK(fixture.runtime.stats().cachedQueries == 2);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep W3-CS-L1 a scope with an exclusion list visits only the entities without it") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 5, 3);
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        const std::array<u32, 1> velocity = {fixture.registry.id_of<test_velocity>().value};
        i32 allRows = -1;
        i32 rowsWithoutVelocity = -1;
        bool velocityColumnSeen = false;
        scope_checks checks = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            conjure_query_scope scope = {};
            const core::result<u32> all = fixture.runtime.begin_query_scope(position, scope);
            if (!checks.opened(all)) {
                return;
            }
            allRows = row_count(scope);
            fixture.runtime.end_query_scope(all.value());

            const core::result<u32> excluded = fixture.runtime.begin_query_scope(position, velocity, scope);
            if (!checks.opened(excluded)) {
                return;
            }
            rowsWithoutVelocity = row_count(scope);
            for (i32 chunk = 0; chunk < scope.chunk_count; ++chunk) {
                // Only the requested types are columns: the excluded one never is.
                velocityColumnSeen = velocityColumnSeen || scope.chunks[chunk].columns[1] != nullptr;
            }
            fixture.runtime.end_query_scope(excluded.value());
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        CHECK(allRows == 8);
        CHECK(rowsWithoutVelocity == 5);
        CHECK_FALSE(velocityColumnSeen);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - an exclusion list is part of the cached query's key") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 2, 2);
        CONJURE_REQUIRE_OK(fixture.world.add<test_flags>(fixture.create_entity()));
        const u32 positionId = fixture.registry.id_of<test_position>().value;
        const u32 velocityId = fixture.registry.id_of<test_velocity>().value;
        const u32 flagsId = fixture.registry.id_of<test_flags>().value;
        const std::array<u32, 1> position = {positionId};
        const std::array<u32, 1> velocity = {velocityId};
        const std::array<u32, 2> velocityTwice = {velocityId, velocityId};
        const std::array<u32, 2> velocityAndFlags = {velocityId, flagsId};
        const std::array<u32, 2> flagsAndVelocity = {flagsId, velocityId};
        std::vector<i32> rows = {};
        scope_checks checks = {};
        const auto open = [&](std::span<const u32> with, std::span<const u32> without) {
            conjure_query_scope scope = {};
            const core::result<u32> opened = fixture.runtime.begin_query_scope(with, without, scope);
            if (!checks.opened(opened)) {
                return;
            }
            rows.push_back(row_count(scope));
            fixture.runtime.end_query_scope(opened.value());
        };
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            open(position, {});
            open(position, velocity);
            open(position, velocityTwice);                      // the set {velocity}: the same query
            open(position, velocityAndFlags);
            open(position, flagsAndVelocity);                   // the same set in another order
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        REQUIRE(rows.size() == 5);
        CHECK(rows[0] == 4);
        CHECK(rows[1] == 2);
        CHECK(rows[2] == 2);
        CHECK(rows[3] == 2);
        CHECK(rows[4] == 2);
        // {position}, {position} without {velocity}, {position} without {velocity, flags}.
        CHECK(fixture.runtime.cached_query_count() == 3);
        CHECK(fixture.runtime.stats().cachedQueries == 3);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - begin_query_scope refuses a bad exclusion list and opens nothing") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 1, 1);
        const u32 positionId = fixture.registry.id_of<test_position>().value;
        const std::array<u32, 1> position = {positionId};
        std::vector<u32> without = {};
        SUBCASE("id 0 (an unresolved component)") {
            without = {0};
        }
        SUBCASE("an id past the component limit") {
            without = {static_cast<u32>(ecs::MAX_COMPONENTS)};
        }
        SUBCASE("an id nothing registered") {
            without = {static_cast<u32>(ecs::MAX_COMPONENTS) - 1};
        }
        SUBCASE("an id that is also required") {
            without = {positionId};
        }
        SUBCASE("nine ids") {
            without.assign(static_cast<usize>(QUERY_MAX_COMPONENTS) + 1, fixture.registry.id_of<test_velocity>().value);
        }
        std::optional<core::result<u32>> outcome = std::nullopt;
        conjure_query_scope scope = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            outcome = fixture.runtime.begin_query_scope(position, without, scope);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        REQUIRE(outcome.has_value());
        CONJURE_CHECK_ERROR(*outcome, core::error_code::INVALID_ARGUMENT);
        CHECK(scope.chunk_count == 0);
        CHECK(scope.chunks == nullptr);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(fixture.runtime.cached_query_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
    }

    TEST_CASE("dod query - query_begin passes the exclusion list through the native table") {
        log_capture logs = {};
        logs.allow_errors();
        scripting_fixture fixture = {};
        add_positions(fixture, 3, 2);
        conjure_native_api &api = fixture.runtime.native_api();
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        const std::array<u32, 1> velocity = {fixture.registry.id_of<test_velocity>().value};
        std::vector<i32> statuses = {};
        std::vector<i32> rows = {};
        const auto open = [&](const uint32_t *without, int32_t count) {
            conjure_query_scope scope = {};
            const i32 status = api.query_begin(position.data(), 1, without, count, &scope);
            statuses.push_back(status);
            rows.push_back(status == 0 ? row_count(scope) : -1);
            if (status == 0) {
                api.query_end(scope.scope_id);
            }
        };
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            open(nullptr, 0);                                   // no list: no pointer needed
            open(velocity.data(), 0);                           // an empty list with a pointer
            open(velocity.data(), 1);
            open(nullptr, 1);                                   // a list without a pointer
            open(velocity.data(), -1);
            open(position.data(), 1);                           // required and excluded
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        REQUIRE(statuses.size() == 6);
        CHECK(statuses[0] == 0);
        CHECK(rows[0] == 5);
        CHECK(statuses[1] == 0);
        CHECK(rows[1] == 5);
        CHECK(statuses[2] == 0);
        CHECK(rows[2] == 3);
        CHECK(statuses[3] == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(statuses[4] == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(statuses[5] == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(logs.contains(core::log_level::WARN, "both required and excluded"));
        CHECK(fixture.runtime.open_query_scope_count() == 0);
    }

    TEST_CASE("regression - F610 a read-only column is not stamped as changed") {
        // A scope that only reads a column must not make it look changed to the systems after the phase:
        // transform propagation would run its dense path every frame for a C# query that reads LocalTransform.
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 3, 3);
        const ecs::component_id positionId = fixture.registry.id_of<test_position>();
        const ecs::component_id velocityId = fixture.registry.id_of<test_velocity>();
        const std::array<u32, 2> both = {positionId.value, velocityId.value};
        const std::vector<u64> positionBefore = column_versions(fixture.world, positionId);
        const std::vector<u64> velocityBefore = column_versions(fixture.world, velocityId);
        REQUIRE(positionBefore.size() == 2);
        REQUIRE(velocityBefore.size() == 1);
        bool readOnlyColumnHandedOut = false;
        scope_checks checks = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            conjure_query_scope scope = {};
            // Bit 1 only: velocity is written, position is read.
            const core::result<u32> opened = fixture.runtime.begin_query_scope(both, {}, 0b10u, scope);
            if (!checks.opened(opened) || !checks.one_chunk(scope)) {
                return;
            }
            readOnlyColumnHandedOut = scope.chunks[0].columns[0] != nullptr;
            fixture.runtime.end_query_scope(opened.value());
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        CHECK(readOnlyColumnHandedOut);
        CHECK(column_versions(fixture.world, positionId) == positionBefore);
        const std::vector<u64> velocityAfter = column_versions(fixture.world, velocityId);
        REQUIRE(velocityAfter.size() == 1);
        CHECK(velocityAfter[0] > velocityBefore[0]);

        // The default scope still counts every column as written.
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            conjure_query_scope scope = {};
            const core::result<u32> opened = fixture.runtime.begin_query_scope(both, scope);
            if (!checks.opened(opened)) {
                return;
            }
            fixture.runtime.end_query_scope(opened.value());
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        const std::vector<u64> positionAfter = column_versions(fixture.world, positionId);
        REQUIRE(positionAfter.size() == 2);
        // Only the chunk the scope visited (position with velocity) is stamped.
        CHECK(std::max(positionAfter[0], positionAfter[1]) > std::max(positionBefore[0], positionBefore[1]));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - read-only and writable scopes over the same set cache separately") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 2, 2);
        const u32 positionId = fixture.registry.id_of<test_position>().value;
        const u32 velocityId = fixture.registry.id_of<test_velocity>().value;
        const std::array<u32, 1> position = {positionId};
        const std::array<u32, 2> positionTwice = {positionId, positionId};
        const std::array<u32, 2> both = {positionId, velocityId};
        const std::array<u32, 2> swapped = {velocityId, positionId};
        std::vector<i32> rows = {};
        scope_checks checks = {};
        const auto open = [&](std::span<const u32> with, u32 writeMask) {
            conjure_query_scope scope = {};
            const core::result<u32> opened = fixture.runtime.begin_query_scope(with, {}, writeMask, scope);
            if (!checks.opened(opened)) {
                return;
            }
            rows.push_back(row_count(scope));
            fixture.runtime.end_query_scope(opened.value());
        };
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            open(position, 0b1u);                               // {position} writing position
            open(position, 0b0u);                               // {position} reading it: another query
            open(position, 0b0u);                               // the same read-only query again
            open(positionTwice, 0b01u);                         // written by one request: the writing query
            open(both, 0b10u);                                  // {position, velocity} writing velocity
            open(swapped, 0b01u);                               // the same sets in another order
            open(both, 0b11u);                                  // writing both: another query
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        checks.require_success();
        CHECK(rows == std::vector<i32>{4, 4, 4, 4, 2, 2, 2});
        CHECK(fixture.runtime.cached_query_count() == 4);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - a read-only scope reopens without allocating after warm-up") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        constexpr u32 POSITION_COUNT = 2000;
        add_positions(fixture, POSITION_COUNT, POSITION_COUNT / 4);
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        u32 failures = 0;
        const auto openAndClose = [&](u32 repetitions) {
            for (u32 repetition = 0; repetition < repetitions; ++repetition) {
                conjure_query_scope scope = {};
                const core::result<u32> opened = fixture.runtime.begin_query_scope(position, {}, 0u, scope);
                if (!opened.has_value()) {
                    ++failures;
                    continue;
                }
                fixture.runtime.end_query_scope(opened.value());
            }
        };
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            openAndClose(1);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            CONJURE_CHECK_NO_ALLOCATIONS(openAndClose(100));
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        CHECK(failures == 0);
        CHECK(fixture.runtime.cached_query_count() == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("dod query - query_begin_access passes the write mask through the native table") {
        log_capture logs = {};
        logs.allow_errors();
        scripting_fixture fixture = {};
        add_positions(fixture, 3, 2);
        conjure_native_api &api = fixture.runtime.native_api();
        REQUIRE(api.query_begin_access != nullptr);
        const ecs::component_id positionId = fixture.registry.id_of<test_position>();
        const ecs::component_id velocityId = fixture.registry.id_of<test_velocity>();
        const std::array<u32, 2> both = {positionId.value, velocityId.value};
        const std::array<u32, 1> velocity = {velocityId.value};
        const std::array<u32, 1> position = {positionId.value};
        const std::vector<u64> positionBefore = column_versions(fixture.world, positionId);
        const std::vector<u64> velocityBefore = column_versions(fixture.world, velocityId);
        std::vector<i32> statuses = {};
        std::vector<i32> rows = {};
        const auto open = [&](
          const uint32_t *ids,
          int32_t count,
          uint32_t mask,
          const uint32_t *without,
          int32_t excluded
        ) {
            conjure_query_scope scope = {};
            const i32 status = api.query_begin_access(ids, count, mask, without, excluded, 0, &scope);
            statuses.push_back(status);
            rows.push_back(status == 0 ? row_count(scope) : -1);
            if (status == 0) {
                api.query_end(scope.scope_id);
            }
        };
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            open(both.data(), 2, 0b10u, nullptr, 0);            // velocity written, position read
            open(position.data(), 1, 0b0u, velocity.data(), 1); // read-only, without velocity
            open(both.data(), 2, 0b100u, nullptr, 0);           // a bit past the two ids
            open(nullptr, 1, 0b1u, nullptr, 0);                 // no ids
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        REQUIRE(statuses.size() == 4);
        CHECK(statuses[0] == 0);
        CHECK(rows[0] == 2);
        CHECK(statuses[1] == 0);
        CHECK(rows[1] == 3);
        CHECK(statuses[2] == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(statuses[3] == status_of(scripting_error::NOT_SUPPORTED));
        CHECK(logs.contains(core::log_level::WARN, "write mask"));
        CHECK(column_versions(fixture.world, positionId) == positionBefore);
        const std::vector<u64> velocityAfter = column_versions(fixture.world, velocityId);
        REQUIRE(velocityAfter.size() == 1);
        CHECK(velocityAfter[0] > velocityBefore[0]);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
    }

    TEST_CASE("dod query - begin_query_scope refuses a write mask bit past its component types") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        add_positions(fixture, 1, 1);
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        std::optional<core::result<u32>> outcome = std::nullopt;
        conjure_query_scope scope = {};
        fixture.null_host().set_phase_hook([&](script_phase, f32) {
            outcome = fixture.runtime.begin_query_scope(position, {}, 0b11u, scope);
        });
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        fixture.null_host().set_phase_hook({});
        REQUIRE(outcome.has_value());
        CONJURE_CHECK_ERROR(*outcome, core::error_code::INVALID_ARGUMENT);
        CHECK(scope.chunk_count == 0);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(fixture.runtime.cached_query_count() == 0);
        CHECK_FALSE(fixture.world.is_locked());
    }

    TEST_CASE(
      "dod query - ComponentQuery.Begin with a QueryExclude skips the excluded entities [dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        for (u32 index = 0; index < 6; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            if (index < 2) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
            }
        }
        const script_entry_id probe = fixture.add_script(fixture.create_entity(), EXCLUDE_VELOCITY_PROBE);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "AllRows") == 6);
        CHECK(fixture.field_i64(probe, "RowsWithoutVelocity") == 4);
        CHECK(fixture.field_i64(probe, "TwoColumnRowsWithoutVelocity") == 4);
        CHECK(fixture.field_i64(probe, "FullListCount") == 8);
        CHECK(fixture.field_i64(probe, "FullListRows") == 4);
        CHECK(fixture.field_string(probe, "OverlapThrows") == "ArgumentException");
        CHECK(fixture.field_string(probe, "NinthThrows") == "ArgumentException");
        // The pointer form: the same exclusion, and its own checks made before native is called.
        CHECK(fixture.field_i64(probe, "PointerRows") == 4);
        CHECK(fixture.field_string(probe, "PointerNinthThrows") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "PointerNegativeThrows") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "PointerNullThrows") == "ArgumentNullException");
        CHECK(fixture.field_string(probe, "PointerOverlapThrows") == "ArgumentException");
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "dod query - QueryExclude.Inactive skips disabled and inactive entities [dotnet]" * doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.registry.register_component<test_disabled_tag>());
        CONJURE_REQUIRE_OK(fixture.registry.register_component<test_inactive_tag>());
        for (u32 index = 0; index < 5; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            if (index == 0) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_disabled_tag>(entity));
            }
            if (index == 1) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_inactive_tag>(entity));
            }
            if (index == 2) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_disabled_tag>(entity));
                CONJURE_REQUIRE_OK(fixture.world.add<test_inactive_tag>(entity));
            }
        }
        const script_entry_id probe = fixture.add_script(fixture.create_entity(), EXCLUDE_INACTIVE_PROBE);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "AllRows") == 5);
        CHECK(fixture.field_i64(probe, "ActiveRows") == 2);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - switched rows have a separate cache entry and keep exclusions [dotnet]" *
      doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.registry.register_component<test_disabled_tag>());
        CONJURE_REQUIRE_OK(fixture.registry.register_component<test_inactive_tag>());
        const auto score = fixture.registry.find(core::string_id("Conjure.TestScripts.Score"));
        REQUIRE(score.is_valid());
        for (u32 i = 0; i < 4; ++i) {
            const auto entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            if (i < 3) {
                CONJURE_REQUIRE_OK(fixture.world.add_raw(entity, score));
                CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(entity, score, i == 0));
            }
            if (i == 2) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_inactive_tag>(entity));
            }
        }
        const auto probe = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.SwitchQueryProbe");
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "Ordinary") == 1);
        CHECK(fixture.field_i64(probe, "Together") == 3);
        CHECK(fixture.field_i64(probe, "Active") == 2);
        CHECK(fixture.field_i64(probe, "Kept") == 3);
        CHECK(fixture.field_i64(probe, "Full") == 3);
        CHECK(fixture.field_i64(probe, "Missing") == 1);
        CHECK(fixture.field_i64(probe, "ReadOnly") == 1);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - script switches preserve data and wait for the outer scope [dotnet]" *
      doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        const auto entity = fixture.create_entity();
        CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
        const auto probe = fixture.add_script(entity, "Conjure.TestScripts.ComponentSwitchProbe");
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "FalseReads") == 1);
        CHECK(fixture.field_string(probe, "Dead") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "Absent") == "InvalidOperationException");
        CHECK(fixture.field_string(probe, "Fixed") == "InvalidOperationException");
        CHECK(fixture.field_string(probe, "Unknown") == "InvalidOperationException");
        CHECK(fixture.field_string(probe, "ReservedMissing") == "InvalidOperationException");
        CHECK(fixture.field_i64(probe, "Deferred") == 1);
        CHECK(fixture.field_i64(probe, "Off") == 1);
        CHECK(fixture.field_i64(probe, "Added") == 1);
        CHECK(fixture.field_i64(probe, "Restored") == 3);
        const auto score = score_of(fixture, entity);
        REQUIRE(score.has_value());
        CHECK(score->value == 73);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - a live script switch reads immediately and a freed instance stays dead [dotnet]" *
      doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        const auto entity = fixture.create_entity();
        const auto first = fixture.add_script(entity, "Conjure.TestScripts.SwitchOnCreate");
        CHECK(fixture.field_i64(first, "ReadBack") == 1);
        const auto probe = fixture.add_script(entity, "Conjure.TestScripts.SwitchObserver");
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "Before") == 1);
        CHECK(fixture.field_i64(probe, "Immediate") == 1);
        CHECK(fixture.field_i64(first, "Updates") == 0);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(first, "Updates") == 1);
        fixture.runtime.remove_script(entity, first);
        fixture.runtime.flush_pending();
        // A reused slot must not let a stale managed reference touch the replacement.
        const auto next = fixture.add_script(entity, "Conjure.TestScripts.SwitchOnCreate");
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        // The observer moved into the removed script's place in the entity's list.
        const script_entry_id moved{probe.setHandle, static_cast<u8>(probe.entryIndex - 1)};
        CHECK(fixture.field_i64(moved, "DeadRead") == 1);
        CHECK(fixture.field_string(moved, "DeadWrite") == "InvalidOperationException");
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(next, "Updates") == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - an existing Enabled field keeps its saved value [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto probe = fixture.add_script(
          fixture.create_entity(), "Conjure.TestScripts.OwnEnabledField", R"({"Enabled":42})"
        );
        CHECK(fixture.field_i64(probe, "Enabled") == 42);
        CHECK(fixture.field_i64(probe, "ReadBack") == 42);
    }

    TEST_CASE("regression - F257 a managed layout change at a non-quiescent point leaves the instances alone") {
        // component_register_managed meeting a changed layout empties the type before redefining it. At a
        // non-quiescent point it refuses first, so the live instances keep the component and their bytes
        // instead of losing them to a redefinition refused after remove_from_all.
        log_capture logs = {};
        scripting_fixture fixture = {};
        const conjure_native_api &api = fixture.runtime.native_api();
        const std::string name = "Game.Reloaded";
        const std::string schemaV1 = managed_schema(R"({"name":"value","type":"i32","offset":0})");
        const conjure_managed_component_desc first = managed_component(name, schemaV1, 4, 4);
        const u32 id = api.component_register_managed(&first);
        REQUIRE(id != 0);
        const ecs::component_id componentId{static_cast<u16>(id)};
        const ecs::entity entity = fixture.create_entity();
        const i32 value = 42;
        CONJURE_REQUIRE_OK(fixture.world.add_raw(entity, componentId, std::as_bytes(std::span<const i32>(&value, 1))));
        const std::string schemaV2 = managed_schema(
          R"({"name":"value","type":"i32","offset":0},{"name":"extra","type":"f32","offset":4})"
        );
        const conjure_managed_component_desc second = managed_component(name, schemaV2, 8, 4);
        const auto check_untouched = [&]() {
            CHECK(logs.contains(core::log_level::WARN, "non-quiescent point"));
            CHECK(fixture.registry.info(componentId).size == 4);
            const i32 &stored = CONJURE_REQUIRE_NOT_NULL(
              static_cast<const i32 *>(std::as_const(fixture.world).get_raw(entity, componentId))
            );
            CHECK(stored == 42);
        };

        SUBCASE("a world locked for iteration") {
            {
                const ecs::iteration_scope scope = fixture.world.lock_iteration();
                CHECK(api.component_register_managed(&second) == 0);
            }
            check_untouched();
        }
        SUBCASE("a reader open on another thread") {
            std::atomic<bool> opened = false;
            core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token stop) {
                const ecs::registry_read_scope reading(fixture.registry);
                opened.store(true, std::memory_order_release);
                while (!stop.stop_requested()) {
                    std::this_thread::yield();
                }
            });
            while (!opened.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            CHECK(api.component_register_managed(&second) == 0);
            reader.request_stop();
            reader.join();
            check_untouched();
        }

        // Quiescent again, the reload goes through: same id, the new layout, the value kept and the new field 0.
        CHECK(api.component_register_managed(&second) == id);
        CHECK(fixture.registry.info(componentId).size == 8);
        const void *raw = std::as_const(fixture.world).get_raw(entity, componentId);
        REQUIRE(raw != nullptr);
        i32 kept = 0;
        f32 extra = -1.0f;
        std::memcpy(&kept, raw, sizeof(kept));
        std::memcpy(&extra, static_cast<const std::byte *>(raw) + 4, sizeof(extra));
        CHECK(kept == 42);
        CHECK(extra == 0.0f);
    }

    TEST_CASE("regression - #424 a reload keeps the values of a changed [EcsComponent] [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        bool playMode = false;
        SUBCASE("while editing") {}
        SUBCASE("while playing") {
            playMode = true;
        }
        dotnet_fixture fixture("v1", playMode);
        const ecs::component_id carried = fixture.registry.find(core::string_id("Conjure.TestScripts.Carried"));
        REQUIRE(carried.is_valid());
        struct carried_v1 {
            i32 health = 0;
            f32 speed = 0.0f;
            ecs::entity target = {};
        };
        const std::array<ecs::entity, 2> holders = {fixture.create_entity(), fixture.create_entity()};
        for (usize index = 0; index < holders.size(); ++index) {
            const carried_v1 value = {static_cast<i32>(index) + 5, 1.5f, holders[1 - index]};
            CONJURE_REQUIRE_OK(
              fixture.world.add_raw(holders[index], carried, std::as_bytes(std::span<const carried_v1>(&value, 1)))
            );
        }

        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        const core::reflect::type_info &type =
          CONJURE_REQUIRE_NOT_NULL(fixture.registry.info(carried).reflection);
        REQUIRE(type.fields.size() == 3);
        CHECK(type.fields[0].name == "armour");
        CHECK(type.fields[1].name == "target");
        CHECK(type.fields[2].name == "health");
        for (usize index = 0; index < holders.size(); ++index) {
            CAPTURE(index);
            const auto *raw =
              static_cast<const std::byte *>(std::as_const(fixture.world).get_raw(holders[index], carried));
            REQUIRE(raw != nullptr);
            ecs::entity target = {};
            i32 health = 0;
            std::memcpy(&target, raw + type.fields[1].offset, sizeof(target));
            std::memcpy(&health, raw + type.fields[2].offset, sizeof(health));
            CHECK(raw[type.fields[0].offset] == std::byte{0});
            CHECK(target == holders[1 - index]);
            CHECK(health == static_cast<i32>(index) + 5);
        }
        CHECK(logs.contains(
          core::log_level::WARN,
          "'Conjure.TestScripts.Carried' no longer has 'speed' with the same type: 2 object(s) lost the value"
        ));
    }

    TEST_CASE("regression - code sweep A14-3 a managed layout change inside a held module reload is redefined") {
        // A FULL module reload reloads the game assembly while the application holds the registry on this
        // thread (application::run_frame). A second hold is refused even on the holding thread, so the changed
        // layout used to be refused as non-quiescent; the outer hold covers the redefinition now.
        log_capture logs = {};
        scripting_fixture fixture = {};
        const conjure_native_api &api = fixture.runtime.native_api();
        const std::string name = "Game.HeldReload";
        const std::string schemaV1 = managed_schema(R"({"name":"value","type":"i32","offset":0})");
        const conjure_managed_component_desc first = managed_component(name, schemaV1, 4, 4);
        const u32 id = api.component_register_managed(&first);
        REQUIRE(id != 0);
        const ecs::component_id componentId{static_cast<u16>(id)};
        const ecs::entity entity = fixture.create_entity();
        const i32 value = 42;
        CONJURE_REQUIRE_OK(fixture.world.add_raw(entity, componentId, std::as_bytes(std::span<const i32>(&value, 1))));
        const std::string schemaV2 = managed_schema(
          R"({"name":"value","type":"i32","offset":0},{"name":"extra","type":"f32","offset":4})"
        );
        const conjure_managed_component_desc second = managed_component(name, schemaV2, 8, 4);

        core::result<ecs::registry_redefinition_scope> held = fixture.registry.hold_for_redefinition();
        CONJURE_REQUIRE_OK(held);
        CHECK(api.component_register_managed(&second) == id);
        CHECK(fixture.registry.info(componentId).size == 8);
        CHECK(fixture.world.has_raw(entity, componentId));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "non-quiescent point"));
        // The outer hold is still the caller's until it releases it.
        CHECK(fixture.registry.holds_redefinition());
        held.value().release();
        CHECK_FALSE(fixture.registry.holds_redefinition());
    }

    TEST_CASE("dod query - PositionWriter frames allocate nothing after warm-up [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        dotnet_fixture fixture = {};
        constexpr u32 POSITION_COUNT = 2000;
        for (u32 index = 0; index < POSITION_COUNT; ++index) {
            const ecs::entity entity = fixture.create_entity();
            CONJURE_REQUIRE_OK(fixture.world.add<test_position>(entity));
            if (index % 4 == 0) {
                CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
            }
        }
        const script_entry_id writer = fixture.add_script(fixture.create_entity(), POSITION_WRITER);

        // The update phase is what scripting.update_10k_dod measures: frames 3..10 are the steady state.
        constexpr u32 FRAME_COUNT = 10;
        std::array<u64, FRAME_COUNT> allocations = {};
        for (u32 frame = 0; frame < FRAME_COUNT; ++frame) {
            allocation_scope scope = {};
            fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
            allocations[frame] = scope.allocation_count();
        }
        for (u32 frame = 2; frame < FRAME_COUNT; ++frame) {
            CAPTURE(frame);
            CHECK(allocations[frame] == 0);
        }
        CHECK(fixture.field_i64(writer, "Rows") == static_cast<i64>(POSITION_COUNT) * FRAME_COUNT);
        CHECK(fixture.runtime.stats().cachedQueries == 1);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("dod query - begin_query_scope rejects bad requests natively [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        conjure_query_scope scope = {};
        const std::array<u32, 1> position = {fixture.registry.id_of<test_position>().value};
        CONJURE_CHECK_ERROR(fixture.runtime.begin_query_scope(position, scope), scripting_error::NOT_IN_PHASE);
        const std::array<u32, 9> tooMany = {};
        CONJURE_CHECK_ERROR(fixture.runtime.begin_query_scope(tooMany, scope), scripting_error::NOT_IN_PHASE);
        CHECK(scope.chunk_count == 0);
        CHECK(fixture.runtime.open_query_scope_count() == 0);
        fixture.runtime.end_query_scope(12345);                       // unknown scopes are ignored
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F676 a facade's Exists is false when its component type is not registered "
      "[dotnet]" *
      doctest::timeout(60)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        // The fixture's registry never registers the audio or physics components, as in a build without those
        // subsystems: ComponentType<T>.Id resolves to 0 (one WARN per name), so Exists answers false instead of
        // throwing, while Entity.HasComponent<T> keeps throwing so a drifted mirror stays loud.
        dotnet_fixture fixture = {};
        const script_entry_id probe = fixture.add_script(fixture.create_entity(), FACADE_EXISTS_PROBE);
        fixture.runtime.run_phase(script_phase::UPDATE, 0.1f);
        CHECK(fixture.field_i64(probe, "AudioSourceExists") == 0);
        CHECK(fixture.field_i64(probe, "RigidbodyExists") == 0);
        CHECK(fixture.field_i64(probe, "CharacterControllerExists") == 0);
        CHECK(fixture.field_string(probe, "HasComponentThrows") == "InvalidOperationException");
        CHECK(logs.contains(core::log_level::WARN, "component_lookup_type: no component named"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
