#include "conjure/testing/doctest.h"

#include "engine_test_support.h"

#include "conjure/testing/fake_ui_router.h"

#include "engine/engine_services.h"
#include "engine/frame_loop.h"

#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/gamepad.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    #include "conjure/engine/imgui_layer.h"

    #include <imgui.h>
#endif

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// ui_event_router.h (docs/design/19_ui_system.md 4.2, D34): frame step 3 offers the router every event the layers
// left, before the input state; the pump never lets it consume a release, a level event or a window event; the
// capture flags settle after the frame's last event. The test support library's fake_ui_router stands in for the game
// UI.

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] platform::event ui_event_router_key(platform::key code, platform::button_action action) {
        platform::key_event key = {};
        key.keyCode = code;
        key.action = action;
        return platform::event(key);
    }

    [[nodiscard]] platform::event ui_event_router_button(
      platform::mouse_button button,
      platform::button_action action
    ) {
        platform::mouse_button_event event = {};
        event.button = button;
        event.action = action;
        return platform::event(event);
    }

    [[nodiscard]] platform::event ui_event_router_pad(platform::gamepad_button button, platform::button_action action) {
        platform::gamepad_button_event event = {};
        event.gamepadIndex = 0;
        event.button = button;
        event.action = action;
        return platform::event(event);
    }

    [[nodiscard]] platform::null_backend &ui_event_router_window(application &app) {
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        return CONJURE_REQUIRE_NOT_NULL(window.as_null());
    }

    [[nodiscard]] const platform::input &ui_event_router_input(application &app) {
        return CONJURE_REQUIRE_NOT_NULL(app.context().input);
    }

    // One frame drains whatever the window queued during startup, so each case counts only the events it pushes.
    void ui_event_router_settle_startup(application &app, testing::fake_ui_router &router) {
        CONJURE_REQUIRE_OK(app.step_frame());
        router.clear();
    }
}

TEST_SUITE("engine/ui_event_router") {

    TEST_CASE("frame_loop - sent input follows pumped events in order and bypasses consuming layers") {
        testing::fake_ui_router router = {};
        std::vector<std::string> calls = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        const auto first = ui_event_router_key(platform::key::E, platform::button_action::PRESS);
        const auto next = ui_event_router_key(platform::key::Q, platform::button_action::PRESS);
        const auto last = ui_event_router_key(platform::key::Q, platform::button_action::RELEASE);
        app.queue_game_input(*platform::to_input_event(next));
        app.queue_game_input(*platform::to_input_event(last));
        ui_event_router_window(app).push_event(first);
        CHECK(router.mRouted.empty());
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(router.mRouted.size() == 3);
        CHECK(router.mRouted[0] == platform::to_string(first));
        CHECK(router.mRouted[1] == platform::to_string(next));
        CHECK(router.mRouted[2] == platform::to_string(last));
        REQUIRE(router.mRoutedAtSettle.size() == 1);
        CHECK(router.mRoutedAtSettle.front() == 3);
        const auto &input = ui_event_router_input(app);
        CHECK(input.snapshot().is_key_pressed(platform::key::Q));
        CHECK_FALSE(input.snapshot().is_key_down(platform::key::Q));

        REQUIRE(app.layers().push_layer(std::make_unique<engine_test::probe_layer>("Menu", calls, true)) != nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());   // A pushed layer joins between frames.
        router.clear();
        calls.clear();
        ui_event_router_window(app).push_event(first);
        app.queue_game_input(*platform::to_input_event(next));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(std::ranges::count(calls, "Menu.event") == 1);   // The window's key alone.
        REQUIRE(router.mRouted.size() == 1);
        CHECK(router.mRouted.front() == platform::to_string(next));
        CHECK(input.snapshot().is_key_down(platform::key::Q));
        app.shutdown();
    }

    TEST_CASE("frame_loop - sent input publishes without a window and releases bypass consumption") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        // A loop of its own over services that have no window. The app's window keeps its waiting event.
        engine_services services = {};
        services.input = std::make_unique<platform::input>();
        const platform::input &input = *services.input;
        frame_loop loop(app, services);
        ui_event_router_window(app).push_event(ui_event_router_key(platform::key::Q, platform::button_action::PRESS));
        app.queue_game_input(platform::key_event{
          .keyCode = platform::key::E, .action = platform::button_action::PRESS
        });
        CONJURE_REQUIRE_OK(loop.run_frame(std::nullopt));
        CHECK(input.snapshot().is_key_pressed(platform::key::E));
        CHECK_FALSE(input.snapshot().is_key_down(platform::key::Q));
        router.mConsumeAll = true;
        app.queue_game_input(platform::key_event{.keyCode = platform::key::E});
        app.queue_game_input(platform::text_event{.codepoint = 'x'});
        app.queue_game_input(platform::mouse_move_event{.position = math::vec2(600.0f, 180.0f)});
        CONJURE_REQUIRE_OK(loop.run_frame(std::nullopt));
        CHECK(router.mRouted.size() == 4);
        CHECK(input.snapshot().is_key_released(platform::key::E));
        CHECK_FALSE(input.snapshot().is_key_down(platform::key::E));
        CHECK(input.snapshot().text().empty());
        CHECK(input.snapshot().mousePosition == math::vec2(600.0f, 180.0f));
        app.shutdown();
    }

    TEST_CASE("frame_loop - black bars use the sent pointer for presses and scroll but pass releases") {
        testing::fake_ui_router router = {};
        engine_config config = engine_test::inline_config();
        config.window.aspectRatio = aspect_ratio{4, 3};
        application app(engine_test::make_desc(config));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        auto &window = ui_event_router_window(app);
        const auto &input = ui_event_router_input(app);
        const platform::mouse_button_event press = {.action = platform::button_action::PRESS};
        const platform::mouse_move_event bar = {.position = math::vec2(60.0f, 200.0f)};
        const platform::mouse_move_event middle = {.position = math::vec2(640.0f, 360.0f)};
        app.queue_game_input(bar);
        CONJURE_REQUIRE_OK(app.step_frame());
        router.clear();
        window.push_event(middle);
        app.queue_game_input(press);
        app.queue_game_input(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 1.0f)});
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        CHECK(input.snapshot().scrollDelta == math::vec2(0.0f));
        CHECK(router.mRouted.size() == 2);     // The pumped move and the return to the sent position.

        window.push_event(bar);
        app.queue_game_input(middle);
        app.queue_game_input(press);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        app.queue_game_input(bar);
        app.queue_game_input(platform::mouse_button_event{});
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_mouse_button_released(platform::mouse_button::LEFT));
        app.shutdown();
    }

    TEST_CASE("frame_loop - removing the router inside a sent press cancels the batch without reentry") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        router.mRemoveFrom = &app;
        app.queue_game_input(platform::key_event{
          .keyCode = platform::key::E, .action = platform::button_action::PRESS
        });
        app.queue_game_input(platform::text_event{.codepoint = 'q'});
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK(router.mRouted.size() == 1);
        const auto &input = ui_event_router_input(app);
        CHECK_FALSE(input.snapshot().is_key_down(platform::key::E));
        CHECK(input.snapshot().text().empty());
        app.shutdown();
    }

    TEST_CASE("application - removing a router cancels sent holds and input still waiting") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        const auto &input = ui_event_router_input(app);
        app.queue_game_input(platform::key_event{
          .keyCode = platform::key::E, .action = platform::button_action::PRESS
        });
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(input.snapshot().is_key_down(platform::key::E));
        app.queue_game_input(platform::text_event{.codepoint = 'q'});
        router.clear();
        app.set_ui_event_router(nullptr);
        REQUIRE(router.mRouted.size() == 2);
        CHECK(router.mRouted.front() == platform::to_string(platform::event(platform::focus_event{.focused = false})));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_key_released(platform::key::E));
        CHECK(input.snapshot().text().empty());
        app.shutdown();
    }

    TEST_CASE("ui_may_consume - presses, repeats, text and scroll only") {
        using platform::button_action;
        CHECK(ui_may_consume(ui_event_router_key(platform::key::A, button_action::PRESS)));
        CHECK(ui_may_consume(ui_event_router_key(platform::key::A, button_action::REPEAT)));
        CHECK_FALSE(ui_may_consume(ui_event_router_key(platform::key::A, button_action::RELEASE)));
        CHECK(ui_may_consume(ui_event_router_button(platform::mouse_button::LEFT, button_action::PRESS)));
        CHECK_FALSE(ui_may_consume(ui_event_router_button(platform::mouse_button::LEFT, button_action::RELEASE)));
        CHECK(ui_may_consume(ui_event_router_pad(platform::gamepad_button::A, button_action::PRESS)));
        CHECK_FALSE(ui_may_consume(ui_event_router_pad(platform::gamepad_button::A, button_action::RELEASE)));
        CHECK(ui_may_consume(platform::event(platform::text_event{.codepoint = 'a'})));
        CHECK(ui_may_consume(platform::event(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 1.0f)})));

        // Level events, connections and window events always reach the input state.
        CHECK_FALSE(ui_may_consume(platform::event(platform::mouse_move_event{.position = math::vec2(4.0f)})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::gamepad_axis_event{})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::cursor_enter_event{.entered = true})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::gamepad_connection_event{.connected = true})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::framebuffer_resized_event{.width = 8, .height = 8})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::focus_event{.focused = false})));
        CHECK_FALSE(ui_may_consume(platform::event(platform::close_event{})));
    }

    TEST_CASE("game_ui_surface - the default window surface is not empty, a hidden one is") {
        const game_ui_surface surface = {};
        CHECK(surface.mode == game_ui_surface_mode::WINDOW);
        CHECK_FALSE(surface.is_empty());
        CHECK(surface.to_surface(math::vec2(3.0f, 7.0f)) == math::vec2(3.0f, 7.0f));

        const game_ui_surface hidden = game_ui_surface::hidden();
        CHECK(hidden.mode == game_ui_surface_mode::HIDDEN);
        CHECK(hidden.is_empty());
        CHECK(hidden != surface);

        // A picture is empty until it has both an area in the window and a size in pixels.
        game_ui_surface picture = surface;
        picture.mode = game_ui_surface_mode::PICTURE;
        CHECK(picture.is_empty());
        picture.windowRect = math::rect{math::vec2(0.0f), math::vec2(4.0f, 2.0f)};
        CHECK(picture.is_empty());
        picture.surfaceSize = math::vec2(8.0f, 4.0f);
        CHECK_FALSE(picture.is_empty());
    }

    TEST_CASE("game_ui_surface - the picture's target defaults to the swapchain and a host's target is kept") {
        const game_ui_surface window = {};
        CHECK(window.pictureTarget == 0);
        CHECK(game_ui_surface::hidden().pictureTarget == 0);

        const math::rect picture{math::vec2(0.0f), math::vec2(320.0f, 180.0f)};
        game_ui_surface surface = make_game_ui_surface(picture, math::vec2(640.0f, 360.0f));
        CHECK(surface.pictureTarget == 0);
        const game_ui_surface swapchain = surface;
        // The host names the target it renders the picture into; the target is part of the surface's identity.
        surface.pictureTarget = (u64{1} << 32) | u64{7};
        CHECK(surface != swapchain);
        CHECK_FALSE(surface.is_empty());
        CHECK(surface.to_surface(picture.max) == swapchain.to_surface(picture.max));
    }

    TEST_CASE("make_game_ui_surface - maps the picture's corners to the origin and the surface size") {
        // A picture at (100, 50) drawn 400 x 300 in window coordinates on a 600 x 450 pixel target (150 %).
        const math::rect picture{math::vec2(100.0f, 50.0f), math::vec2(500.0f, 350.0f)};
        const game_ui_surface surface = make_game_ui_surface(picture, math::vec2(600.0f, 450.0f));
        CHECK(surface.mode == game_ui_surface_mode::PICTURE);
        CHECK_FALSE(surface.is_empty());
        CHECK(surface.windowRect == picture);
        CHECK(surface.surfaceSize == math::vec2(600.0f, 450.0f));
        const math::vec2 topLeft = surface.to_surface(picture.min);
        const math::vec2 bottomRight = surface.to_surface(picture.max);
        const math::vec2 middle = surface.to_surface(picture.center());
        CHECK(topLeft.x == doctest::Approx(0.0f));
        CHECK(topLeft.y == doctest::Approx(0.0f));
        CHECK(bottomRight.x == doctest::Approx(600.0f));
        CHECK(bottomRight.y == doctest::Approx(450.0f));
        CHECK(middle.x == doctest::Approx(300.0f));
        CHECK(middle.y == doctest::Approx(225.0f));
    }

    TEST_CASE("make_game_ui_surface - a picture or target without area gives a hidden surface") {
        const math::rect picture{math::vec2(10.0f), math::vec2(110.0f, 60.0f)};
        const game_ui_surface hidden = game_ui_surface::hidden();
        CHECK(make_game_ui_surface(picture, math::vec2(0.0f)) == hidden);
        CHECK(make_game_ui_surface(picture, math::vec2(200.0f, 0.0f)) == hidden);
        const math::rect noWidth{math::vec2(10.0f), math::vec2(10.0f, 60.0f)};
        CHECK(make_game_ui_surface(noWidth, math::vec2(8.0f)) == hidden);
        CHECK(make_game_ui_surface(math::rect{math::vec2(10.0f), math::vec2(5.0f)}, math::vec2(8.0f)) == hidden);
        const f32 infinity = std::numeric_limits<f32>::infinity();
        CHECK(make_game_ui_surface(math::rect{math::vec2(0.0f), math::vec2(infinity)}, math::vec2(8.0f)) == hidden);
        CHECK(make_game_ui_surface(picture, math::vec2(infinity, 8.0f)) == hidden);
        CHECK(make_game_ui_surface(picture, math::vec2(0.0f)).is_empty());
    }

    TEST_CASE("ui_event_router - without a router every event reaches the input state and the flags stay NONE") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);
        const u64 appliedBefore = input.stats().eventsApplied;

        window.push_event(ui_event_router_key(platform::key::W, platform::button_action::PRESS));
        window.push_event(ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::PRESS));
        window.push_event(platform::event(platform::text_event{.codepoint = 'w'}));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.stats().eventsApplied == appliedBefore + 3);
        CHECK(input.snapshot().is_key_pressed(platform::key::W));
        CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        CHECK(input.snapshot().textCount == 1);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        app.shutdown();
    }

    TEST_CASE("ui_event_router - a consumed press never reaches the input state") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        router.mConsumeAll = true;
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.current_ui_event_router() == &router);
        ui_event_router_settle_startup(app, router);
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);
        const u64 appliedBefore = input.stats().eventsApplied;

        window.push_event(ui_event_router_key(platform::key::SPACE, platform::button_action::PRESS));
        window.push_event(ui_event_router_key(platform::key::SPACE, platform::button_action::REPEAT));
        window.push_event(ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::PRESS));
        window.push_event(ui_event_router_pad(platform::gamepad_button::A, platform::button_action::PRESS));
        window.push_event(platform::event(platform::text_event{.codepoint = ' '}));
        window.push_event(platform::event(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 2.0f)}));
        CONJURE_REQUIRE_OK(app.step_frame());

        CHECK(router.mRouted.size() == 6);
        CHECK(input.stats().eventsApplied == appliedBefore);
        const platform::input_state &snapshot = input.snapshot();
        CHECK_FALSE(snapshot.is_key_down(platform::key::SPACE));
        CHECK_FALSE(snapshot.is_mouse_button_down(platform::mouse_button::LEFT));
        CHECK_FALSE(snapshot.gamepad(0).is_down(platform::gamepad_button::A));
        CHECK(snapshot.textCount == 0);
        CHECK(snapshot.scrollDelta == math::vec2(0.0f));

        // An answer of false lets the same press through.
        router.mConsumeAll = false;
        window.push_event(ui_event_router_key(platform::key::SPACE, platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_key_pressed(platform::key::SPACE));
        app.shutdown();
    }

    TEST_CASE("frame_loop - a press or a scroll in a bar beside a framed picture reaches neither UI nor input") {
        testing::fake_ui_router router = {};
        engine_config config = engine_test::inline_config();
        REQUIRE(config.window.width == 1280);
        REQUIRE(config.window.height == 720);
        config.window.aspectRatio = aspect_ratio{4, 3};         // 960 x 720, 160 pixels of bar on either side
        application app(engine_test::make_desc(config));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);
        const auto move = [](f32 x) {
            return platform::event(platform::mouse_move_event{.position = math::vec2(x, 300.0f)});
        };
        const platform::event press =
          ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::PRESS);
        const platform::event release =
          ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::RELEASE);
        const platform::event scroll =
          platform::event(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 2.0f)});

        for (const f32 bar : {0.0f, 159.0f, 1120.0f, 1279.0f}) {
            CAPTURE(bar);
            router.clear();
            window.push_event(move(bar));
            window.push_event(press);
            window.push_event(scroll);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(router.mRouted.size() == 1);                  // the move
            CHECK(input.snapshot().mousePosition.x == bar);
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            CHECK(input.snapshot().scrollDelta == math::vec2(0.0f));
            window.push_event(release);
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        for (const f32 picture : {160.0f, 1119.0f}) {
            CAPTURE(picture);
            window.push_event(move(picture));
            window.push_event(press);
            window.push_event(scroll);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
            CHECK(input.snapshot().scrollDelta == math::vec2(0.0f, 2.0f));
            // A drag that ends over a bar ends.
            window.push_event(move(1200.0f));
            window.push_event(release);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(input.snapshot().is_mouse_button_released(platform::mouse_button::LEFT));
        }

        // A game that holds the cursor gets its presses wherever the cursor is said to be.
        for (const platform::cursor_mode mode : {platform::cursor_mode::DISABLED, platform::cursor_mode::CAPTURED}) {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(mode));
            window.push_event(move(10.0f));
            window.push_event(press);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
            window.push_event(release);
            CONJURE_REQUIRE_OK(app.step_frame());
        }

        // Where the held cursor was said to be is no place in the window: a click once the game lets it go counts.
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        window.push_event(move(-500.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
        window.push_event(press);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        app.shutdown();
    }

    TEST_CASE("frame_loop - a host's framed picture has the same bars, a picture without them drops nothing") {
        // The editor's Game panel, which shows the picture somewhere in the editor's window.
        engine_config config = engine_test::inline_config();
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);
        const platform::event press =
          ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::PRESS);
        const platform::event release =
          ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::RELEASE);
        game_picture picture = {
          .windowRect = math::rect{math::vec2(300.0f, 100.0f), math::vec2(500.0f, 300.0f)},
          .pixels = math::uvec2(400, 400),
        };
        // The pointer reaches 'x' and presses in the same frame.
        const auto pressed_at = [&](f32 x) {
            window.push_event(platform::event(platform::mouse_move_event{.position = math::vec2(x, 200.0f)}));
            window.push_event(press);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(input.snapshot().mousePosition.x == x);
            const bool pressed = input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT);
            window.push_event(release);
            CONJURE_REQUIRE_OK(app.step_frame());
            return pressed;
        };
        app.set_game_picture(picture);
        CHECK(pressed_at(250.0f));
        picture.framed = true;
        app.set_game_picture(picture);
        CHECK_FALSE(pressed_at(250.0f));
        CHECK(pressed_at(300.0f));
        CHECK(pressed_at(499.0f));
        CHECK_FALSE(pressed_at(500.0f));
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        CHECK(pressed_at(250.0f));
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
        picture.framed = false;
        app.set_game_picture(picture);
        CHECK(pressed_at(250.0f));
        app.shutdown();
    }

    TEST_CASE("ui_event_router - releases and level events reach the input state even when the router consumes them") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);

        // Pressed while the UI lets them through: a key, a mouse button and a pad button held from before a menu.
        window.push_event(platform::event(platform::gamepad_connection_event{.gamepadIndex = 0, .connected = true}));
        window.push_event(ui_event_router_key(platform::key::W, platform::button_action::PRESS));
        window.push_event(ui_event_router_button(platform::mouse_button::RIGHT, platform::button_action::PRESS));
        window.push_event(ui_event_router_pad(platform::gamepad_button::B, platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(input.snapshot().is_key_down(platform::key::W));
        REQUIRE(input.snapshot().is_mouse_button_down(platform::mouse_button::RIGHT));
        REQUIRE(input.snapshot().gamepad(0).is_down(platform::gamepad_button::B));

        // Now the router claims everything: the releases and the levels still arrive.
        router.mConsumeAll = true;
        router.mRouted.clear();
        platform::gamepad_axis_event stick = {};
        stick.gamepadIndex = 0;
        stick.axis = platform::gamepad_axis::LEFT_X;
        stick.value = 0.75f;
        window.push_event(ui_event_router_key(platform::key::W, platform::button_action::RELEASE));
        window.push_event(ui_event_router_button(platform::mouse_button::RIGHT, platform::button_action::RELEASE));
        window.push_event(ui_event_router_pad(platform::gamepad_button::B, platform::button_action::RELEASE));
        window.push_event(platform::event(platform::mouse_move_event{.position = math::vec2(40.0f, 30.0f)}));
        window.push_event(platform::event(stick));
        window.push_event(platform::event(platform::cursor_enter_event{.entered = false}));
        window.push_event(platform::event(platform::gamepad_connection_event{.gamepadIndex = 1, .connected = true}));
        CONJURE_REQUIRE_OK(app.step_frame());

        CHECK(router.mRouted.size() == 7);
        const platform::input_state &snapshot = input.snapshot();
        CHECK(snapshot.is_key_released(platform::key::W));
        CHECK_FALSE(snapshot.is_key_down(platform::key::W));
        CHECK(snapshot.is_mouse_button_released(platform::mouse_button::RIGHT));
        CHECK_FALSE(snapshot.is_mouse_button_down(platform::mouse_button::RIGHT));
        CHECK(snapshot.gamepad(0).is_released(platform::gamepad_button::B));
        CHECK(snapshot.mousePosition == math::vec2(40.0f, 30.0f));
        CHECK(snapshot.gamepad(0).axis(platform::gamepad_axis::LEFT_X) == doctest::Approx(0.75f));
        CHECK_FALSE(snapshot.cursorInWindow);
        CHECK(snapshot.gamepad(1).connected);
        app.shutdown();
    }

    TEST_CASE("ui_event_router - a claimed cursor moves without a delta spike and a claimed stick returns to 0") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        router.mConsumeAll = true;
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);

        // The first report places the cursor; the pad connects.
        window.push_event(platform::event(platform::gamepad_connection_event{.gamepadIndex = 0, .connected = true}));
        window.push_event(platform::event(platform::mouse_move_event{.position = math::vec2(10.0f, 10.0f)}));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(input.snapshot().gamepad(0).connected);
        REQUIRE(input.snapshot().mousePosition == math::vec2(10.0f, 10.0f));

        // Over a HUD button the UI claims every move: each frame's delta is that frame's movement.
        platform::gamepad_axis_event stick = {};
        stick.gamepadIndex = 0;
        stick.axis = platform::gamepad_axis::LEFT_Y;
        stick.value = -0.5f;
        window.push_event(platform::event(platform::mouse_move_event{.position = math::vec2(25.0f, 14.0f)}));
        window.push_event(platform::event(stick));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().mousePosition == math::vec2(25.0f, 14.0f));
        CHECK(input.snapshot().mouseDelta == math::vec2(15.0f, 4.0f));
        CHECK(input.snapshot().gamepad(0).axis(platform::gamepad_axis::LEFT_Y) == doctest::Approx(-0.5f));

        stick.value = 0.0f;
        window.push_event(platform::event(platform::mouse_move_event{.position = math::vec2(20.0f, 20.0f)}));
        window.push_event(platform::event(stick));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().mousePosition == math::vec2(20.0f, 20.0f));
        CHECK(input.snapshot().mouseDelta == math::vec2(-5.0f, 6.0f));
        CHECK(input.snapshot().gamepad(0).axis(platform::gamepad_axis::LEFT_Y) == 0.0f);
        CHECK(router.mRouted.size() == 6);
        app.shutdown();
    }

    TEST_CASE("ui_event_router - the flags settle once per frame after the last pumped event") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        platform::null_backend &window = ui_event_router_window(app);

        router.mFlags = ui_capture_flags::POINTER | ui_capture_flags::KEYBOARD;
        window.push_event(ui_event_router_key(platform::key::A, platform::button_action::PRESS));
        window.push_event(ui_event_router_key(platform::key::A, platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(router.mRoutedAtSettle.size() == 1);
        CHECK(router.mRoutedAtSettle.back() == router.mRouted.size());
        CHECK(router.mRouted.size() == 2);
        CHECK(app.ui_capture() == (ui_capture_flags::POINTER | ui_capture_flags::KEYBOARD));

        // A frame without events settles too, with what the router says now.
        router.mFlags = ui_capture_flags::GAMEPAD;
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(router.mRoutedAtSettle.size() == 2);
        CHECK(app.ui_capture() == ui_capture_flags::GAMEPAD);

        // Removing the router drops its flags at once and keeps them NONE.
        app.set_ui_event_router(nullptr);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK(router.mRoutedAtSettle.size() == 2);
        app.shutdown();
    }

    TEST_CASE("ui_event_router - a router that removes itself while routing sees no later event") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        router.mConsumeAll = true;
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        router.mRemoveFrom = &app;
        platform::null_backend &window = ui_event_router_window(app);
        const platform::input &input = ui_event_router_input(app);

        window.push_event(ui_event_router_key(platform::key::Q, platform::button_action::PRESS));
        window.push_event(ui_event_router_key(platform::key::E, platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(router.mRouted.size() == 1);
        CHECK(router.mRoutedAtSettle.empty());
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK_FALSE(input.snapshot().is_key_down(platform::key::Q));
        CHECK(input.snapshot().is_key_pressed(platform::key::E));
        app.shutdown();
    }

    TEST_CASE("ui_event_router - a router that removes itself while settling leaves the flags NONE") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        router.mFlags = ui_capture_flags::POINTER;
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        REQUIRE(app.ui_capture() == ui_capture_flags::POINTER);

        router.mRemoveOnSettle = &app;
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(router.mRoutedAtSettle.size() == 1);
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        app.shutdown();
    }

    TEST_CASE("ui_event_router - shutdown removes the router and its flags") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        router.mFlags = ui_capture_flags::POINTER;
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.ui_capture() == ui_capture_flags::POINTER);
        app.shutdown();
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
    }

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    TEST_CASE("ui_event_router - events the ImGui layer captures never reach the router") {
        testing::fake_ui_router router = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        imgui_layer *layer = static_cast<imgui_layer *>(app.layers().push_overlay(std::make_unique<imgui_layer>()));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        ui_event_router_settle_startup(app, router);
        platform::null_backend &window = ui_event_router_window(app);

        // What NewFrame leaves set while an editor text field or a window under the cursor holds capture; the next
        // frame's pump runs before its NewFrame.
        REQUIRE(layer->context() != nullptr);
        ImGui::SetCurrentContext(layer->context());
        ImGui::GetIO().WantCaptureKeyboard = true;
        ImGui::GetIO().WantCaptureMouse = true;
        window.push_event(ui_event_router_key(platform::key::A, platform::button_action::PRESS));
        window.push_event(ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::PRESS));
        window.push_event(ui_event_router_key(platform::key::A, platform::button_action::RELEASE));
        window.push_event(ui_event_router_button(platform::mouse_button::LEFT, platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());

        CHECK_FALSE(router.saw("action=PRESS"));
        CHECK(router.mRouted.size() == 2);
        CHECK(router.saw("key_event"));
        CHECK(router.saw("mouse_button_event"));
        app.shutdown();
    }
#endif
}
