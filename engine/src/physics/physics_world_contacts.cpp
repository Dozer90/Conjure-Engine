#include "physics/physics_world_internal.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/log.h"
#include "conjure/core/radix_sort.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace conjure::physics {

namespace {

    [[nodiscard]] constexpr u64 pair_key(u32 bodyA, u32 bodyB) noexcept {
        return (static_cast<u64>(bodyA) << 32) | static_cast<u64>(bodyB);
    }

    [[nodiscard]] constexpr u64 sub_shape_key(const raw_contact &contact) noexcept {
        return (static_cast<u64>(contact.subShapeA) << 32) | static_cast<u64>(contact.subShapeB);
    }

    [[nodiscard]] constexpr u8 kind_order(contact_kind kind) noexcept {
        return static_cast<u8>(kind);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// physics_world

void physics_world::collect_contact_events() {
    state &s = *mState;
    CONJURE_ASSERT(s.is_owner_thread(), "physics_world::collect_contact_events is owner-thread only");
    if (!s.is_owner_thread()) {
        return;
    }
    if (s.contactPhase != contact_phase::COLLECTED_EARLY) {
        s.collect_events();
    }
    s.contactPhase = contact_phase::IDLE;
}

std::span<const contact_event> physics_world::contact_events() const noexcept {
    return mState->events;
}

u64 physics_world::contact_step_end() const noexcept {
    return mState->contactStepEnd;
}

std::span<const std::pair<ecs::entity, ecs::entity>> physics_world::trigger_stays() {
    state &s = *mState;
    CONJURE_ASSERT(s.is_owner_thread(), "physics_world::trigger_stays is owner-thread only");
    if (!s.is_owner_thread() || s.contactPhase != contact_phase::IDLE) {
        return {};
    }

    // A reported transition is in eventKeys. An ended visit can still be waiting for room for its exit.
    s.pairScratch.clear();
    for (const auto &pair : s.activePairs) {
        if (pair.second.trigger && pair.second.subShapePairs != 0) {
            s.pairScratch.push_back(pair.first);
        }
    }
    std::sort(s.pairScratch.begin(), s.pairScratch.end());
    s.triggerStays.clear();
    u32 missed = 0;
    auto event = s.eventKeys.begin();
    for (const u64 key : s.pairScratch) {
        while (event != s.eventKeys.end() && *event < key) {
            ++event;
        }
        if (event != s.eventKeys.end() && *event == key) {
            continue;
        }
        const auto *a = s.row_of_body(static_cast<u32>(key >> 32));
        const auto *b = s.row_of_body(static_cast<u32>(key));
        // An Is Trigger edit can also be waiting to report the old kind's exit.
        if (a != nullptr && b != nullptr && (a->isTrigger || b->isTrigger)) {
            if (s.triggerStays.size() < s.settings.maxContactEventsPerStep) {
                s.triggerStays.emplace_back(a->entity, b->entity);
            } else {
                ++missed;
            }
        }
    }
    if (missed != 0 && !s.staysCounted) {
        s.staysCounted = true;
        s.stats.droppedContactEvents += missed;
        if (s.triggerStayWarnings.should_log()) {
            CONJURE_LOG_WARN(LOG_PHYSICS, "{} trigger stays dropped. Raise maxContactEventsPerStep.", missed);
        }
    }
    return s.triggerStays;
}


/*===========================================================================*/
/*===========================================================================*/
// state

void physics_world::state::emit_stay(const contact_event &event, u64 key) {
    if (events.size() >= settings.maxContactEventsPerStep) {
        ++stats.droppedContactEvents;
        if (eventBufferWarnings.should_log()) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "contact event buffer full ({}); raise physics_settings::maxContactEventsPerStep",
              settings.maxContactEventsPerStep
            );
        }
        return;
    }
    stayEventIndices.push_back(static_cast<u32>(events.size()));
    events.push_back(event);
    eventKeys.push_back(key);
}

bool physics_world::state::reserve_transitions(u32 count) {
    const usize capacity = settings.maxContactEventsPerStep;
    usize room = capacity > events.size() ? capacity - events.size() : 0;
    if (room + stayEventIndices.size() < count) {
        // Every event of this collect is an ENTER or an EXIT already. The caller's pair keeps its state, and
        // a later collect reports what this one could not, unless the contact is over or has begun again by
        // then (the module README, "The contact budget").
        ++stats.droppedContactEvents;
        if (eventBufferWarnings.should_log()) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "contact event buffer full ({}), an ENTER or EXIT is reported late; raise "
              "physics_settings::maxContactEventsPerStep",
              settings.maxContactEventsPerStep
            );
        }
        return false;
    }
    while (room < count) {
        // The STAY emitted last goes. Whatever follows it in the buffer is an ENTER or an EXIT, so the last
        // event can take its place without moving another STAY.
        const u32 index = stayEventIndices.back();
        stayEventIndices.pop_back();
        const usize last = events.size() - 1;
        if (index != last) {
            events[index] = events[last];
            eventKeys[index] = eventKeys[last];
        }
        events.pop_back();
        eventKeys.pop_back();
        eventsUnordered = true;
        ++stats.droppedContactEvents;
        ++room;
    }
    return true;
}

void physics_world::state::emit_transition(const contact_event &event, u64 key) {
    CONJURE_ASSERT(events.size() < settings.maxContactEventsPerStep, "emit_transition without reserved room");
    events.push_back(event);
    eventKeys.push_back(key);
}

void physics_world::state::emit_pending_exits() {
    // Nothing else is in the buffer yet, so once one exit finds no room none of the later ones does. The
    // refusal counted that one and logged; the ones behind it are counted without another WARN, so the
    // limit on the WARN counts steps, not waiting exits.
    usize sent = 0;
    while (sent < pendingExits.size() && reserve_transitions(1)) {
        emit_transition(pendingExits[sent], pendingExitKeys[sent]);
        eventsUnordered = true;
        ++sent;
    }
    const usize waiting = pendingExits.size() - sent;
    if (waiting > 1) {
        stats.droppedContactEvents += static_cast<u32>(waiting - 1);
    }
    pendingExits.erase(pendingExits.begin(), pendingExits.begin() + static_cast<std::ptrdiff_t>(sent));
    pendingExitKeys.erase(pendingExitKeys.begin(), pendingExitKeys.begin() + static_cast<std::ptrdiff_t>(sent));
}

void physics_world::state::order_repeated_records(usize first, usize last) {
    usize groupStart = first;
    while (groupStart < last) {
        const u64 parts = sub_shape_key(rawMerged[sortValues[groupStart]]);
        usize groupEnd = groupStart + 1;
        while (groupEnd < last && sub_shape_key(rawMerged[sortValues[groupEnd]]) == parts) {
            ++groupEnd;
        }
        if (groupEnd - groupStart > 1) {
            // Body pair and sub-shape pair are equal here, so what is left of the order is the rank, the kind
            // and the values. The salt only tells body pairs apart.
            std::sort(
              sortValues.begin() + static_cast<std::ptrdiff_t>(groupStart),
              sortValues.begin() + static_cast<std::ptrdiff_t>(groupEnd),
              [this](u32 a, u32 b) { return ranks_before(rawMerged[a], rawMerged[b], 0); }
            );
        }
        groupStart = groupEnd;
    }
}

bool physics_world::state::contact_is_live(u32 bodyA, u32 bodyB, bool liveRecord) const {
    if (liveRecord && settings.collisionSteps <= 1) {
        return true;
    }
    return physicsSystem->WereBodiesInContact(JPH::BodyID(bodyA), JPH::BodyID(bodyB));
}

void physics_world::state::sweep_pairs(bool countsSuspect) {
    pairScratch.clear();
    for (auto &pair : activePairs) {
        const u32 bodyA = static_cast<u32>(pair.first >> 32);
        const u32 bodyB = static_cast<u32>(pair.first & 0xFFFFFFFFu);
        if (contact_is_live(bodyA, bodyB, pair.second.liveStamp == contactStamp)) {
            if (countsSuspect || pair.second.approximate) {
                // A pair that touches again before its late exit continues the same visit.
                if (pair.second.subShapePairs == 0) {
                    pair.second.deferredStepEnd = 0;
                }
                pair.second.set_approximate(true);
            }
            continue;
        }
        pairScratch.push_back(pair.first);
    }
    // By key, so which exits are reported first when room is short does not depend on the table's layout.
    std::sort(pairScratch.begin(), pairScratch.end());
    for (const u64 key : pairScratch) {
        const auto found = activePairs.find(key);
        const body_record *rowA = row_of_body(static_cast<u32>(key >> 32));
        const body_record *rowB = row_of_body(static_cast<u32>(key & 0xFFFFFFFFu));
        if (rowA == nullptr || rowB == nullptr) {
            untrack_pair(key);
            continue;
        }
        if (!reserve_transitions(1)) {
            found->second.deferredStepEnd = found->second.transition_step(contactStepEnd);
            found->second.set_approximate(false);
            contactSweepDue = true;
            continue;
        }
        contact_event exit = {};
        exit.stepEnd = found->second.transition_step(contactStepEnd);
        exit.a = rowA->entity;
        exit.b = rowB->entity;
        exit.layerA = rowA->layer;
        exit.layerB = rowB->layer;
        exit.kind = found->second.trigger ? contact_kind::TRIGGER_EXIT : contact_kind::EXIT;
        emit_transition(exit, key);
        eventsUnordered = true;
        untrack_pair(key);
    }
    pairScratch.clear();
}

void physics_world::state::track_pair(u64 key, const contact_pair_state &pairState) {
    if (!activePairs.try_emplace(key, pairState).second) {
        return;
    }
    ++pairTableEdits;
    for (const u32 body : {static_cast<u32>(key >> 32), static_cast<u32>(key & 0xFFFFFFFFu)}) {
        body_record *row = row_of_body(body);
        if (row != nullptr) {
            ++row->activePairCount;
        }
    }
}

void physics_world::state::untrack_pair(u64 key) {
    if (!activePairs.erase(key)) {
        return;
    }
    ++pairTableEdits;
    for (const u32 body : {static_cast<u32>(key >> 32), static_cast<u32>(key & 0xFFFFFFFFu)}) {
        body_record *row = row_of_body(body);
        if (row != nullptr && row->activePairCount > 0) {
            --row->activePairCount;
        }
    }
}

void physics_world::state::synthesise_exits(const body_record &row) {
    if (row.activePairCount == 0) {
        return;
    }
    destroyed_body gone = {};
    gone.body = row.bodyId.GetIndexAndSequenceNumber();
    gone.layer = row.layer;
    gone.entity = row.entity;
    destroyedBodies.push_back(gone);
}

void physics_world::state::flush_destroyed_pairs() {
    if (destroyedBodies.empty()) {
        return;
    }
    if (activePairs.empty()) {
        destroyedBodies.clear();
        return;
    }
    std::sort(destroyedBodies.begin(), destroyedBodies.end(), [](const destroyed_body &a, const destroyed_body &b) {
        return a.body < b.body;
    });
    const auto destroyed = [this](u32 body) -> const destroyed_body * {
        const auto found = std::lower_bound(
          destroyedBodies.begin(),
          destroyedBodies.end(),
          body,
          [](const destroyed_body &entry, u32 value) { return entry.body < value; }
        );
        return found != destroyedBodies.end() && found->body == body ? &*found : nullptr;
    };
    pairScratch.clear();
    for (const auto &pair : activePairs) {
        const u32 bodyA = static_cast<u32>(pair.first >> 32);
        const u32 bodyB = static_cast<u32>(pair.first & 0xFFFFFFFFu);
        if (destroyed(bodyA) != nullptr || destroyed(bodyB) != nullptr) {
            pairScratch.push_back(pair.first);
        }
    }
    // By key, so the order of the exits does not depend on the table's layout.
    std::sort(pairScratch.begin(), pairScratch.end());
    for (const u64 key : pairScratch) {
        const u32 bodyA = static_cast<u32>(key >> 32);
        const u32 bodyB = static_cast<u32>(key & 0xFFFFFFFFu);
        contact_event event = {};
        const contact_pair_state &pair = activePairs.find(key)->second;
        event.stepEnd = pair.transition_step(contactStepEnd);
        event.kind = pair.trigger ? contact_kind::TRIGGER_EXIT : contact_kind::EXIT;
        if (const destroyed_body *gone = destroyed(bodyA); gone != nullptr) {
            event.a = gone->entity;
            event.layerA = gone->layer;
        } else if (const body_record *row = row_of_body(bodyA); row != nullptr) {
            event.a = row->entity;
            event.layerA = row->layer;
        }
        if (const destroyed_body *gone = destroyed(bodyB); gone != nullptr) {
            event.b = gone->entity;
            event.layerB = gone->layer;
        } else if (const body_record *row = row_of_body(bodyB); row != nullptr) {
            event.b = row->entity;
            event.layerB = row->layer;
        }
        if (pendingExits.size() >= pendingExits.capacity()) {
            ++stats.droppedContactEvents;
        } else {
            pendingExits.push_back(event);
            pendingExitKeys.push_back(key);
        }
        untrack_pair(key);
    }
    pairScratch.clear();
    destroyedBodies.clear();
}

void physics_world::state::collect_events() {
    // First of all: a record of a destroyed body's pair must find the pair gone, with its exit made.
    flush_destroyed_pairs();
    // A change back to a trigger may leave no raw record (a continuing sensor is silent). Cancel the
    // old change's date even then. Only a refused change of kind needs this pass over tracked pairs.
    if (retryKindChange) {
        retryKindChange = false;
        for (auto &[key, pair] : activePairs) {
            if (pair.deferredStepEnd == 0 || pair.subShapePairs == 0) {
                continue;
            }
            const u32 bodyA = static_cast<u32>(key >> 32);
            const u32 bodyB = static_cast<u32>(key & 0xFFFFFFFFu);
            const body_record *a = row_of_body(bodyA);
            const body_record *b = row_of_body(bodyB);
            if (a != nullptr && b != nullptr && (a->isTrigger || b->isTrigger) == pair.trigger
                && contact_is_live(bodyA, bodyB, false)) {
                pair.deferredStepEnd = 0;
            } else {
                retryKindChange = true;
            }
        }
    }
    ++contactStamp;
    staysCounted = false;
    stayEventIndices.clear();
    eventsUnordered = false;
    const bool sweepDue = contactSweepDue;
    contactSweepDue = false;
    bool untrackedLeft = false;

    // 1. The records of every slot, or the ones that rank first when the step made more than the budget
    // holds. The exits of destroyed bodies are older than anything this step made and go first.
    contacts.merge_into(rawMerged);
    stats.droppedContactEvents += contacts.slot_drop_count();
    const u32 budgetDrops = contacts.budget_drop_count();
    const u32 transitionDrops = contacts.transition_drop_count();
    if (transitionDrops != 0) {
        contacts.retry_trigger_changes();
    }
    // A pair the table does not hold began in this step, and all its ADDED and REMOVED records are here,
    // unless an earlier step left a pair out (contactsUntracked) or this one dropped such a record.
    const bool startsExact = !contactsUntracked && transitionDrops == 0;
    if (budgetDrops > 0) {
        stats.droppedContactEvents += budgetDrops;
        if (contactBufferWarnings.should_log()) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "{} contact records dropped; raise physics_settings::maxContactEventsPerStep ({})",
              budgetDrops,
              settings.maxContactEventsPerStep
            );
        }
    }
    emit_pending_exits();

    const usize count = rawMerged.size();
    if (count > 0) {
        // Two stable passes: by sub-shape pair first, then by body pair, so the run of a body pair has the
        // same inner order whatever thread recorded which callback. Several records of one sub-shape pair (an
        // ordinary and a continuous contact in one step, or one record for each collision step when a fixed
        // step has several) come out of these passes in the order they were recorded in; the walk puts them
        // in order (order_repeated_records).
        sortKeys.resize(count);
        sortValues.resize(count);
        sortScratchKeys.resize(count);
        sortScratchValues.resize(count);
        for (usize index = 0; index < count; ++index) {
            sortKeys[index] = sub_shape_key(rawMerged[index]);
            sortValues[index] = static_cast<u32>(index);
        }
        core::radix_sort_u64(sortKeys, sortValues, sortScratchKeys, sortScratchValues);
        for (usize index = 0; index < count; ++index) {
            const raw_contact &contact = rawMerged[sortValues[index]];
            sortKeys[index] = pair_key(contact.bodyA, contact.bodyB);
        }
        core::radix_sort_u64(sortKeys, sortValues, sortScratchKeys, sortScratchValues);

        // 2. Walk runs of equal body pair. The table is looked up for a batch of runs at a time, ahead of
        // the walk. Sized for the default settings it is larger than a processor's inner caches and the walk
        // visits it in hash order, so nearly every lookup waits for memory. In a loop that does nothing
        // else, the processor has several of those waits under way at once; one lookup in each turn of the
        // walk waits alone. What a batch found is used while the table has not changed since.
        struct early_lookup {
            u64 key = 0;
            contact_pair_table::iterator found = {};
        };
        constexpr usize LOOKUP_BATCH = 64;
        std::array<early_lookup, LOOKUP_BATCH> early = {};
        usize earlyNext = 0;    // the entry of 'early' the next run uses
        usize earlyCount = 0;   // the entries of this batch
        usize earlyStart = 0;   // the first record of the next run to look up
        u32 earlyEdits = 0;     // pairTableEdits when the batch was looked up

        usize runStart = 0;
        while (runStart < count) {
            if (earlyNext == earlyCount) {
                earlyNext = 0;
                earlyCount = 0;
                earlyEdits = pairTableEdits;
                while (earlyCount < LOOKUP_BATCH && earlyStart < count) {
                    early_lookup &ahead = early[earlyCount];
                    ++earlyCount;
                    ahead.key = sortKeys[earlyStart];
                    ahead.found = activePairs.find(ahead.key);
                    do {
                        ++earlyStart;
                    } while (earlyStart < count && sortKeys[earlyStart] == ahead.key);
                }
            }
            const early_lookup &lookedUp = early[earlyNext];
            ++earlyNext;

            const u64 key = sortKeys[runStart];
            CONJURE_ASSERT(lookedUp.key == key, "the early lookup is of another body pair");
            usize runEnd = runStart + 1;
            while (runEnd < count && sortKeys[runEnd] == key) {
                ++runEnd;
            }
            if (runEnd - runStart > 1) {
                order_repeated_records(runStart, runEnd);
            }

            u32 added = 0;
            u32 removed = 0;
            u32 persisted = 0;
            const raw_contact *firstAdded = nullptr;
            const raw_contact *firstLive = nullptr;   // first ADDED or PERSISTED record: one with a point
            const raw_contact *firstAny = nullptr;
            f32 impulse = 0.0f;
            u32 points = 0;
            for (usize index = runStart; index < runEnd; ++index) {
                const raw_contact &contact = rawMerged[sortValues[index]];
                if (firstAny == nullptr) {
                    firstAny = &contact;
                }
                switch (contact.kind) {
                    case raw_contact_kind::ADDED:
                        ++added;
                        impulse += contact.impulse;
                        points += contact.pointCount;
                        if (firstAdded == nullptr) {
                            firstAdded = &contact;
                        }
                        if (firstLive == nullptr) {
                            firstLive = &contact;
                        }
                        break;
                    case raw_contact_kind::PERSISTED:
                        ++persisted;
                        points += contact.pointCount;
                        if (firstLive == nullptr) {
                            firstLive = &contact;
                        }
                        break;
                    case raw_contact_kind::REMOVED:
                        ++removed;
                        break;
                }
            }
            runStart = runEnd;

            const u32 bodyA = static_cast<u32>(key >> 32);
            const u32 bodyB = static_cast<u32>(key & 0xFFFFFFFFu);
            const body_record *rowA = row_of_body(bodyA);
            const body_record *rowB = row_of_body(bodyB);
            const auto known = earlyEdits == pairTableEdits ? lookedUp.found : activePairs.find(key);
            if (rowA == nullptr || rowB == nullptr) {
                // A body destroyed between steps got its synthesised exit already (3.3).
                if (known != activePairs.end()) {
                    untrack_pair(key);
                }
                continue;
            }
            const bool live = added + persisted > 0;
            const bool trigger = known != activePairs.end()
              ? known->second.trigger
              : (rowA->isTrigger || rowB->isTrigger);

            contact_event event = {};
            event.a = rowA->entity;
            event.b = rowB->entity;
            event.layerA = rowA->layer;
            event.layerB = rowB->layer;
            event.stepEnd = contactStepEnd;
            contact_event exit = event;
            exit.kind = trigger ? contact_kind::TRIGGER_EXIT : contact_kind::EXIT;
            // ENTER reports its first new contact (3.6); a STAY reports a live one, never a REMOVED record (whose
            // point and normal are zero), and falls back to the first record only when a full buffer dropped
            // every live one.
            const raw_contact *liveSource = firstLive != nullptr ? firstLive : firstAny;
            const raw_contact *source = firstAdded != nullptr ? firstAdded : liveSource;
            event.point = source->point;
            event.normal = source->normal;
            event.contactCount = static_cast<u8>(std::min<u32>(points, 255));

            if (known == activePairs.end()) {
                if (!live) {
                    // REMOVED records of a pair that was never reported.
                    continue;
                }
                contact_pair_state entered = {};
                entered.trigger = trigger;
                entered.liveStamp = contactStamp;
                bool staysOn = false;
                if (startsExact && added > 0) {
                    // The contact began in this step and every record of it is here: the count starts exact.
                    // With several collision steps that includes PERSISTED records, and a contact that is
                    // over already (a bounce inside the fixed step), which gets both its events below.
                    const u32 after = added > removed ? added - removed : 0;
                    staysOn = after > 0;
                    entered.subShapePairs = static_cast<u16>(std::min<u32>(after, 0xFFFFu));
                } else {
                    // The pair may have touched before this step without being in the table (its ADDED record
                    // was dropped, or its ENTER found no room), or a record of this step is missing. How many
                    // sub-shape contacts it has is unknown, so Jolt says whether it goes on.
                    staysOn = contact_is_live(bodyA, bodyB, true);
                    entered.set_approximate(staysOn);
                    if (!staysOn && added == 0) {
                        // Over, and nothing of it began in this step: its start was lost for good. Also a
                        // contact only continuous collision finds, which Jolt keeps no body pair for.
                        continue;
                    }
                }
                if (staysOn && activePairs.size() >= pairTableCapacity) {
                    // No room to remember the pair, so no ENTER that would never get its EXIT. The pair is
                    // reported once another pair's contact has ended.
                    ++stats.droppedContactEvents;
                    untrackedLeft = true;
                    if (eventBufferWarnings.should_log()) {
                        CONJURE_LOG_WARN(
                          LOG_PHYSICS,
                          "contact pair table full ({}), a contact is reported late; raise "
                          "physics_settings::maxBodyPairs past that number",
                          pairTableCapacity
                        );
                    }
                    continue;
                }
                // Entered and left within the step: both events or neither, enter first.
                if (!reserve_transitions(staysOn ? 1 : 2)) {
                    untrackedLeft = untrackedLeft || staysOn;
                    continue;
                }
                event.kind = trigger ? contact_kind::TRIGGER_ENTER : contact_kind::ENTER;
                event.impulse = trigger ? 0.0f : impulse;
                emit_transition(event, key);
                if (staysOn) {
                    track_pair(key, entered);
                } else {
                    emit_transition(exit, key);
                }
                continue;
            }

            contact_pair_state &pair = known->second;
            exit.stepEnd = pair.transition_step(contactStepEnd);
            const bool returning = pair.subShapePairs == 0;
            if (live) {
                pair.liveStamp = contactStamp;
            }
            bool staysOn = false;
            if (!pair.approximate) {
                const u32 before = pair.subShapePairs;
                const u32 after = before + added > removed ? before + added - removed : 0;
                staysOn = after > 0;
                pair.subShapePairs = static_cast<u16>(std::min<u32>(after, 0xFFFFu));
            } else {
                // The count is not known, so a contact that ended is the occasion to ask Jolt.
                staysOn = removed == 0 || contact_is_live(bodyA, bodyB, live);
            }
            if (staysOn) {
                const bool sensor = rowA->isTrigger || rowB->isTrigger;
                if (trigger != sensor) {
                    // Keep the old kind until its exit can be delivered. With one free
                    // slot, let the usual untracked-pair retry deliver the new enter.
                    if (reserve_transitions(1)) {
                        emit_transition(exit, key);
                        if (reserve_transitions(1)) {
                            event.stepEnd = returning ? contactStepEnd : exit.stepEnd;
                            pair.deferredStepEnd = 0;
                            event.kind = sensor ? contact_kind::TRIGGER_ENTER : contact_kind::ENTER;
                            event.impulse = sensor ? 0.0f : impulse;
                            emit_transition(event, key);
                            pair.trigger = sensor;
                        } else {
                            untrack_pair(key);
                            untrackedLeft = true;
                        }
                    } else {
                        pair.deferredStepEnd = exit.stepEnd;
                        retryKindChange = true;
                        contacts.note_trigger_change();
                    }
                    continue;
                }
                pair.deferredStepEnd = 0;
                if (!trigger) {
                    event.kind = contact_kind::STAY;
                    emit_stay(event, key);
                }
                continue;
            }
            if (!reserve_transitions(1)) {
                // The EXIT waits: the pair stays in the table and the next collect's sweep finds it.
                pair.deferredStepEnd = exit.stepEnd;
                pair.set_approximate(false);
                contactSweepDue = true;
                continue;
            }
            emit_transition(exit, key);
            untrack_pair(key);
        }
    }

    // 3. A step that dropped ADDED or REMOVED records leaves the table unsure of every pair, and an EXIT
    // that found no room is still owed: the table is checked against Jolt.
    if (transitionDrops > 0 || sweepDue) {
        sweep_pairs(transitionDrops > 0);
    }
    if (transitionDrops > 0 || untrackedLeft) {
        contactsUntracked = true;
    } else if (contactsPromoting) {
        // The listener handed over every pair that goes on without being in the table, and each got in.
        contactsUntracked = false;
    }

    // 4. Done with the raw buffers.
    contacts.clear();
    if (eventsUnordered) {
        sort_events();
    }
    stats.contactEvents = static_cast<u32>(events.size());
}

void physics_world::state::sort_events() {
    const usize count = events.size();
    if (count < 2) {
        return;
    }
    sortKeys.resize(count);
    sortValues.resize(count);
    sortScratchKeys.resize(count);
    sortScratchValues.resize(count);
    // Kind order first (stable), then the body pair, so equal pairs keep enter before exit.
    for (usize index = 0; index < count; ++index) {
        sortKeys[index] = kind_order(events[index].kind);
        sortValues[index] = static_cast<u32>(index);
    }
    core::radix_sort_u64(sortKeys, sortValues, sortScratchKeys, sortScratchValues);
    for (usize index = 0; index < count; ++index) {
        sortKeys[index] = eventKeys[sortValues[index]];
    }
    core::radix_sort_u64(sortKeys, sortValues, sortScratchKeys, sortScratchValues);

    eventScratch.resize(count);
    for (usize index = 0; index < count; ++index) {
        eventScratch[index] = events[sortValues[index]];
        // The same pair can change kind in place. Its old exit precedes the new enter.
        if (index != 0 && sortKeys[index - 1] == sortKeys[index]
          && eventScratch[index - 1].kind == contact_kind::ENTER
          && eventScratch[index].kind == contact_kind::TRIGGER_EXIT) {
            std::swap(eventScratch[index - 1], eventScratch[index]);
        }
    }
    events.swap(eventScratch);
    for (usize index = 0; index < count; ++index) {
        eventKeys[index] = sortKeys[index];
    }
    eventScratch.clear();
}
}
