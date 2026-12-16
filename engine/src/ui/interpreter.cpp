#include "ui/capability_table.h"
#include "ui/runtime_parts.h"

#include <algorithm>
#include <iterator>

namespace conjure::ui::detail {

    namespace {

        // Subscriptions in the order they were made.
        constexpr auto interpreter_by_order = [](const auto *left, const auto *right) {
            return left->order < right->order;
        };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // event_queue

    subscription_handle event_queue::subscribe(const subscription_desc &desc, context_id context) {
        const core::slot_key key = mSubscriptions.emplace(subscription_record{desc, context, mNextOrder++});
        return subscription_handle{key.index, key.generation};
    }

    std::optional<subscription_desc> event_queue::unsubscribe(subscription_handle subscription) {
        const core::slot_key key = {subscription.index, subscription.generation};
        const subscription_record *record = mSubscriptions.find(key);
        if (record == nullptr) {
            return std::nullopt;
        }
        const subscription_desc ended = record->desc;
        mSubscriptions.erase(key);
        return ended;
    }

    void event_queue::release_instance(instance_handle instance) {
        mMatches.clear();
        for (const auto &entry : mSubscriptions) {
            if (entry.value().desc.instance == instance) {
                mMatches.push_back(&entry.value());
            }
        }
        std::sort(mMatches.begin(), mMatches.end(), interpreter_by_order);
        for (const subscription_record *record : mMatches) {
            event_delivery released = {};
            released.instance = instance;
            released.managedSlot = record->desc.managedSlot;
            released.managedGeneration = record->desc.managedGeneration;
            released.event = record->desc.event;
            released.context = record->context;
            released.released = true;
            mReleased.push_back(released);
        }
        mMatches.clear();
        for (auto entry = mSubscriptions.begin(); entry != mSubscriptions.end();) {
            entry = entry->value().desc.instance == instance ? mSubscriptions.erase(entry) : std::next(entry);
        }
        std::erase_if(mOccurrences, [instance](const occurrence &queued) { return queued.instance == instance; });
    }

    void event_queue::clear_subscriptions() noexcept {
        mSubscriptions.clear();
        mReleased.clear();
    }

    void event_queue::clear() noexcept {
        mSubscriptions.clear();
        mOccurrences.clear();
        mReleased.clear();
        mDropped = 0;
    }

    void event_queue::raise(const occurrence &raised) {
        if (mOccurrences.size() >= MAX_QUEUED_OCCURRENCES) {
            mOccurrences.erase(mOccurrences.begin());
            ++mDropped;
        }
        mOccurrences.push_back(raised);
    }

    u32 event_queue::take(std::vector<event_delivery> &records, std::vector<std::byte> &payload) {
        records.clear();
        payload.clear();
        records.insert(records.end(), mReleased.begin(), mReleased.end());
        mReleased.clear();
        for (const occurrence &queued : mOccurrences) {
            mMatches.clear();
            for (const auto &entry : mSubscriptions) {
                const subscription_record &record = entry.value();
                if (record.desc.instance == queued.instance && record.desc.event == queued.member) {
                    mMatches.push_back(&record);
                }
            }
            std::sort(mMatches.begin(), mMatches.end(), interpreter_by_order);
            for (const subscription_record *record : mMatches) {
                event_delivery delivery = {};
                delivery.instance = queued.instance;
                delivery.managedSlot = record->desc.managedSlot;
                delivery.managedGeneration = record->desc.managedGeneration;
                delivery.event = queued.member;
                delivery.context = queued.context;
                delivery.method = queued.method;
                delivery.player = queued.player;
                records.push_back(delivery);
            }
        }
        mMatches.clear();
        mOccurrences.clear();
        return static_cast<u32>(records.size());
    }

    u32 event_queue::take_dropped() noexcept {
        const u32 dropped = mDropped;
        mDropped = 0;
        return dropped;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Routes

    u32 run_click_routes(const ui_program &program, u16 node, const occurrence &place, event_queue &events) {
        static_assert(admits(capability_kind::ELEMENT_EVENT, "clicked"), "a click runs routes: the table lists it");
        u32 raised = 0;
        for (const program_route &route : program.routes) {
            if (route.node != node) {
                continue;
            }
            for (const program_action &action : route.actions) {
                switch (action.operation) {
                    case program_action::op::EMIT: {
                        static_assert(admits(capability_kind::ACTION, "emit"), "emit runs: the table lists it");
                        occurrence emitted = place;
                        emitted.member = action.event;
                        emitted.method = change_method::DIRECT;
                        events.raise(emitted);
                        ++raised;
                        break;
                    }
                }
            }
        }
        return raised;
    }
}
