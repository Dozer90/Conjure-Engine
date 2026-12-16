#pragma once

#include "conjure/ui/handles.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/platform/event.h"

#include <span>
#include <vector>

// Step 1 for one context (docs/design/19_ui_system.md 4.2, 14.2, D34, D97): pointer events tested against the hit list
// the previous frame's paint built. A left press on a button is consumed and arms it; the release over the same
// button is its click, and the release is never consumed, so no button stays down in the input snapshot. Moves and
// every other event are observed only. Positions are surface pixels: the engine maps window coordinates through the
// GAME surface's transform (14.8) before routing.
//
//   const detail::route_outcome outcome = router.route(event);
//   if (outcome.clicked.is_valid()) { ... run the button's routes ... }
//   return outcome.consumed;
//
//   painter.paint(trees, frame, services, drawData, router.hits());      // step 4.8, then:
//   router.forget_lost_press();

namespace conjure::ui::detail {

    /// <summary>
    /// One painted element (14.2): its pixel rectangle, and the button a press on it runs, null for none (a label on
    /// a button runs the button).
    /// </summary>
    struct hit_entry {
        math::rect rect = {};
        element_handle element = {};
        element_handle target = {};
    };

    /// <summary>
    /// The elements paint drew, in paint order; tested topmost first. Keeps its capacity.
    /// </summary>
    class hit_list {
        private:
            std::vector<hit_entry> mEntries = {};

        public:
            void clear() noexcept {
                mEntries.clear();
            }

            void add(const hit_entry &entry) {
                mEntries.push_back(entry);
            }

            [[nodiscard]] std::span<const hit_entry> entries() const noexcept {
                return mEntries;
            }

            /// <summary>
            /// The topmost entry containing 'point', or nullptr.
            /// </summary>
            [[nodiscard]] const hit_entry *topmost_at(math::vec2 point) const noexcept;
    };

    /// <summary>
    /// What step 1 did with one event.
    /// </summary>
    struct route_outcome {
        element_handle clicked = {};        // the button a release completed a click on, or null
        bool consumed = false;              // the event stops here (a press a button took)
    };

    /// <summary>
    /// A context's pointer state and hit list. Main thread.
    /// </summary>
    class input_router {
        private:
            hit_list mHits = {};
            math::vec2 mPointer = math::vec2(0.0f);
            element_handle mPressed = {};
            bool mPointerInside = false;

        public:
            [[nodiscard]] hit_list &hits() noexcept {
                return mHits;
            }

            [[nodiscard]] const hit_list &hits() const noexcept {
                return mHits;
            }

            /// <summary>
            /// Routes one event (positions in surface pixels).
            /// </summary>
            [[nodiscard]] route_outcome route(const platform::event &event) noexcept;

            /// <summary>
            /// True while the pointer is over an element a press would run (UI.CapturesPointer, 4.2).
            /// </summary>
            [[nodiscard]] bool captures_pointer() const noexcept;

            /// <summary>
            /// The button a press armed and its release has not ended; null for none.
            /// </summary>
            [[nodiscard]] element_handle pressed() const noexcept {
                return mPressed;
            }

            /// <summary>
            /// Forgets an armed press, so its release clicks nothing (the surface emptied, the instance went away).
            /// </summary>
            void cancel_press() noexcept {
                mPressed = {};
            }

            /// <summary>
            /// After paint rebuilt the hit list: forgets an armed press whose button no longer takes the pointer
            /// (hidden, disabled or gone, D97), so its release clicks nothing even if the button is back by then.
            /// </summary>
            void forget_lost_press() noexcept;

        private:
            [[nodiscard]] element_handle target_at_pointer() const noexcept;
    };
}
