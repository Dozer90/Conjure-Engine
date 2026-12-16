#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/fake_ui_router.h"
#include "conjure/testing/headless_engine.h"

#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"

#include <string>
#include <vector>

// fake_ui_router.h: the router cases install in place of the game UI. Its answers come from its members, its calls
// are counted (and recorded while mRecord is set), and it removes itself from an application at its next event or
// while settling, as the pump's removal cases need.

using namespace conjure;
using namespace conjure::testing;

namespace {

    [[nodiscard]] platform::event fake_ui_router_key(platform::key code, platform::button_action action) {
        platform::key_event key = {};
        key.keyCode = code;
        key.action = action;
        return platform::event(key);
    }

    [[nodiscard]] headless_engine_options fake_ui_router_options() {
        headless_engine_options options = {};
        options.enableRenderer = false;
        options.enablePhysics = false;
        options.enableAudio = false;
        return options;
    }
}

TEST_SUITE("testing/fake_ui_router") {

    TEST_CASE("fake_ui_router - records each routed event and answers what the case set") {
        fake_ui_router router = {};
        const platform::event press = fake_ui_router_key(platform::key::A, platform::button_action::PRESS);
        const platform::event release = fake_ui_router_key(platform::key::A, platform::button_action::RELEASE);

        CHECK_FALSE(router.route_event(press));
        router.mConsumeAll = true;
        CHECK(router.route_event(release));
        CHECK(router.mRouteCount == 2);
        REQUIRE(router.mRouted.size() == 2);
        CHECK(router.mRouted[0] == platform::to_string(press));
        CHECK(router.mRouted[1] == platform::to_string(release));
        CHECK(router.saw(platform::to_string(press)));
        CHECK_FALSE(router.saw("no event is spelled like this"));

        CHECK(router.settle_capture_flags() == engine::ui_capture_flags::NONE);
        const engine::ui_capture_flags held = engine::ui_capture_flags::POINTER | engine::ui_capture_flags::KEYBOARD;
        router.mFlags = held;
        CHECK(router.settle_capture_flags() == held);
        CHECK(router.mSettleCount == 2);
        CHECK(router.mRoutedAtSettle == std::vector<usize>{2, 2});
    }

    TEST_CASE("fake_ui_router - clear forgets the calls and keeps the answers") {
        fake_ui_router router = {};
        router.mConsumeAll = true;
        router.mFlags = engine::ui_capture_flags::GAMEPAD;
        (void) router.route_event(fake_ui_router_key(platform::key::B, platform::button_action::PRESS));
        (void) router.settle_capture_flags();

        router.clear();
        CHECK(router.mRouted.empty());
        CHECK(router.mRoutedAtSettle.empty());
        CHECK(router.mRouteCount == 0);
        CHECK(router.mSettleCount == 0);
        CHECK(router.mConsumeAll);
        CHECK(router.mFlags == engine::ui_capture_flags::GAMEPAD);
        CHECK(router.mRecord);
    }

    TEST_CASE("fake_ui_router - with mRecord off it counts every call and allocates nothing") {
        fake_ui_router router = {};
        router.mRecord = false;
        const platform::event press = fake_ui_router_key(platform::key::C, platform::button_action::PRESS);
        CONJURE_CHECK_NO_ALLOCATIONS({
            for (u32 call = 0; call < 64; ++call) {
                (void) router.route_event(press);
                (void) router.settle_capture_flags();
            }
        });
        CHECK(router.mRouteCount == 64);
        CHECK(router.mSettleCount == 64);
        CHECK(router.mRouted.empty());
        CHECK(router.mRoutedAtSettle.empty());
    }

    TEST_CASE("fake_ui_router - removes itself from the application at its next routed event") {
        // Declared before the fixture so it outlives the application; mRecord off, so nothing it holds outlives
        // the fixture's memory check.
        fake_ui_router router = {};
        router.mRecord = false;
        headless_engine fixture(fake_ui_router_options());
        engine::application &app = fixture.application();
        app.set_ui_event_router(&router);
        fixture.step_frames(1);
        CHECK(app.current_ui_event_router() == &router);

        router.mRemoveFrom = &app;
        const u64 frame = fixture.frame_index();
        fixture.input().key(frame, platform::key::D, platform::button_action::PRESS);
        fixture.input().key(frame, platform::key::D, platform::button_action::RELEASE);
        const usize routedBefore = router.mRouteCount;
        fixture.step_frames(1);
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK(router.mRemoveFrom == nullptr);
        // Removed by the press: the release that follows reaches no router.
        CHECK(router.mRouteCount == routedBefore + 1);
    }

    TEST_CASE("fake_ui_router - removes itself from the application while settling") {
        fake_ui_router router = {};
        router.mRecord = false;
        router.mFlags = engine::ui_capture_flags::POINTER;
        headless_engine fixture(fake_ui_router_options());
        engine::application &app = fixture.application();
        app.set_ui_event_router(&router);
        fixture.step_frames(1);
        CHECK(app.ui_capture() == engine::ui_capture_flags::POINTER);

        router.mRemoveOnSettle = &app;
        const usize settledBefore = router.mSettleCount;
        fixture.step_frames(1);
        CHECK(router.mSettleCount == settledBefore + 1);
        CHECK(router.mRemoveOnSettle == nullptr);
        CHECK(app.current_ui_event_router() == nullptr);
        // A router that removes itself while settling leaves the frame's flags NONE.
        CHECK(app.ui_capture() == engine::ui_capture_flags::NONE);
        fixture.step_frames(1);
        CHECK(router.mSettleCount == settledBefore + 1);
    }
}
