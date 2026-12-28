#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/model/program.h"

#include "conjure/core/containers/slot_map.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The parts ui_runtime is built from (docs/design/19_ui_system.md 5.2, 6.3, 8.5, 8.6, 9.2, 14.3, 16.4): the manager's
// queue and base screen (manager.cpp), the interpreter's routes with the event queue and subscriptions step 2 reads
// (interpreter.cpp), and what Game code reaches of an instance's elements with the queue of its writes to them
// (exposed.cpp). ui_runtime.cpp owns them and calls them at steps 1 to 4.

namespace conjure::ui::detail {

    // The live stack paints until publication. The projection also includes the current frame's requests.
    // An expected pop tests the latter, so it cannot accidentally pop the parent of a closing modal.
    class screen_manager {
        public:
            enum class operation : u8 {
                SHOW, PUSH, HIDE, POP
            };

            struct stack {
                std::array<instance_handle, 17> entries = {};   // slot zero is the base, even when empty
                usize count = 1;

                [[nodiscard]] instance_handle top() const noexcept {
                    return entries[count - 1];
                }

                [[nodiscard]] bool contains(instance_handle handle) const noexcept;
                bool hide(instance_handle handle) noexcept;
            };

        private:
            struct request {
                operation what = {};
                instance_handle target = {};
            };

            stack mLive = {};
            stack mProjected = {};
            std::vector<request> mQueue = {};

            static void execute(stack &result, request op) noexcept;

        public:
            [[nodiscard]] bool pending() const noexcept {
                return !mQueue.empty();
            }

            [[nodiscard]] const stack &current() const noexcept {
                return mLive;
            }

            [[nodiscard]] instance_handle screen() const noexcept {
                return mLive.entries[0];
            }

            [[nodiscard]] instance_handle modal() const noexcept {
                return mLive.count > 1 ? mLive.top() : instance_handle{};
            }

            [[nodiscard]] core::result<bool> queue(operation what, instance_handle target);
            u32 apply() noexcept;
            bool forget(instance_handle instance) noexcept;
            void clear() noexcept;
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
        std::optional<std::array<f32, 2>> values = {};  // previous and current for a FLOAT Changed subscription
    };

    /// <summary>
    /// A subscription that ended: its instance and the event's index in the instance's own contract.
    /// </summary>
    struct ended_subscription {
        instance_handle instance = {};
        member_index event = NO_MEMBER;
    };

    /// <summary>
    /// A context's subscriptions and the occurrences raised since the last step 2 (8.5, 8.6). Native keeps the
    /// managed slot and generation of each subscription, never a delegate. Main thread.
    /// </summary>
    class event_queue {
        private:
            struct subscription_record {
                subscription_desc desc = {};            // its event is the subscriber's index, a base's perhaps
                member_index event = NO_MEMBER;         // the same event in the instance's own contract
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
            /// Adds a subscription to 'event' of the instance's own contract (the caller checked it and the instance).
            /// Its deliveries name the event as 'desc' does.
            /// </summary>
            [[nodiscard]] subscription_handle subscribe(
              const subscription_desc &desc,
              member_index event,
              context_id context
            );

            /// <summary>
            /// Ends a subscription; returns it, or nothing when it was already gone.
            /// </summary>
            std::optional<ended_subscription> unsubscribe(subscription_handle subscription);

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
            /// Ends a context's subscriptions with no released delivery, and drops its queued occurrences and the
            /// released deliveries still waiting.
            /// </summary>
            void drop_context(context_id context);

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
    /// A listed member of an exposed element, which has a slot in the store (5.2).
    /// </summary>
    struct element_slot {
        u16 node = PROGRAM_NONE;
        element_member member = element_member::VISIBLE;
    };

    /// <summary>
    /// What Game code reaches of an instance's elements (6.3, 7.1), by node and by member index.
    /// </summary>
    class exposed_elements {
        private:
            struct node_entry {
                u16 firstMember = PROGRAM_NONE;     // the member index of its first listed member, or of the next slot
                u8 listed = 0;                      // a bit for each element_member the contract lists
                u8 bound = 0;                       // and for each that a binding writes
                bool exposed = false;
            };

            std::vector<node_entry> mNodes = {};    // by node; empty when the document exposes none
            std::vector<element_slot> mSlots = {};
            member_index mFirstSlot = 0;            // past the properties

        public:
            /// <summary>
            /// Of no program: nothing is exposed.
            /// </summary>
            exposed_elements() = default;
            explicit exposed_elements(const ui_program &program);

        public:
            [[nodiscard]] bool is_exposed(u16 node) const noexcept {
                return node < mNodes.size() && mNodes[node].exposed;
            }

            /// <summary>
            /// Whether a binding writes the member of an exposed node.
            /// </summary>
            [[nodiscard]] bool is_bound(u16 node, element_member member) const noexcept;

            /// <summary>
            /// The member index of an exposed node's member, or NO_MEMBER for one the contract does not list.
            /// </summary>
            [[nodiscard]] member_index member_of(u16 node, element_member member) const noexcept;

            /// <summary>
            /// The slot with that member index, or nullptr for a property or an event.
            /// </summary>
            [[nodiscard]] const element_slot *slot_of(member_index member) const noexcept;

            /// <summary>
            /// A slot's place among the slots, 0 for the first; the slot at a place and its member index; and how many
            /// slots there are.
            /// </summary>
            [[nodiscard]] usize place_of(member_index member) const noexcept {
                return static_cast<usize>(member) - mFirstSlot;
            }
            [[nodiscard]] const element_slot &slot_at(usize place) const noexcept {
                return mSlots[place];
            }
            [[nodiscard]] usize slot_count() const noexcept {
                return mSlots.size();
            }
            [[nodiscard]] member_index member_at(usize place) const noexcept {
                return static_cast<member_index>(mFirstSlot + place);
            }
    };

    /// <summary>
    /// What Game code wrote of an instance's exposed elements that no slot holds, waiting for step 4.1 (5.2). The last
    /// write of a property stands. It keeps its room, so writes repeated every frame allocate nothing once warm, and an
    /// entry stays where it is, so a text read from the queue lives until its property is written again.
    /// </summary>
    class element_write_queue {
        private:
            struct element_write {
                inline_value inlineValue = {};
                std::string text = {};              // a STRING's
                u16 node = PROGRAM_NONE;
                element_member member = element_member::VISIBLE;
                value_kind kind = value_kind::BOOL;
            };

            std::vector<std::unique_ptr<element_write>> mWrites = {};
            std::vector<u16> mPlaces = {};          // by node and member: its write, or PROGRAM_NONE
            usize mWaiting = 0;                     // the first ones wait; the others keep their room

        public:
            /// <summary>
            /// For the elements of 'nodes' nodes; none by default.
            /// </summary>
            element_write_queue() = default;
            explicit element_write_queue(usize nodes) :
                mPlaces(nodes * ELEMENT_MEMBER_COUNT, PROGRAM_NONE) {}

        public:
            /// <summary>
            /// Adds a write, or replaces the waiting one of the same property. Fails with QUEUE_FULL.
            /// </summary>
            [[nodiscard]] core::result<void> put(u16 node, element_member member, const value_view &value);

            /// <summary>
            /// The value waiting for a property, if one does.
            /// </summary>
            [[nodiscard]] std::optional<value_view> find(u16 node, element_member member) const noexcept;

            /// <summary>
            /// Step 4.1: writes them to the elements in the order of their first write, and empties the queue.
            /// </summary>
            void apply(element_tree &tree);

        private:
            [[nodiscard]] static usize place_index(u16 node, element_member member) noexcept {
                return static_cast<usize>(node) * ELEMENT_MEMBER_COUNT + static_cast<usize>(member);
            }
            [[nodiscard]] static value_view value_of(const element_write &write) noexcept;
    };

    /// <summary>
    /// The node property an exposed element's member writes, and the kind of its values. VALUE, which no node has,
    /// asserts.
    /// </summary>
    [[nodiscard]] node_property node_property_of(element_member member) noexcept;
    [[nodiscard]] value_kind kind_of(element_member member) noexcept;

    /// <summary>
    /// What an element shows for a member it has.
    /// </summary>
    [[nodiscard]] value_view shown_value(const element &shown, element_member member) noexcept;

    /// <summary>
    /// The BINDING_OWNED error for a write to an exposed node's member that a binding of the program writes: it names
    /// the element, the property and what the binding reads.
    /// </summary>
    [[nodiscard]] core::error binding_owned(const ui_program &program, u16 node, element_member member);

    /// <summary>
    /// ui_runtime::find_param and the node of find_element in a program (6.3).
    /// </summary>
    struct node_lookup {
        lookup_status status = lookup_status::NOT_FOUND;
        u16 node = PROGRAM_NONE;
    };
    [[nodiscard]] param_lookup find_exposed_property(const ui_program &program, std::string_view name) noexcept;
    [[nodiscard]] node_lookup find_exposed_node(const ui_program &program, std::string_view path) noexcept;

    /// <summary>
    /// Presentation-only actions, in route order. A route cannot call game code directly.
    /// </summary>
    struct action_sink {
        virtual ~action_sink() = default;
        // Only a successful pop in this route lets the next pop use the projected top.
        virtual void present(const occurrence &place, const program_action &action, bool &popped) = 0;
    };

    /// <summary>
    /// Runs matching routes in document order. An emit inherits the trigger's cause (7.3, 9.2).
    /// </summary>
    u32 run_routes(
      const ui_program &program,
      u16 node,
      const occurrence &place,
      event_queue &events,
      action_sink &sink,
      route_trigger trigger = route_trigger::CLICK
    );
}
