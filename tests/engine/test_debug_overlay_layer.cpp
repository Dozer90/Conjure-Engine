#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/debug_overlay_layer.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_phase.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/frame_stats.h"

#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

// debug_overlay_layer.h (docs/design/06_engine_loop.md 2.8): the frame statistics text and its periodic
// INFO log; compiled outside Distribution only.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

#if !CONJURE_DISTRIBUTION

namespace {

    // The overlay text of a context that holds only frame statistics with this one sample.
    [[nodiscard]] std::string format_single_sample(const frame_sample &sample) {
        frame_stats stats = {};
        stats.commit(sample);
        engine_context context = {};
        context.stats = &stats;
        return debug_overlay_layer::format_sample(context);
    }

    // The line of the text that starts with "cpu" (the counters line), or an empty string without one.
    [[nodiscard]] std::string counters_line(const std::string &text) {
        const usize begin = text.find("cpu ");
        if (begin == std::string::npos) {
            return {};
        }
        const usize end = text.find('\n', begin);
        return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    }
}

TEST_SUITE("engine/debug_overlay_layer") {

    TEST_CASE("debug_overlay_layer - formats the latest sample after a frame") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        layer *pushed = app.layers().push_overlay(std::make_unique<debug_overlay_layer>());
        debug_overlay_layer *overlay = static_cast<debug_overlay_layer *>(pushed);
        REQUIRE(overlay != nullptr);
        overlay->set_log_interval_frames(0);
        CHECK(overlay->text().empty());
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(overlay->frames_seen() == 2);
        const std::string text(overlay->text());
        CHECK(text.find("frame 2") != std::string::npos);
        CHECK(text.find("fixed") != std::string::npos);
        CHECK(text.find("cpu") != std::string::npos);
        CHECK(text.find("frame memory") != std::string::npos);
        CHECK(text.find("managed ") != std::string::npos);
        CHECK(logs.count(core::log_level::INFO) == 0);
        app.shutdown();
    }

    TEST_CASE("debug_overlay_layer - logs at the configured interval") {
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        config.logLevel = core::log_level::INFO;
        application app(engine_test::make_desc(config));
        layer *pushed = app.layers().push_overlay(std::make_unique<debug_overlay_layer>());
        debug_overlay_layer *overlay = static_cast<debug_overlay_layer *>(pushed);
        overlay->set_log_interval_frames(2);
        CHECK(overlay->log_interval_frames() == 2);
        CONJURE_REQUIRE_OK(app.initialise());
        for (u32 frame = 0; frame < 4; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK(logs.count(core::log_level::INFO) >= 2);
        CHECK(logs.contains(core::log_level::INFO, "frame 4"));
        app.shutdown();
    }

    TEST_CASE("debug_overlay_layer - cpu time excludes the pacer sleep") {
        frame_sample sample = {};
        sample.frameMilliseconds = 33.3f;
        sample.pacerSleepMilliseconds = 30.0f;
        const std::string text = format_single_sample(sample);
        CHECK(text.find("cpu 3.30 ms") != std::string::npos);
        CHECK(text.find("frame 33.30 ms") != std::string::npos);
        CHECK(text.find("sleep 30.00 ms") != std::string::npos);
    }

    TEST_CASE("regression - code sweep W3-CS-L6A the overlay shows the managed figure on the counters line") {
        frame_sample sample = {};
        sample.jobsExecuted = 3;
        sample.managedAllocatedBytes = 48;
        sample.managedHeapBytes = 6000;
        sample.managedCollections = 2;
        sample.managedFullCollections = 1;
        const std::string text = format_single_sample(sample);
        const std::string line = counters_line(text);
        CAPTURE(text);
        CHECK(line.find("jobs 3 | managed 48 B/frame | heap 5 KiB | GC 2 (1 full)") != std::string::npos);
        // Text on the existing line, no new one: the counters line is followed directly by the phases line.
        CHECK(text.find(line + "\nphases:") != std::string::npos);
    }

    TEST_CASE("regression - code sweep W3-CS-L6A on_frame_end formats the managed figure without allocating") {
        engine_time time = {};
        time.frameIndex = 120;
        time.time = 2.0;
        time.deltaTime = 1.0f / 60.0f;
        time.fixedStepsThisFrame = 1;
        time.interpolationAlpha = 0.125f;
        frame_sample sample = {};
        sample.frameMilliseconds = 16.6f;
        sample.jobsExecuted = 4;
        sample.phaseMilliseconds[0] = 0.25f;
        sample.managedAllocatedBytes = 4096;
        sample.managedHeapBytes = 8 * MIB;
        sample.managedCollections = 1;
        frame_stats stats = {};
        stats.commit(sample);
        engine_context context = {};
        context.time = &time;
        context.stats = &stats;
        debug_overlay_layer overlay = {};
        overlay.set_log_interval_frames(0);
        // The first frame sizes the buffer; a second frame with text of the same length needs no heap block.
        overlay.on_frame_end(context);
        allocation_scope scope = {};
        overlay.on_frame_end(context);
        const u64 allocations = scope.allocation_count();
        CHECK(allocations == 0);
        CHECK(overlay.text().find("managed 4096 B/frame | heap 8192 KiB | GC 1 (0 full)") != std::string::npos);
        // The decimals are those of std::format's "{:.Nf}" for the same values.
        const std::string_view firstPhase = conjure::engine::to_string(static_cast<ecs::system_phase>(0));
        const std::string expected = std::format(
          "frame 120 | t {:.3f} s | dt {:.2f} ms | fixed 1 step(s) @ {:.1f} Hz | alpha {:.2f}\n"
          "cpu {:.2f} ms | frame {:.2f} ms (avg {:.2f}) | submit {:.2f} ms | sleep {:.2f} ms | jobs 4"
          " | managed 4096 B/frame | heap 8192 KiB | GC 1 (0 full)\nphases: {} {:.2f}",
          time.time,
          static_cast<f64>(time.deltaTime) * 1000.0,
          1.0 / static_cast<f64>(time.fixedDeltaTime),
          time.interpolationAlpha,
          sample.frameMilliseconds,
          sample.frameMilliseconds,
          stats.average_frame_milliseconds(60),
          sample.submitMilliseconds,
          sample.pacerSleepMilliseconds,
          firstPhase,
          sample.phaseMilliseconds[0]
        );
        CHECK(overlay.text() == expected);
    }

    TEST_CASE("debug_overlay_layer - managed figure edge values") {
        frame_sample sample = {};
        SUBCASE("no script host: every managed field is 0") {
            const std::string line = counters_line(format_single_sample(sample));
            CAPTURE(line);
            CHECK(line.find("managed 0 B/frame | heap 0 KiB | GC 0 (0 full)") != std::string::npos);
        }
        SUBCASE("a heap under 1 KiB rounds down to 0 KiB, allocations stay exact") {
            sample.managedAllocatedBytes = 1;
            sample.managedHeapBytes = 1023;
            const std::string line = counters_line(format_single_sample(sample));
            CAPTURE(line);
            CHECK(line.find("managed 1 B/frame | heap 0 KiB") != std::string::npos);
        }
        SUBCASE("a heap of exactly 1 KiB") {
            sample.managedHeapBytes = 1024;
            const std::string line = counters_line(format_single_sample(sample));
            CAPTURE(line);
            CHECK(line.find("heap 1 KiB") != std::string::npos);
        }
        SUBCASE("the largest values print in full") {
            sample.managedAllocatedBytes = std::numeric_limits<u64>::max();
            sample.managedHeapBytes = std::numeric_limits<u64>::max();
            sample.managedCollections = std::numeric_limits<u32>::max();
            sample.managedFullCollections = std::numeric_limits<u32>::max();
            const std::string expected = "managed 18446744073709551615 B/frame | heap 18014398509481983 KiB"
                                         " | GC 4294967295 (4294967295 full)";
            const std::string line = counters_line(format_single_sample(sample));
            CAPTURE(line);
            CHECK(line.find(expected) != std::string::npos);
        }
    }

    TEST_CASE("debug_overlay_layer - no managed figure without a committed sample") {
        frame_stats stats = {};
        engine_context context = {};
        SUBCASE("no frame statistics") {
            CHECK(debug_overlay_layer::format_sample(context).find("managed") == std::string::npos);
        }
        SUBCASE("frame statistics before the first commit") {
            context.stats = &stats;
            CHECK(debug_overlay_layer::format_sample(context).find("managed") == std::string::npos);
        }
    }

    TEST_CASE("debug_overlay_layer - format_sample tolerates an empty context and visibility toggles") {
        const engine_context empty = {};
        CHECK(debug_overlay_layer::format_sample(empty).empty());
        debug_overlay_layer overlay = {};
        CHECK(overlay.is_visible());
        overlay.set_visible(false);
        CHECK_FALSE(overlay.is_visible());
        engine_context context = {};
        overlay.on_imgui(context);
        CHECK(overlay.name() == "debug_overlay");
    }
}

#endif
