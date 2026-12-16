#include "conjure/testing/doctest.h"

#include "conjure/testing/fake_ui_router.h"
#include "conjure/testing/log_capture.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_runtime.h"

#include <cmath>
#include <limits>
#include <memory>
#include <string_view>

// time_* (docs/design/19_ui_system.md 4.6, D37) inside a headless application with the bindings subsystem:
// time_set_scale is pending until the next frame starts and leaves the configured scale alone, refuses negative and
// non-finite scales with INVALID_ARGUMENT, and the frame block carries the scale, the pending scale, the unscaled
// delta and the UI capture flags the frame settled (4.2). The C# side is test_time_managed.cpp.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    /// <summary>
    /// The running application's native table (REQUIREs scripting).
    /// </summary>
    [[nodiscard]] conjure_native_api &time_bindings_api(engine::application &app) {
        REQUIRE(app.context().scripting != nullptr);
        return app.context().scripting->native_api();
    }

    /// <summary>
    /// The frame block the scripting subsystem writes (REQUIREs scripting).
    /// </summary>
    [[nodiscard]] const conjure_frame_block &time_bindings_frame(engine::application &app) {
        REQUIRE(app.context().scripting != nullptr);
        return app.context().scripting->frame_block();
    }
}

TEST_SUITE("bindings/time_bindings") {

    TEST_CASE("time_set_scale - a set applies from the next frame and leaves the configured scale") {
        log_capture logs = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        conjure_native_api &api = time_bindings_api(*app);
        REQUIRE(is_implementation_installed(api, native_function_id::time_set_scale));
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(time_bindings_frame(*app).time_scale == 1.0f);

        reset_call_counters();
        CHECK(api.time_set_scale(0.5f) == 0);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::time_set_scale) == 1);
#endif
        // Nothing moves before the next frame starts, while the pending scale reads the request at once.
        CHECK(app->time().timeScale == 1.0f);
        CHECK(time_bindings_frame(*app).time_scale == 1.0f);
        CHECK(time_bindings_frame(*app).pending_time_scale == 0.5f);
        CONJURE_REQUIRE_OK(app->step_frame(1.0 / 60.0));
        CHECK(app->time().timeScale == 0.5f);
        CHECK(time_bindings_frame(*app).time_scale == 0.5f);
        CHECK(time_bindings_frame(*app).pending_time_scale == 0.5f);
        CHECK(app->desc().config.time.timeScale == 1.0f);

        // A request made outside the bindings reaches the pending scale when the next frame starts, which writes the
        // scale that frame settled.
        app->restore_configured_time_scale();
        CONJURE_REQUIRE_OK(app->step_frame(1.0 / 60.0));
        CHECK(time_bindings_frame(*app).time_scale == 1.0f);
        CHECK(time_bindings_frame(*app).pending_time_scale == 1.0f);
        app->set_time_scale(0.25f);
        CONJURE_REQUIRE_OK(app->step_frame(1.0 / 60.0));
        CHECK(time_bindings_frame(*app).time_scale == 0.25f);
        CHECK(time_bindings_frame(*app).pending_time_scale == 0.25f);

        // A paused game: no fixed step, while the frame block's unscaled delta still moves.
        CHECK(api.time_set_scale(0.0f) == 0);
        CONJURE_REQUIRE_OK(app->step_frame(1.0 / 30.0));
        const conjure_frame_block &frame = time_bindings_frame(*app);
        CHECK(frame.time_scale == 0.0f);
        CHECK(frame.delta_time == 0.0f);
        CHECK(app->time().fixedStepsThisFrame == 0);
        CHECK(frame.unscaled_delta_time == app->time().unscaledDeltaTime);
        CHECK(std::abs(frame.unscaled_delta_time - 1.0f / 30.0f) < 1.0e-6f);

        app->shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("frame block - the pending scale starts each frame at the project's configured scale") {
        engine::engine_config config = headless_config();
        config.time.timeScale = 2.0f;
        std::unique_ptr<engine::application> app = make_app(config);
        CONJURE_REQUIRE_OK(app->initialise());
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(time_bindings_frame(*app).time_scale == 2.0f);
        CHECK(time_bindings_frame(*app).pending_time_scale == 2.0f);
        app->shutdown();
    }

    TEST_CASE("time_set_scale - negative and non-finite scales are refused with INVALID_ARGUMENT") {
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        conjure_native_api &api = time_bindings_api(*app);
        CONJURE_REQUIRE_OK(app->step_frame());
        for (const f32 scale :
             {-0.5f, std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity(),
              -std::numeric_limits<f32>::infinity()}) {
            CAPTURE(scale);
            clear_last_error();
            CHECK(api.time_set_scale(scale) == to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
            CHECK(last_error_message().starts_with("time_set_scale: "));
            CHECK(time_bindings_frame(*app).pending_time_scale == 1.0f);       // a refused scale is not pending
        }
        clear_last_error();
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(app->time().timeScale == 1.0f);
        app->shutdown();
    }

    TEST_CASE("time_set_scale - the binding context reaches the application") {
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        scripting_bindings_subsystem *subsystem = find_bindings(*app);
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->context().app == app.get());
        CHECK(group_available("time", subsystem->context()));
        app->shutdown();
        CHECK(active_context().app == nullptr);
    }

    TEST_CASE("frame block - ui_capture copies the flags the router settled this frame") {
        // Declared before the application, so it outlives it even when a REQUIRE ends the case early.
        fake_ui_router router = {};
        std::unique_ptr<engine::application> app = make_app(headless_config());
        CONJURE_REQUIRE_OK(app->initialise());
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(time_bindings_frame(*app).ui_capture == 0);

        router.mFlags = engine::ui_capture_flags::POINTER | engine::ui_capture_flags::GAMEPAD;
        app->set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(
          time_bindings_frame(*app).ui_capture
          == (scripting::FRAME_UI_CAPTURES_POINTER | scripting::FRAME_UI_CAPTURES_GAMEPAD)
        );
        router.mFlags = engine::ui_capture_flags::KEYBOARD;
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(time_bindings_frame(*app).ui_capture == scripting::FRAME_UI_CAPTURES_KEYBOARD);

        app->set_ui_event_router(nullptr);
        CONJURE_REQUIRE_OK(app->step_frame());
        CHECK(time_bindings_frame(*app).ui_capture == 0);
        CHECK(time_bindings_frame(*app).reserved[0] == 0);
        CHECK(time_bindings_frame(*app).reserved[1] == 0);
        app->shutdown();
    }
}
