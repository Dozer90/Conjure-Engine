#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"
#include "ui/model/program.h"

#include "conjure/core/containers/slot_map.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <optional>
#include <vector>

// The parts ui_runtime is built from (docs/design/19_ui_system.md 8.5, 8.6, 9.2, 14.3, 16.4): the manager's queue and
// base screen (manager.cpp), and the interpreter's routes with the event queue and subscriptions step 2 reads
// (interpreter.cpp). ui_runtime.cpp owns one of each per context and calls them at steps 1 to 3.

namespace conjure::ui::detail {

    /// <summary>
    /// A context's presentation (16.4) as this build has it: the base screen and the ShowScreen operations queued for
    /// the next step 3. Main thread.
    /// </summary>
    class screen_manager {
        private:
            std::vector<instance_handle> mQueue = {};   // ShowScreen targets in call order; capacity kept
            instance_handle mScreen = {};

        public:
            /// <summary>
            /// Queues ShowScreen. Fails with QUEUE_FULL past MAX_MANAGER_OPERATIONS queued operations.
            /// </summary>
            [[nodiscard]] core::result<void> queue_show_screen(instance_handle instance);

            /// <summary>
            /// Step 3: applies the queued operations in call order and empties the queue; an operation naming an
            /// instance 'context' no longer holds is dropped. Returns the number applied.
            /// </summary>
            u32 apply(const ui_context &context);

            /// <summary>
            /// Drops the queued operations naming a destroyed instance, and the base screen when it was that
            /// instance. Returns true when the base screen changed.
            /// </summary>
            bool forget(instance_handle instance) noexcept;

            /// <summary>
            /// Drops every queued operation and the base screen.
            /// </summary>
            void clear() noexcept;

            /// <summary>
            /// The base screen, or the null handle.
            /// </summary>
            [[nodiscard]] instance_handle screen() const noexcept {
                return mScreen;
            }
    };

    /// <summary>
    /// One raised event waiting for step 2: a declared event a route emitted, or a property's Changed event (8.5).
    /// </summary>
    struct occurrence {
        instance_handle instance = {};
        context_id context = context_id::NONE;
        member_index member = NO_MEMBER;
        change_method method = change_method::INDIRECT;
        u8 player = PLAYER_ANY;
    };

    /// <summary>
    /// A context's subscriptions and the occurrences raised since the last step 2 (8.5, 8.6). Native keeps the
    /// managed slot and generation of each subscription, never a delegate. Main thread.
    /// </summary>
    class event_queue {
        private:
            struct subscription_record {
                subscription_desc desc = {};
                context_id context = context_id::NONE;
                u64 order = 0;                          // subscription order: fan-out follows it
            };

            core::slot_map<subscription_record> mSubscriptions = {};
            std::vector<occurrence> mOccurrences = {};
            std::vector<event_delivery> mReleased = {};
            std::vector<const subscription_record *> mMatches = {};    // one occurrence's subscriptions; scratch
            u64 mNextOrder = 1;
            u32 mDropped = 0;                           // occurrences dropped past the bound since the last report

        public:
            /// <summary>
            /// Adds a subscription (the caller checked the instance and member).
            /// </summary>
            [[nodiscard]] subscription_handle subscribe(const subscription_desc &desc, context_id context);

            /// <summary>
            /// Ends a subscription; returns it, or nothing when it was already gone.
            /// </summary>
            std::optional<subscription_desc> unsubscribe(subscription_handle subscription);

            /// <summary>
            /// An instance was destroyed: its subscriptions end, each leaving a released delivery for the next take,
            /// and its queued occurrences are dropped.
            /// </summary>
            void release_instance(instance_handle instance);

            /// <summary>
            /// Ends every subscription with no released delivery, and drops the released deliveries still waiting: they
            /// name the managed slots of the table the reload tore down. Queued occurrences stay.
            /// </summary>
            void clear_subscriptions() noexcept;

            /// <summary>
            /// Ends every subscription and drops every queued occurrence and released delivery.
            /// </summary>
            void clear() noexcept;

            /// <summary>
            /// Queues an occurrence; past MAX_QUEUED_OCCURRENCES the oldest is dropped and counted.
            /// </summary>
            void raise(const occurrence &raised);

            /// <summary>
            /// Step 2a: the released deliveries, then every occurrence fanned out to the subscriptions live now, in
            /// occurrence order and, for one occurrence, subscription order. Clears 'records' and 'payload' first
            /// (capacity kept) and empties both queues. Returns the number of records.
            /// </summary>
            u32 take(std::vector<event_delivery> &records, std::vector<std::byte> &payload);

            /// <summary>
            /// The occurrences dropped past the bound since the last call, and resets the count.
            /// </summary>
            [[nodiscard]] u32 take_dropped() noexcept;
    };

    /// <summary>
    /// A click on a button node (14.3, 9.2): runs the routes on that node, each emit queueing its declared event with
    /// method DIRECT. Returns the number of occurrences raised.
    /// </summary>
    u32 run_click_routes(
      const ui_program &program,
      u16 node,
      const occurrence &place,
      event_queue &events
    );
}
