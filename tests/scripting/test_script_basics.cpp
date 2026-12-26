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
}
