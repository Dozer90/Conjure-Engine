#include "conjure/testing/doctest.h"

#include "engine_test_support.h"

#include "conjure/core/clock.h"
#include "conjure/core/types.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_phase.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/fixed_step_clock.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "engine/subsystems/scripting_subsystem.h"
    #include "conjure/platform/input_state.h"
    #include "conjure/scripting/native_api.h"
#endif

#include <cmath>
#include <limits>
#include <utility>
#include <vector>

// engine_time.h (docs/design/06_engine_loop.md 2.1): the per-frame timing block, its clamp and scale rules
// and the frame_info it hands the scheduler. The last cases drive a headless application for the sequences
// only the loop produces.

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] time_settings sixty_hz() {
        time_settings settings = {};
        settings.fixedDeltaSeconds = 1.0f / 60.0f;
        settings.maxFrameDeltaSeconds = 0.1f;
        settings.maxFixedStepsPerFrame = 8;
        return settings;
    }
}

TEST_SUITE("engine/engine_time") {

    TEST_CASE("engine_time - the first frame delta equals the fixed delta whatever the clock says") {
        engine_time time = {};
        begin_frame(time, sixty_hz(), 5.0);
        CHECK(time.frameIndex == 1);
        CHECK(time.unscaledDeltaTime == 1.0f / 60.0f);
        CHECK(time.deltaTime == 1.0f / 60.0f);
    }

    TEST_CASE("engine_time - the frame delta is clamped to the maximum") {
        engine_time time = {};
        begin_frame(time, sixty_hz(), 0.0);
        begin_frame(time, sixty_hz(), 2.0);
        CHECK(time.unscaledDeltaTime == 0.1f);
        CHECK(time.frameIndex == 2);
        begin_frame(time, sixty_hz(), -1.0);
        CHECK(time.unscaledDeltaTime == 0.0f);
    }

    TEST_CASE("engine_time - scaled and unscaled time accumulate under half time scale") {
        engine_time time = {};
        time_settings settings = sixty_hz();
        settings.timeScale = 0.5f;
        begin_frame(time, settings, 0.0);
        for (u32 frame = 0; frame < 10; ++frame) {
            begin_frame(time, settings, 0.02);
        }
        CHECK(std::abs(time.unscaledTime - (1.0 / 60.0 + 0.2)) < 1.0e-6);
        CHECK(std::abs(time.time - (1.0 / 120.0 + 0.1)) < 1.0e-6);
        CHECK(time.deltaTime == 0.01f);
        CHECK(time.timeScale == 0.5f);
    }

    TEST_CASE("engine_time - a zero time scale yields a zero delta but the frame still advances") {
        engine_time time = {};
        time_settings settings = sixty_hz();
        settings.timeScale = 0.0f;
        begin_frame(time, settings, 0.0);
        begin_frame(time, settings, 0.016);
        CHECK(time.deltaTime == 0.0f);
        CHECK(time.unscaledDeltaTime > 0.0f);
        CHECK(time.frameIndex == 2);
        CHECK(time.time == 0.0);
    }

    TEST_CASE("engine_time - a non-finite time scale counts as zero") {
        for (const f32 scale : {std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity()}) {
            CAPTURE(scale);
            engine_time time = {};
            time_settings settings = sixty_hz();
            settings.timeScale = scale;
            begin_frame(time, settings, 0.0);
            begin_frame(time, settings, 0.016);
            CHECK(time.timeScale == 0.0f);
            CHECK(time.deltaTime == 0.0f);
            CHECK(time.time == 0.0);
            CHECK(time.unscaledDeltaTime > 0.0f);
            advance_fixed_step(time);
            CHECK(std::isfinite(time.fixedTime));
        }
    }

    TEST_CASE("engine_time - fixed time advances per step and counts steps") {
        engine_time time = {};
        begin_frame(time, sixty_hz(), 0.0);
        advance_fixed_step(time);
        advance_fixed_step(time);
        CHECK(time.fixedStepIndex == 2);
        CHECK(std::abs(time.fixedTime - 2.0 / 60.0) < 1.0e-6);
    }

    TEST_CASE("regression - code sweep F146 a fixed step adds the fixed delta whatever the time scale") {
        for (const f32 scale : {0.0f, 0.5f, 2.0f}) {
            CAPTURE(scale);
            engine_time time = {};
            time_settings settings = sixty_hz();
            settings.timeScale = scale;
            begin_frame(time, settings, 0.0);
            advance_fixed_step(time);
            CHECK(std::abs(time.fixedTime - 1.0 / 60.0) < 1.0e-9);
            CHECK(time.fixedStepIndex == 1);
        }
    }

    TEST_CASE("regression - code sweep F146 fixedTime tracks time at a time scale of one half") {
        engine_config config = engine_test::inline_config();
        config.time.forcedFrameDeltaSeconds = 1.0f / 60.0f;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        app.set_time_scale(0.5f);
        for (u32 frame = 0; frame < 60; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(app.step_frame());
            const engine_time &time = app.time();
            CHECK(time.fixedTime <= time.time + 1.0e-9);
            CHECK(time.time - time.fixedTime < static_cast<f64>(time.fixedDeltaTime));
        }
        // Sixty frames of half a step each: half a second of scaled time, and about thirty steps rather than the
        // quarter second that scaling each step again gave.
        CHECK(std::abs(app.time().time - 0.5) < 1.0e-6);
        CHECK(app.time().fixedTime > 0.5 - 1.0 / 60.0);
        app.shutdown();
    }

    TEST_CASE("engine_time - begin_frame clears simulatedThisFrame, which the frame loop sets later") {
        engine_time time = {};
        time.simulatedThisFrame = true;
        begin_frame(time, sixty_hz(), 0.0);
        CHECK_FALSE(time.simulatedThisFrame);
        time.simulatedThisFrame = true;
        begin_frame(time, sixty_hz(), 1.0 / 60.0);
        CHECK_FALSE(time.simulatedThisFrame);
    }

    TEST_CASE("engine_time - the frame index is monotonic") {
        engine_time time = {};
        u64 previous = 0;
        for (u32 frame = 0; frame < 100; ++frame) {
            begin_frame(time, sixty_hz(), 0.001 * frame);
            CHECK(time.frameIndex == previous + 1);
            previous = time.frameIndex;
        }
    }

    TEST_CASE("engine_time - make_frame_info mirrors the block and switches the delta inside fixed steps") {
        engine_time time = {};
        begin_frame(time, sixty_hz(), 0.0);
        begin_frame(time, sixty_hz(), 0.05);
        time.interpolationAlpha = 0.25f;
        ecs::frame_info info = make_frame_info(time);
        CHECK(info.deltaTime == time.deltaTime);
        CHECK(info.fixedDeltaTime == time.fixedDeltaTime);
        CHECK(info.interpolationAlpha == 0.25f);
        CHECK(info.frameIndex == 2);
        CHECK_FALSE(info.inFixedStep);

        time.inFixedStep = true;
        info = make_frame_info(time);
        CHECK(info.inFixedStep);
        CHECK(info.deltaTime == time.fixedDeltaTime);
    }

    TEST_CASE("regression - code sweep F459 make_frame_info carries the fixed step index") {
        engine_time time = {};
        begin_frame(time, sixty_hz(), 0.0);
        CHECK(make_frame_info(time).fixedStepIndex == 0);
        time.inFixedStep = true;
        advance_fixed_step(time);
        CHECK(make_frame_info(time).fixedStepIndex == 1);
        advance_fixed_step(time);
        time.inFixedStep = false;
        CHECK(make_frame_info(time).fixedStepIndex == 2);
    }

    TEST_CASE("engine_time - headless 60 Hz steps every frame and adds under 100 ns drift in the next second") {
        const engine_config config = engine_test::inline_config();
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        for (u32 frame = 1; frame <= 60; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
            REQUIRE(app.time().fixedStepsThisFrame == 1);
            REQUIRE(app.time().fixedStepIndex == frame);
        }
        engine_time time = app.time();
        app.shutdown();

        // Include the rounding cost of 6,480,000 float steps when seeding the fixed clock.
        time.frameIndex = 6480000;
        time.fixedStepIndex = time.frameIndex;
        time.time = 108000.0;
        time.unscaledTime = time.time;
        time.fixedTime = static_cast<f64>(time.fixedStepIndex) * static_cast<f64>(time.fixedDeltaTime);
        REQUIRE(std::abs(time.fixedTime - time.time) < 0.006);
        const f64 initialLead = time.fixedTime - time.time;
        fixed_step_clock clock(config.time.fixedDeltaSeconds, config.time.maxFixedStepsPerFrame);
        for (u32 frame = 0; frame < 60; ++frame) {
            const f64 delta = begin_frame(time, config.time, 1.0 / 60.0);
            const fixed_step_result result = clock.advance(delta);
            REQUIRE(result.stepCount == 1);
            advance_fixed_step(time);
            REQUIRE(time.fixedStepIndex == time.frameIndex);
            REQUIRE(std::abs(time.fixedTime - time.time) < 0.006);
            REQUIRE(std::abs(time.fixedTime - time.time - initialLead) < 1.0e-7);
        }
    }

    TEST_CASE("engine_time - after thirty hours at 60 and 144 Hz fixed time trails by less than one step") {
        const time_settings settings = sixty_hz();
        for (const u32 hz : {60u, 144u}) {
            CAPTURE(hz);
            engine_time time = {};
            fixed_step_clock clock(settings.fixedDeltaSeconds, settings.maxFixedStepsPerFrame);
            const u32 frames = 30 * 3600 * hz;
            const f64 frameDelta = 1.0 / hz;
            // Exercise the whole run without rendering it. Seeding from the frame count would assume agreement.
            for (u32 frame = 0; frame < frames; ++frame) {
                const f64 delta = begin_frame(time, settings, frameDelta);
                const fixed_step_result result = clock.advance(delta);
                for (u32 index = 0; index < result.stepCount; ++index) {
                    advance_fixed_step(time);
                }
            }
            const f64 step = static_cast<f64>(time.fixedDeltaTime);
            CHECK(time.fixedTime <= time.time);
            CHECK(time.time - time.fixedTime < step);
            // Frame zero uses the configured step. Check the fraction too, so rounding each delta to a float
            // cannot pass just because it did not yet change the number of whole steps.
            const f64 elapsed = step + (frames - 1) * frameDelta;
            CHECK(std::abs(time.fixedTime + clock.accumulator() - elapsed) < 1.0e-6);
        }
    }

    TEST_CASE("engine_time - the frame loop gives the fixed clock the unrounded scaled delta") {
        engine_config config = engine_test::inline_config();
        config.time = sixty_hz();
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        // A half step and a slightly shorter input round to the same float. A float clock
        // would already have taken a second step.
        const f64 step = static_cast<f64>(config.time.fixedDeltaSeconds);
        CONJURE_REQUIRE_OK(app.step_frame(step * 0.5));
        CONJURE_REQUIRE_OK(app.step_frame(step * 0.5 - 1.0e-10));
        CHECK(app.time().fixedStepIndex == 1);
        CONJURE_REQUIRE_OK(app.step_frame(2.0e-10));
        CHECK(app.time().fixedStepIndex == 2);
        app.shutdown();
    }

    TEST_CASE("engine_time - at thirty hours half speed takes a step every other frame") {
        constexpr f64 START = 108000.0;
        engine_time time = {};
        time.time = START;
        time.unscaledTime = START;
        time.fixedTime = START;
        time.frameIndex = 6480000;
        time.fixedStepIndex = 6480000;
        time_settings settings = sixty_hz();
        settings.timeScale = 0.5f;
        fixed_step_clock clock(settings.fixedDeltaSeconds, settings.maxFixedStepsPerFrame);
        for (u32 frame = 0; frame < 120; ++frame) {
            begin_frame(time, settings, 1.0 / 60.0);
            const fixed_step_result result = clock.advance(static_cast<f64>(time.deltaTime));
            REQUIRE(result.stepCount == frame % 2);
            for (u32 step = 0; step < result.stepCount; ++step) {
                advance_fixed_step(time);
            }
            CHECK(clock.accumulator() == (frame % 2 == 0 ? static_cast<f64>(time.deltaTime) : 0.0));
            REQUIRE(std::abs(time.time - time.fixedTime) < 0.010);
        }
        CHECK(time.fixedStepIndex == 6480060);
        CHECK(std::abs(time.time - (START + 1.0)) < 1.0e-8);
        const ecs::frame_info info = make_frame_info(time);
        CHECK(info.time == time.time);
        CHECK(info.fixedStepIndex == time.fixedStepIndex);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        conjure_frame_block block = {};
        scripting_subsystem::write_frame_block(block, time, platform::input_state{}, game_screen{});
        CHECK(block.time_seconds == time.time);
        CHECK(block.unscaled_time_seconds == time.unscaledTime);
        CHECK(block.fixed_step_index == time.fixedStepIndex);
        CHECK(block.frame_index == time.frameIndex);
#endif
    }

    TEST_CASE("engine_time - thirty hours of capped frames leave the next second in sync") {
        engine_config config = engine_test::inline_config();
        config.time = sixty_hz();
        config.time.maxFrameDeltaSeconds = 10800.0f;
        // The null device would render all thirty hours of silence, five billion frames.
        config.audio.enabled = false;
        core::manual_clock clock(108000.0);
        application_desc desc = engine_test::make_desc(config);
        desc.clockOverride = &clock;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.time().time == 0.0);
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.time().fixedStepsThisFrame == 1);
        // Frame zero always uses the configured step. Frame one is the first to use the double input.
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
        REQUIRE(app.time().fixedStepsThisFrame == 1);
        REQUIRE(app.time().fixedStepIndex == 2);
        for (u32 jump = 0; jump < 10; ++jump) {
            CONJURE_REQUIRE_OK(app.step_frame(10800.0));
            REQUIRE(app.time().droppedFixedTime);
        }
        // A capped frame discards its remainder. Measure only the time earned from this clean boundary.
        const engine_time start = app.time();
        REQUIRE(start.time >= 108000.0);
        for (u32 frame = 0; frame < 60; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
            const engine_time &now = app.time();
            REQUIRE(now.fixedStepsThisFrame == 1);
            const f64 drift = (now.time - start.time) - (now.fixedTime - start.fixedTime);
            REQUIRE(std::abs(drift) < 0.010);
        }
        CHECK(app.time().fixedStepIndex == start.fixedStepIndex + 60);
        CHECK(app.time().interpolationAlpha == 0.0f);
        app.shutdown();
    }

    TEST_CASE("engine_time - forced delta sequences are identical across two applications") {
        std::vector<engine_time> first = {};
        std::vector<engine_time> second = {};
        for (std::vector<engine_time> *target : {&first, &second}) {
            engine_config config = engine_test::inline_config();
            config.time.forcedFrameDeltaSeconds = 1.0f / 30.0f;
            application app(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(app.initialise());
            for (u32 frame = 0; frame < 12; ++frame) {
                CONJURE_REQUIRE_OK(app.step_frame());
                target->push_back(app.time());
            }
            app.shutdown();
        }
        REQUIRE(first.size() == second.size());
        for (usize index = 0; index < first.size(); ++index) {
            CHECK(first[index] == second[index]);
        }
        CHECK(first.back().frameIndex == 12);
        CHECK(first.back().fixedStepIndex == 23);   // frame 1 runs one step, the eleven others two each
    }

    TEST_CASE("engine_time - inFixedStep is true only inside the fixed phases") {
        engine_config config = engine_test::inline_config();
        config.time.forcedFrameDeltaSeconds = 1.0f / 30.0f;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());

        std::vector<bool> fixedFlags = {};
        std::vector<bool> otherFlags = {};
        const engine_time *time = app.context().time;
        for (u32 index = 0; index < ecs::SYSTEM_PHASE_COUNT; ++index) {
            const ecs::system_phase phase = static_cast<ecs::system_phase>(index);
            ecs::system_desc desc = {};
            desc.name = core::string_id::intern(std::string("probe.fixed_flag.") + std::string(ecs::to_string(phase)));
            desc.phase = phase;
            desc.flags = ecs::system_flags::EXCLUSIVE;
            const bool fixed = is_fixed_phase(phase);
            desc.run = [time, fixed, &fixedFlags, &otherFlags](ecs::system_context &context) {
                (fixed ? fixedFlags : otherFlags).push_back(time->inFixedStep);
                CHECK(context.frame().inFixedStep == time->inFixedStep);
            };
            CONJURE_REQUIRE_OK(app.context().scheduler->add_system(std::move(desc)));
        }
        CONJURE_REQUIRE_OK(app.context().scheduler->finalise());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());

        CHECK_FALSE(fixedFlags.empty());
        for (const bool flag : fixedFlags) {
            CHECK(flag);
        }
        for (const bool flag : otherFlags) {
            CHECK_FALSE(flag);
        }
        app.shutdown();
    }
}
