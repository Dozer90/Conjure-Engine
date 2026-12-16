#pragma once

#include "conjure/core/types.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/event.h"

#include <string>
#include <string_view>
#include <vector>

// A stand-in for the game UI in frame step 3 (docs/design/19_ui_system.md 4.2, D34): an engine::ui_event_router that
// records what the pump offered it, consumes every event or none, settles the capture flags a case gives it, and can
// remove itself from inside either call, which is how a case proves the pump survives a router that goes away
// mid-frame. The engine tests of the pump, the bindings' Time cases and any other case that needs a router install
// this one instead of writing their own.
//
//   testing::fake_ui_router router = {};      // declared before the application, so it outlives it
//   router.mFlags = engine::ui_capture_flags::POINTER;
//   app.set_ui_event_router(&router);
//   CONJURE_REQUIRE_OK(app.step_frame());
//   CHECK(app.ui_capture() == engine::ui_capture_flags::POINTER);
//
// The router is main-thread only, as every router is. Recording allocates; a case that measures allocations across
// frames sets mRecord to false and reads mRouteCount and mSettleCount instead.

namespace conjure::engine {
    class application;
}

namespace conjure::testing {

    /// <summary>
    /// A ui_event_router whose answers a case sets through its public members and whose calls a case reads back.
    /// </summary>
    class fake_ui_router final : public engine::ui_event_router {
        public:
            std::vector<std::string> mRouted = {};          // platform::to_string of each routed event, in order
            std::vector<usize> mRoutedAtSettle = {};        // mRouteCount at each settle_capture_flags call
            engine::ui_capture_flags mFlags = engine::ui_capture_flags::NONE;  // what settle_capture_flags reports
            engine::application *mRemoveFrom = nullptr;     // set: removes itself from this application at its next
                                                            // routed event (then clears the member)
            engine::application *mRemoveOnSettle = nullptr; // set: removes itself while settling (then clears it)
            usize mRouteCount = 0;                          // events routed since construction or clear()
            usize mSettleCount = 0;                         // settle_capture_flags calls since then
            bool mConsumeAll = false;                       // route_event's answer for every event
            bool mRecord = true;                            // false: mRouted and mRoutedAtSettle stay as they are,
                                                            // so routing and settling allocate nothing

        public:
            fake_ui_router();
            ~fake_ui_router() override;

            fake_ui_router(const fake_ui_router &) = delete;
            fake_ui_router &operator=(const fake_ui_router &) = delete;

        public:
            /// <summary>
            /// Counts the event (and records it while mRecord is set), removes the router when mRemoveFrom is set,
            /// and answers mConsumeAll.
            /// </summary>
            [[nodiscard]] bool route_event(const platform::event &event) override;

            /// <summary>
            /// Counts the call (and records mRouteCount while mRecord is set), removes the router when
            /// mRemoveOnSettle is set, and answers mFlags.
            /// </summary>
            [[nodiscard]] engine::ui_capture_flags settle_capture_flags() override;

            /// <summary>
            /// True when the text of a recorded event contains 'text' (platform::to_string's spelling).
            /// </summary>
            [[nodiscard]] bool saw(std::string_view text) const;

            /// <summary>
            /// Forgets every routed event and settle and zeroes both counts; the answers (flags, consume, removal
            /// targets, mRecord) are kept.
            /// </summary>
            void clear() noexcept;
    };
}
