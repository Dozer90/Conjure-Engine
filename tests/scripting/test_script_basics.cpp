#include "conjure/testing/doctest.h"

#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/scripting/script_runtime.h"

#include <string_view>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    constexpr std::string_view RNG_PROBE = "Conjure.TestScripts.RngProbe";
    // The high 24 bits of consecutive PCG32 results with seed 42 and sequence 54.
    constexpr i64 FIRST_PAIR = 0xA15C027B47F4;
    constexpr i64 NEXT_PAIR = 0xBA1D3383D2F2;
}

TEST_SUITE("scripting/script_basics") {

    TEST_CASE("Rng - public calls share one repeatable stream across reload [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const script_entry_id id = fixture.add_script(fixture.create_entity(), RNG_PROBE);
        CHECK(fixture.field_i64(id, "First") == FIRST_PAIR);
        CHECK(fixture.field_i64(id, "Samples") == 256);
        CHECK(fixture.field_i64(id, "Picked") == 4);
        CHECK(fixture.field_i64(id, "RejectedShortRemainder") == -1172491473);
        CHECK(fixture.field_string(id, "Shuffled") == "2,3,1,4");
        CHECK(
          fixture.field_string(id, "Errors")
          == "ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentException"
        );
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(fixture.field_i64(id, "Reloaded") == NEXT_PAIR);
    }

    TEST_CASE("Rng - Play starts fresh even with no remaining instances [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const ecs::entity first = fixture.create_entity();
        const script_entry_id id = fixture.add_script(first, RNG_PROBE);
        const i64 initial = fixture.field_i64(id, "Before");
        fixture.runtime.request_entity_destroy(first);
        fixture.runtime.flush_pending();
        const ecs::entity second = fixture.create_entity();
        const script_entry_id other = fixture.add_script(second, RNG_PROBE);
        CHECK(fixture.field_i64(other, "Before") == NEXT_PAIR);
        fixture.runtime.request_entity_destroy(second);
        fixture.runtime.flush_pending();
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id fresh = fixture.add_script(fixture.create_entity(), RNG_PROBE);
        CHECK(fixture.field_i64(fresh, "Before") != NEXT_PAIR);
        CHECK(fixture.field_i64(fresh, "Before") != initial);
        CHECK(fixture.field_i64(fresh, "First") == FIRST_PAIR);
    }

    TEST_CASE("Timer - the two clocks, order, cancellation and repeating remainder [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.TimerProbe");
        CHECK(
          fixture.field_string(id, "Errors") ==
          "ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentNullException"
        );
        fixture.runtime.frame_block().unscaled_delta_time = 0.25f;
        fixture.run_frame(0.25f);
        CHECK(fixture.field_string(id, "Trace") == "SAU");
        CHECK(fixture.field_i64(id, "Running") == 1);
        fixture.run_frame(0.0f);
        CHECK(fixture.field_string(id, "Trace") == "SAUU");
        CHECK(fixture.field_i64(id, "Real") == 1);
        CHECK(fixture.field_i64(id, "Repeats") == 0);
        fixture.run_frame(1.0f);
        CHECK(fixture.field_string(id, "Trace") == "SAUUBU");
        CHECK(fixture.field_i64(id, "Repeats") == 1);
        fixture.run_frame(0.25f);
        CHECK(fixture.field_i64(id, "Repeats") == 2);
        CHECK(fixture.field_i64(id, "Running") == 0);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_i64(id, "Repeats") == 2);
    }

    TEST_CASE("Timer - sleeping owners freeze and a destroyed owner drops its call [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        use_test_activity_tags(fixture.registry, fixture.runtime);
        const auto entity = fixture.create_entity();
        const auto id = fixture.add_script(entity, "Conjure.TestScripts.DelayedProbe");
        fixture.run_frame(0.25f);
        CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
        fixture.run_frame(1.0f);
        CHECK(fixture.field_i64(id, "Calls") == 0);
        CONJURE_REQUIRE_OK(fixture.world.remove<test_velocity>(entity));
        fixture.run_frame(0.25f);
        CHECK(fixture.field_i64(id, "Calls") == 1);
        fixture.run_frame(1.0f);
        CHECK(fixture.field_i64(id, "Calls") == 1);
        const auto other = fixture.create_entity();
        (void) fixture.add_script(other, "Conjure.TestScripts.TimerProbe", R"({"Fault":true})");
        fixture.runtime.request_entity_destroy(other);
        fixture.runtime.flush_pending();
        const log_capture logs = {};
        fixture.run_frame(1.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("Timer - reload ends timers once and Play starts again without them [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.TimerProbe");
        fixture.run_frame(0.125f);
        const auto bad = test_scripts_assembly("v1").parent_path() / "Missing.dll";
        CHECK_FALSE(fixture.runtime.reload_game_assembly(bad).has_value());
        fixture.run_frame(0.125f);
        CHECK(fixture.field_string(id, "Trace") == "SAUBU");
        const log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(logs.contains(core::log_level::WARN, "2 timers ended"));
        CHECK(logs.contains(core::log_level::WARN, "OnReload"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_string(id, "Trace") == "SAUBURU");
        CHECK(fixture.field_i64(id, "Repeats") == 0);
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.runtime.set_mode(script_mode::PLAY);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_i64(id, "Repeats") == 1);
    }

    TEST_CASE("Timer - Guard disables only timer callbacks after three faults [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        const auto id = fixture.add_script(
          fixture.create_entity(), "Conjure.TestScripts.TimerProbe", R"({"Fault":true})"
        );
        for (int frame = 0; frame < 4; ++frame) {
            fixture.run_frame(0.25f);
        }
        CHECK(fixture.field_i64(id, "Throws") == 3);
        CHECK(fixture.field_i64(id, "Updates") == 4);
        CHECK(fixture.field_i64(id, "Running") == 0);
        CHECK(logs.count(core::log_level::ERR) == 3);
        CHECK(logs.contains(core::log_level::ERR, "timer fault"));
        CHECK(logs.count(core::log_level::FATAL) == 0);
        CHECK(logs.contains(core::log_level::WARN, "Timer disabled after 3"));
        CHECK(callback_bit(script_callback::TIMER) == 0x4000);
    }
}
