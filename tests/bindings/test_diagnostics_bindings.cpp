#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/core/platform_detect.h"
#include "conjure/engine/diagnostics/check_registry.h"
#include "conjure/engine/frame_stats.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/debug_draw.h"
#endif

#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

// diagnostics_* (docs/design/15_bindings.md 10, B14): checks land in the registry with the frame index, the
// last-error protocol, debug drawing with and without a drawer (text included, wave 3 GAP-CSHARP 2.5), the frame
// stats block and the counters.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

TEST_SUITE("bindings/diagnostics_bindings") {

    TEST_CASE("diagnostics - check reports into the registry with the frame") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        fixture.time.frameIndex = 42;
        const utf8_argument name = utf8("gravity.applied");
        const utf8_argument detail = utf8("fell 4.9 m");
        CHECK(api.diagnostics_check(name.data, name.length, 1, detail.data, detail.length) == 0);
        CHECK(api.diagnostics_check(name.data, name.length, 0, nullptr, 0) == 0);
        const std::vector<engine::diagnostics::check_record> records = fixture.checks.records();
        REQUIRE(records.size() == 2);
        CHECK(records[0].name == "gravity.applied");
        CHECK(records[0].passed);
        CHECK(records[0].detail == "fell 4.9 m");
        CHECK(records[0].frame == 42);
        CHECK_FALSE(records[1].passed);
        CHECK(records[1].detail.empty());
        CHECK_FALSE(fixture.checks.all_passed());
        CHECK(api.diagnostics_check(nullptr, 0, 1, nullptr, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.diagnostics_check(nullptr, 4, 1, nullptr, 0) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(
          api.diagnostics_check(name.data, name.length, 1, nullptr, 2) == to_status(bindings_error::INVALID_ARGUMENT)
        );
        fixture.context.checks = nullptr;
        fixture.fill();
        CHECK(api.diagnostics_check(name.data, name.length, 1, nullptr, 0) == to_status(bindings_error::NOT_SUPPORTED));
    }

    TEST_CASE("diagnostics - last_error reports the code and the message") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        conjure_transform local = {};
        REQUIRE(api.transform_get_local(999, &local) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        int32_t status = 0;
        std::array<char, 64> buffer = {};
        const int32_t needed = api.diagnostics_last_error(&status, buffer.data(), 64);
        CHECK(status == to_status(bindings_error::ENTITY_NOT_ALIVE));
        REQUIRE(needed > 0);
        CHECK(std::string_view(buffer.data(), static_cast<usize>(needed)) == "transform_get_local");
        // Reading clears nothing and tolerates a missing status pointer and a short buffer.
        CHECK(api.diagnostics_last_error(nullptr, buffer.data(), 4) == needed);
        CHECK(api.diagnostics_last_error(&status, nullptr, 0) == needed);
        CHECK(status == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.diagnostics_last_error(&status, buffer.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
        clear_last_error();
        CHECK(api.diagnostics_last_error(&status, buffer.data(), 64) == 0);
        CHECK(status == 0);
    }

    TEST_CASE("diagnostics - drawing without a drawer is a silent success") {
        log_capture logs = {};
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const conjure_vec3 a = {0.0f, 0.0f, 0.0f};
        const conjure_vec3 b = {1.0f, 0.0f, 0.0f};
        const conjure_quat_xyzw identity = {0.0f, 0.0f, 0.0f, 1.0f};
        const utf8_argument text = utf8("hello");
        CHECK(api.diagnostics_draw_line(&a, &b, 0xFF0000FFu, 0.0f) == 0);
        CHECK(api.diagnostics_draw_box(&a, &b, &identity, 0xFF0000FFu, 1.0f) == 0);
        CHECK(api.diagnostics_draw_box(&a, &b, nullptr, 0xFF0000FFu, 1.0f) == 0);
        CHECK(api.diagnostics_draw_sphere(&a, 0.5f, 0xFF0000FFu, 0.0f) == 0);
        CHECK(api.diagnostics_draw_text(&a, text.data, text.length, 0xFFFFFFFFu, 0.0f) == 0);
        CHECK(api.diagnostics_draw_line(nullptr, &b, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.diagnostics_draw_line(&a, &b, 0, -1.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.diagnostics_draw_box(&a, nullptr, &identity, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.diagnostics_draw_sphere(nullptr, 0.5f, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.diagnostics_draw_sphere(&a, -0.5f, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(
          api.diagnostics_draw_text(nullptr, text.data, text.length, 0, 0.0f)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(api.diagnostics_draw_text(&a, nullptr, 3, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::diagnostics_draw_line) == 3);
#endif
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - #367 drawing names bad arguments even without a drawer") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const float infinite = std::numeric_limits<float>::infinity();
        const float invalid = std::numeric_limits<float>::quiet_NaN();
        const conjure_vec3 point = {1.0f, 2.0f, 3.0f};
        const conjure_vec3 badStart = {invalid, 0.0f, 0.0f};
        const conjure_vec3 badEnd = {0.0f, -infinite, 0.0f};
        const conjure_vec3 badCenter = {0.0f, 0.0f, infinite};
        const int32_t refused = to_status(bindings_error::INVALID_ARGUMENT);
        CHECK(api.diagnostics_draw_line(&badStart, &point, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_line: a ("));
        CHECK(last_error_message().ends_with("must be finite"));
        CHECK(api.diagnostics_draw_line(&point, &badEnd, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_line: b ("));
        CHECK(api.diagnostics_draw_line(&point, &point, 0, infinite) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_line: seconds "));
        CHECK(api.diagnostics_draw_box(&badCenter, &point, nullptr, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_box: center ("));
        CHECK(api.diagnostics_draw_box(&point, &badStart, nullptr, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_box: halfExtents ("));
        const std::array<conjure_quat_xyzw, 4> unusable = {{
          {}, {0.0f, 0.0f, 0.0f, 1.0e-7f}, {0.0f, invalid, 0.0f, 1.0f}, {infinite, 0.0f, 0.0f, 1.0f}
        }};
        for (const conjure_quat_xyzw &rotation : unusable) {
            CHECK(api.diagnostics_draw_box(&point, &point, &rotation, 0, 0.0f) == refused);
            CHECK(last_error_message().starts_with("diagnostics_draw_box: rotation ("));
            CHECK(last_error_message().ends_with("is not a rotation"));
        }
        CHECK(api.diagnostics_draw_sphere(&badCenter, 1.0f, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_sphere: center ("));
        CHECK(api.diagnostics_draw_sphere(&point, invalid, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_sphere: radius "));
        CHECK(api.diagnostics_draw_text(&badStart, "X", 1, 0, 0.0f) == refused);
        CHECK(last_error_message().starts_with("diagnostics_draw_text: position ("));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - #367 draw_box normalises the rotation before computing corners") {
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 center = {};
        const conjure_vec3 half = {1.0f, 2.0f, 3.0f};
        const conjure_quat_xyzw zero = {};
        const conjure_quat_xyzw quarterTurn = {0.0f, 0.0f, 2.0f, 2.0f};
        const int32_t refused = to_status(bindings_error::INVALID_ARGUMENT);
        CHECK(api.diagnostics_draw_box(&center, &half, &zero, 0, 1.0f) == refused);
        CHECK(drawer.timed_entry_count() == 0);
        REQUIRE(api.diagnostics_draw_box(&center, &half, &quarterTurn, 0xFFFFFFFFu, 0.0f) == 0);
        renderer::debug_draw_buffer frame = {};
        drawer.append_to(frame);
        REQUIRE(frame.depth_tested().size() == 24);
        // The first edge runs along +X before the quarter turn about +Z.
        CONJURE_CHECK_APPROX(frame.depth_tested()[0].position, math::vec3(2.0f, -1.0f, -3.0f));
        CONJURE_CHECK_APPROX(frame.depth_tested()[1].position, math::vec3(2.0f, 1.0f, -3.0f));
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }

    TEST_CASE("regression - #367 10k valid lines allocate nothing and a bad line adds no vertices") {
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 start = {};
        const conjure_vec3 end = {1.0f, 0.0f, 0.0f};
        const auto drawLines = [&]() {
            for (u32 index = 0; index < 10000; ++index) {
                if (api.diagnostics_draw_line(&start, &end, 0xFFFFFFFFu, 0.0f) != 0) {
                    return false;
                }
            }
            return true;
        };
        REQUIRE(drawLines());
        drawer.clear();
        bool drawn = false;
        u64 allocations = 0;
        {
            const allocation_scope scope = {};
            drawn = drawLines();
            allocations = scope.allocation_count();
        }
        CHECK(drawn);
        CHECK(allocations == 0);
        const conjure_vec3 bad = {std::numeric_limits<float>::infinity(), 0.0f, 0.0f};
        CHECK(api.diagnostics_draw_line(&start, &bad, 0, 0.0f) == to_status(bindings_error::INVALID_ARGUMENT));
        renderer::debug_draw_buffer frame = {};
        drawer.append_to(frame);
        CHECK(frame.depth_tested().size() == 20000);
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }

    TEST_CASE("diagnostics - drawing with a drawer appends the expected vertex counts") {
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 a = {0.0f, 0.0f, 0.0f};
        const conjure_vec3 b = {1.0f, 0.0f, 0.0f};
        const conjure_vec3 half = {0.5f, 0.5f, 0.5f};
        const conjure_quat_xyzw identity = {0.0f, 0.0f, 0.0f, 1.0f};
        CHECK(api.diagnostics_draw_line(&a, &b, 0xFF0000FFu, 0.0f) == 0);
        renderer::debug_draw_buffer frame = {};
        drawer.append_to(frame);
        CHECK(frame.depth_tested().size() == 2);
        CHECK(frame.depth_tested()[1].position == math::vec3(1.0f, 0.0f, 0.0f));
        CHECK(frame.depth_tested()[0].colour == renderer::pack_debug_colour(math::vec4(1.0f, 0.0f, 0.0f, 1.0f)));

        frame.clear();
        CHECK(api.diagnostics_draw_box(&a, &half, &identity, 0x00FF00FFu, 0.0f) == 0);
        drawer.append_to(frame);
        CHECK(frame.depth_tested().size() == 24);

        frame.clear();
        CHECK(api.diagnostics_draw_sphere(&a, 1.0f, 0x0000FFFFu, 2.0f) == 0);     // timed: alive for 2 s
        drawer.append_to(frame);
        CHECK(frame.depth_tested().size() == 144);                               // three circles of 24 lines
        CHECK(drawer.timed_entry_count() == 1);
        drawer.tick(3.0f);
        CHECK(drawer.timed_entry_count() == 0);
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }

    TEST_CASE("diagnostics - consecutive draw_box calls each submit twelve edges") {
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 first = {0.0f, 0.0f, 0.0f};
        const conjure_vec3 second = {5.0f, 0.0f, 0.0f};
        const conjure_vec3 half = {0.5f, 0.5f, 0.5f};
        // The entry reuses one scratch buffer: each call must start from an empty one.
        CHECK(api.diagnostics_draw_box(&first, &half, nullptr, 0x00FF00FFu, 0.0f) == 0);
        CHECK(api.diagnostics_draw_box(&second, &half, nullptr, 0x00FF00FFu, 0.0f) == 0);
        renderer::debug_draw_buffer frame = {};
        drawer.append_to(frame);
        REQUIRE(frame.depth_tested().size() == 48);
        CHECK(frame.depth_tested()[24].position.x == doctest::Approx(4.5f));

        // Once the scratch and the drawer's frame list have grown, an immediate box allocates nothing.
        frame.clear();
        int32_t drawn = -1;
        u64 allocations = 0;
        {
            const allocation_scope scope = {};
            drawn = api.diagnostics_draw_box(&first, &half, nullptr, 0x00FF00FFu, 0.0f);
            allocations = scope.allocation_count();
        }
        CHECK(drawn == 0);
        CHECK(allocations == 0);
        drawer.append_to(frame);
        CHECK(frame.depth_tested().size() == 24);

        // Timed boxes are copied out of the scratch: each entry keeps its own twelve edges.
        frame.clear();
        CHECK(api.diagnostics_draw_box(&first, &half, nullptr, 0x00FF00FFu, 2.0f) == 0);
        CHECK(api.diagnostics_draw_box(&second, &half, nullptr, 0x00FF00FFu, 2.0f) == 0);
        CHECK(drawer.timed_entry_count() == 2);
        drawer.append_to(frame);
        REQUIRE(frame.depth_tested().size() == 48);
        CHECK(frame.depth_tested()[0].position.x == doctest::Approx(-0.5f));
        CHECK(frame.depth_tested()[24].position.x == doctest::Approx(4.5f));
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }

    TEST_CASE("regression - code sweep W3-CS-L5 draw_text draws the text through the drawer") {
        // diagnostics_draw_text used to validate and count the call and draw nothing.
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 position = {1.0f, 2.0f, 0.0f};
        const utf8_argument label = utf8("hp 10\nok");
        const renderer::debug_text_view view =
          camera_text_view(math::vec3(0.0f, 0.0f, 10.0f), renderer::camera(), 720.0f, 1.0f);

        // What the drawer itself draws for the same call: OVERLAY, the unpacked colour, the same anchor.
        renderer::debug_draw reference = {};
        reference.text(math::vec3(1.0f, 2.0f, 0.0f), "hp 10\nok", math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
        renderer::debug_draw_buffer expected = {};
        reference.append_to(expected, view);
        REQUIRE_FALSE(expected.overlay().empty());

        CHECK(api.diagnostics_draw_text(&position, label.data, label.length, 0xFF0000FFu, 0.0f) == 0);
        renderer::debug_draw_buffer frame = {};
        drawer.append_to(frame, view);
        CHECK(frame.depth_tested().empty());
        REQUIRE(frame.overlay().size() == expected.overlay().size());
        for (usize index = 0; index < expected.overlay().size(); ++index) {
            CAPTURE(index);
            CHECK(frame.overlay()[index] == expected.overlay()[index]);
        }
        CHECK(drawer.stats().textQueued == 1);
        CHECK(drawer.stats().lastAppendVertices == expected.overlay().size());
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }

    TEST_CASE("diagnostics - draw_text keeps timed text and queues nothing for a refused call") {
        bare_fixture fixture = {};
        renderer::debug_draw drawer = {};
        fixture.context.debugDraw = &drawer;
        fixture.fill();
        conjure_native_api &api = fixture.api();
        const conjure_vec3 position = {0.0f, 0.0f, 0.0f};
        const utf8_argument label = utf8("timed");
        const renderer::debug_text_view view =
          camera_text_view(math::vec3(0.0f, 0.0f, 10.0f), renderer::camera(), 720.0f, 1.0f);
        renderer::debug_draw_buffer frame = {};

        SUBCASE("a duration keeps the text for that long") {
            CHECK(api.diagnostics_draw_text(&position, label.data, label.length, 0xFFFFFFFFu, 2.0f) == 0);
            drawer.append_to(frame, view);
            const usize drawn = frame.overlay().size();
            CHECK(drawn > 0);
            drawer.tick(1.0f);
            frame.clear();
            drawer.append_to(frame, view);
            CHECK(frame.overlay().size() == drawn);
            drawer.tick(1.5f);
            frame.clear();
            drawer.append_to(frame, view);
            CHECK(frame.empty());
        }
        SUBCASE("this frame's text without a camera is dropped and counted") {
            CHECK(api.diagnostics_draw_text(&position, label.data, label.length, 0xFFFFFFFFu, 0.0f) == 0);
            drawer.append_to(frame, renderer::debug_text_view{});
            CHECK(frame.empty());
            CHECK(drawer.stats().textDroppedWithoutView == 1);
        }
        SUBCASE("a refused call queues nothing") {
            const int32_t refused = to_status(bindings_error::INVALID_ARGUMENT);
            const float infinite = std::numeric_limits<float>::infinity();
            CHECK(api.diagnostics_draw_text(nullptr, label.data, label.length, 0, 0.0f) == refused);
            CHECK(api.diagnostics_draw_text(&position, nullptr, 3, 0, 0.0f) == refused);
            CHECK(api.diagnostics_draw_text(&position, label.data, label.length, 0, -1.0f) == refused);
            CHECK(api.diagnostics_draw_text(&position, label.data, label.length, 0, infinite) == refused);
            drawer.append_to(frame, view);
            CHECK(frame.empty());
            CHECK(drawer.stats().textQueued == 0);
        }
        SUBCASE("an empty string is a success that draws nothing") {
            CHECK(api.diagnostics_draw_text(&position, nullptr, 0, 0xFFFFFFFFu, 0.0f) == 0);
            drawer.append_to(frame, view);
            CHECK(frame.empty());
            CHECK(drawer.stats().textQueued == 0);
        }
        fixture.context.debugDraw = nullptr;
        fixture.fill();
    }
#endif

    TEST_CASE("diagnostics - frame_stats block matches the latest sample") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        engine::frame_sample sample = {};
        sample.frameMilliseconds = 16.5f;
        sample.phaseMilliseconds[0] = 1.0f;
        sample.phaseMilliseconds[9] = 9.0f;
        sample.submitMilliseconds = 2.5f;
        sample.fixedSteps = 2;
        sample.jobsExecuted = 77;
        sample.frameMemoryHighWater = 4096;
        fixture.stats.commit(sample);
        conjure_frame_stats_block block = {};
        CHECK(api.diagnostics_frame_stats(&block) == 0);
        CHECK(block.frame_ms == 16.5f);
        CHECK(block.phase_ms[0] == 1.0f);
        CHECK(block.phase_ms[9] == 9.0f);
        CHECK(block.submit_ms == 2.5f);
        CHECK(block.fixed_steps == 2);
        CHECK(block.jobs_executed == 77);
        CHECK(block.frame_memory_high_water == 4096);
        CHECK(api.diagnostics_frame_stats(nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        fixture.context.stats = nullptr;
        fixture.fill();
        CHECK(api.diagnostics_frame_stats(&block) == to_status(bindings_error::NOT_SUPPORTED));
    }

    TEST_CASE("diagnostics - call_count matches the native span") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        reset_call_counters();
        conjure_vec3 gravity = {};
        static_cast<void>(api.physics_get_gravity(&gravity));
        static_cast<void>(api.physics_get_gravity(&gravity));
        const int32_t index = static_cast<int32_t>(native_function_id::physics_get_gravity);
#if CONJURE_DISTRIBUTION
        CHECK(api.diagnostics_call_count(index) == to_status(bindings_error::NOT_SUPPORTED));
#else
        CHECK(api.diagnostics_call_count(index) == 2);
        CHECK(static_cast<u32>(api.diagnostics_call_count(index)) == call_counters()[static_cast<usize>(index)]);
        // The thunk counts a call before it runs: this third diagnostics_call_count call sees itself.
        CHECK(api.diagnostics_call_count(static_cast<int32_t>(native_function_id::diagnostics_call_count)) == 3);
#endif
        CHECK(api.diagnostics_call_count(-1) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(
          api.diagnostics_call_count(static_cast<int32_t>(NATIVE_FUNCTION_COUNT))
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
    }
}
