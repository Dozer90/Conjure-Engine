#include "conjure/testing/doctest.h"

#include "conjure/testing/fake_ui_router.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/ui_event_router.h"

#include <string_view>

// Time.TimeScale's setter, Time.UnscaledDeltaTime and UI.CapturesPointer, CapturesKeyboard and CapturesGamepad
// (docs/design/19_ui_system.md 4.6, 4.2, 21.3) over the real CLR inside a headless application: a pause set in
// OnUpdate is read back at once, leaves engine time as it was to the end of that frame and applies from the next
// frame, where no fixed step runs and the unscaled delta still moves; refused scales throw
// ArgumentOutOfRangeException; a later application in the same process does not read an earlier one's request; the
// capture properties read the frame block's byte. The probe is Conjure.TestScripts/TimeScaleProbe.cs.

using namespace conjure;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view TIME_SCALE_PROBE = "Conjure.TestScripts.TimeScaleProbe";

    // Frames of a fixed length, so every delta the probe reads is known: 1/60 s each, one fixed step at scale 1.
    constexpr f64 TIME_MANAGED_FRAME_SECONDS = 1.0 / 60.0;

    /// <summary>
    /// Runs 'frames' frames of TIME_MANAGED_FRAME_SECONDS.
    /// </summary>
    void time_managed_step(managed_app &fixture, u32 frames) {
        for (u32 frame = 0; frame < frames; ++frame) {
            CONJURE_REQUIRE_OK(fixture.app().step_frame(TIME_MANAGED_FRAME_SECONDS));
        }
    }

    /// <summary>
    /// Steps until the probe's first update has run (at most 8 frames) and REQUIREs that it ran once.
    /// </summary>
    void time_managed_first_update(managed_app &fixture, scripting::script_entry_id probe) {
        u32 guard = 0;
        while (fixture.field_i64(probe, "Updates") < 1 && guard < 8) {
            time_managed_step(fixture, 1);
            ++guard;
        }
        REQUIRE(fixture.field_i64(probe, "Updates") == 1);
    }
}

TEST_SUITE("bindings/time_managed") {

    TEST_CASE("Time - TimeScale pauses from the next frame and reads its own write at once [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("time_scale"), TIME_SCALE_PROBE, 0);
        // The probe's first update is the frame that paused.
        time_managed_first_update(fixture, probe);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "ScaleBefore") == 1000);
        CHECK(fixture.field_i64(probe, "ReadOwnWrite") == 0);
        // The frame that paused ran at its own scale: engine_time keeps it to the end of the frame.
        CHECK(fixture.field_i64(probe, "UpdateDelta") == 17);
        CHECK(fixture.app().time().timeScale == 1.0f);
        CHECK(fixture.field_string(probe, "Negative") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "NotANumber") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "Infinite") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_i64(probe, "ScaleAfterRefusals") == 0);

        // Update 2: paused. Update 3 resumes, update 4 runs at 1 again.
        const u64 fixedSteps = fixture.app().time().fixedStepIndex;
        time_managed_step(fixture, 1);
        CHECK(fixture.app().time().timeScale == 0.0f);
        CHECK(fixture.field_i64(probe, "PausedScale") == 0);
        CHECK(fixture.field_i64(probe, "PausedDelta") == 0);
        CHECK(fixture.field_i64(probe, "PausedUnscaledPositive") == 1);
        time_managed_step(fixture, 1);
        CHECK(fixture.app().time().fixedStepIndex == fixedSteps);
        CHECK(fixture.field_i64(probe, "FixedWhilePaused") == 0);
        time_managed_step(fixture, 2);
        CHECK(fixture.field_i64(probe, "ResumedScale") == 1000);
        CHECK(fixture.app().time().timeScale == 1.0f);
        CHECK(fixture.app().time().fixedStepIndex > fixedSteps);
        CHECK(fixture.app().desc().config.time.timeScale == 1.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("Time - a later application does not read an earlier application's TimeScale request [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        // The managed statics outlive an application: the first one asks for half speed in its first update and
        // shuts down; the second reaches the same frame index, where the request must not answer for it.
        i64 requestFrame = -1;
        {
            managed_app first = {};
            const scripting::script_entry_id probe =
              first.attach(first.create("half_speed"), TIME_SCALE_PROBE, 0, R"({"HalfSpeedOnly": true})");
            time_managed_first_update(first, probe);
            CHECK(first.field_string(probe, "Errors").empty());
            CHECK(first.field_i64(probe, "ReadOwnWrite") == 500);
            requestFrame = first.field_i64(probe, "FirstUpdateFrame");
        }
        REQUIRE(requestFrame >= 0);

        managed_app second = {};
        const scripting::script_entry_id probe = second.attach(second.create("time_scale"), TIME_SCALE_PROBE, 0);
        time_managed_first_update(second, probe);
        REQUIRE(second.field_i64(probe, "FirstUpdateFrame") == requestFrame);
        CHECK(second.field_i64(probe, "ScaleBefore") == 1000);
        CHECK(second.field_string(probe, "Errors").empty());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - ES4 Time.TimeScale in OnCreate reads the scale a same-frame Stop and Play restored "
              "[dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};

        SUBCASE("a Stop and a Play between two frames create the new session's scripts at the configured scale") {
            managed_app fixture = {};
            const scripting::script_entry_id probe =
              fixture.attach(fixture.create("half_speed"), TIME_SCALE_PROBE, 0, R"({"HalfSpeedOnly": true})");
            // The first session starts at a quarter, so the first instance's OnCreate reads neither scale below.
            CONJURE_REQUIRE_OK(fixture.app().request_time_scale(0.25f));
            time_managed_first_update(fixture, probe);
            REQUIRE(fixture.field_i64(probe, "ScaleOnCreate") == 250);
            REQUIRE(fixture.field_i64(probe, "ReadOwnWrite") == 500);
            time_managed_step(fixture, 1);
            REQUIRE(fixture.app().time().timeScale == 0.5f);

            // What the editor's Stop and Play do, in its order, with no frame between them.
            fixture.runtime().set_mode(scripting::script_mode::EDIT);
            fixture.app().restore_configured_time_scale();
            fixture.app().restore_configured_time_scale();
            fixture.runtime().set_mode(scripting::script_mode::PLAY);
            CHECK(fixture.field_i64(probe, "ScaleOnCreate") == 1000);
            CHECK(fixture.app().time().timeScale == 0.5f);
            time_managed_step(fixture, 1);
            CHECK(fixture.app().time().timeScale == 1.0f);
        }

        SUBCASE("a project configured at half speed reads it in OnCreate and OnUpdate") {
            managed_app fixture(0.5f);
            const scripting::script_entry_id probe = fixture.attach(fixture.create("configured"), TIME_SCALE_PROBE, 0);
            time_managed_first_update(fixture, probe);
            CHECK(fixture.field_i64(probe, "ScaleOnCreate") == 500);
            CHECK(fixture.field_i64(probe, "ScaleBefore") == 500);
        }

        SUBCASE("a re-initialised application creates its scripts at the configured scale, not the last request") {
            managed_app fixture(0.5f);
            const scripting::script_entry_id first = fixture.attach(fixture.create("first"), TIME_SCALE_PROBE, 0);
            time_managed_first_update(fixture, first);
            CONJURE_REQUIRE_OK(fixture.app().request_time_scale(0.25f));
            time_managed_step(fixture, 1);
            REQUIRE(fixture.app().time().timeScale == 0.25f);
            // Left pending when the session ends.
            CONJURE_REQUIRE_OK(fixture.app().request_time_scale(0.25f));
            fixture.app().shutdown();

            CONJURE_REQUIRE_OK(fixture.app().initialise());
            REQUIRE(fixture.app().context().scripting != nullptr);
            REQUIRE(fixture.runtime().is_assembly_loaded());
            const scripting::script_entry_id second = fixture.attach(fixture.create("second"), TIME_SCALE_PROBE, 1);
            CHECK(fixture.field_i64(second, "ScaleOnCreate") == 500);
            CHECK(fixture.app().time().timeScale == 0.5f);
        }

        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("UI - CapturesPointer, CapturesKeyboard and CapturesGamepad read the frame's capture flags [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        // Declared before the application, so it outlives it even when a REQUIRE ends the case early.
        fake_ui_router router = {};
        managed_app fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("captures"), TIME_SCALE_PROBE, 2);
        CHECK(fixture.field_string(probe, "Captures") == "0,0,0");

        router.mFlags = engine::ui_capture_flags::POINTER | engine::ui_capture_flags::KEYBOARD;
        fixture.app().set_ui_event_router(&router);
        time_managed_step(fixture, 1);
        CHECK(fixture.field_string(probe, "Captures") == "1,1,0");
        router.mFlags = engine::ui_capture_flags::GAMEPAD;
        time_managed_step(fixture, 1);
        CHECK(fixture.field_string(probe, "Captures") == "0,0,1");
        fixture.app().set_ui_event_router(nullptr);
        time_managed_step(fixture, 1);
        CHECK(fixture.field_string(probe, "Captures") == "0,0,0");
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
