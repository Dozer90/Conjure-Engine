#include "physics/contact_collector.h"
#include "physics/one_way_filter.h"

#include "physics/jolt_conversions.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>

#include <algorithm>
#include <bit>
#include <tuple>
#include <utility>

namespace conjure::physics {

namespace {

    [[nodiscard]] constexpr u64 body_pair_key(const raw_contact &contact) noexcept {
        return (static_cast<u64>(contact.bodyA) << 32) | static_cast<u64>(contact.bodyB);
    }

    [[nodiscard]] constexpr u64 sub_shape_pair_key(const raw_contact &contact) noexcept {
        return (static_cast<u64>(contact.subShapeA) << 32) | static_cast<u64>(contact.subShapeB);
    }

    /// <summary>
    /// A bijection of u64 (the splitmix64 finaliser): the order of its values over a set of keys looks random
    /// and is a different one for every value added to the keys first.
    /// </summary>
    [[nodiscard]] constexpr u64 scramble(u64 value) noexcept {
        value ^= value >> 30;
        value *= 0xBF58476D1CE4E5B9ull;
        value ^= value >> 27;
        value *= 0x94D049BB133111EBull;
        value ^= value >> 31;
        return value;
    }

    /// <summary>
    /// The fields the keys do not cover, as bits: what is left to tell two records of one sub-shape pair and
    /// kind apart (continuous collision detection and several collision steps report a manifold twice).
    /// </summary>
    [[nodiscard]] auto payload_of(const raw_contact &contact) noexcept {
        return std::make_tuple(
          contact.pointCount,
          std::bit_cast<u32>(contact.impulse),
          std::bit_cast<u32>(contact.point.x),
          std::bit_cast<u32>(contact.point.y),
          std::bit_cast<u32>(contact.point.z),
          std::bit_cast<u32>(contact.normal.x),
          std::bit_cast<u32>(contact.normal.y),
          std::bit_cast<u32>(contact.normal.z)
        );
    }

    [[nodiscard]] u8 clamp_count(JPH::uint count) noexcept {
        return static_cast<u8>(std::min<JPH::uint>(count, 255u));
    }
}

bool ranks_before(const raw_contact &a, const raw_contact &b, u64 staySalt) noexcept {
    if (a.rank != b.rank) {
        return a.rank < b.rank;
    }
    u64 pairA = body_pair_key(a);
    u64 pairB = body_pair_key(b);
    if (pairA != pairB) {
        if (a.rank == raw_contact_rank::STAY) {
            // The same pairs must not win every step while the budget is short.
            pairA = scramble(pairA + staySalt);
            pairB = scramble(pairB + staySalt);
        }
        return pairA < pairB;
    }
    const u64 subShapesA = sub_shape_pair_key(a);
    const u64 subShapesB = sub_shape_pair_key(b);
    if (subShapesA != subShapesB) {
        return subShapesA < subShapesB;
    }
    if (a.kind != b.kind) {
        return a.kind < b.kind;
    }
    return payload_of(a) < payload_of(b);
}

/*===========================================================================*/
/*===========================================================================*/
// contact_collector

contact_collector::contact_collector() {}

contact_collector::~contact_collector() {}

void contact_collector::init(u32 slotCount, u32 capacity, bool estimateImpulses, u32 removalCapacity) {
    mCapacity = capacity;
    mRemovalCapacity = removalCapacity;
    mRemovedPairs.clear();
    mRemovedPairs.reserve(mRemovalCapacity);
    mRemovalWarnings = {};
    mEstimateImpulses = estimateImpulses;
    mBuffers.clear();
    ensure_slots(slotCount);
    clear();
}

void contact_collector::ensure_slots(u32 slotCount) {
    while (mBuffers.size() < slotCount) {
        slot_buffer buffer = {};
        buffer.records.reserve(mCapacity);
        buffer.removedPairs.reserve(mRemovalCapacity);
        mBuffers.push_back(std::move(buffer));
    }
    mMergeCursors.resize(mBuffers.size(), 0);
}

void contact_collector::bind_pairs(const contact_pair_table *tracked) noexcept {
    mTracked = tracked;
}

void contact_collector::bind_characters(std::span<const body_record> records) noexcept {
    mRecords = records;
}

void contact_collector::begin_step(untracked_pairs untracked) noexcept {
    mUntracked = mTracked != nullptr ? untracked : untracked_pairs::AS_RECORDED;
    mCheckTriggers = mTriggerPending && mTracked != nullptr;
    mTriggerPending = false;
}

std::span<const raw_contact> contact_collector::buffer(u32 slotIndex) const noexcept {
    if (slotIndex >= mBuffers.size()) {
        return {};
    }
    return mBuffers[slotIndex].records;
}

void contact_collector::merge_into(std::vector<raw_contact> &merged) {
    merged.clear();
    usize total = 0;
    bool dropped = false;
    for (const slot_buffer &slot : mBuffers) {
        total += slot.records.size();
        dropped = dropped || slot.heaped;
    }
    if (total <= mCapacity && !dropped) {
        for (const slot_buffer &slot : mBuffers) {
            merged.insert(merged.end(), slot.records.begin(), slot.records.end());
        }
        return;
    }
    // More than the budget, or a slot that dropped records and holds the rest in heap order: the records
    // that rank first, whichever slot holds them, in that order. Each slot is put in order, then the next
    // record is always the first of the slots' heads.
    const u64 salt = mStaySalt;
    const auto before = [salt](const raw_contact &a, const raw_contact &b) {
        return ranks_before(a, b, salt);
    };
    for (usize index = 0; index < mBuffers.size(); ++index) {
        std::sort(mBuffers[index].records.begin(), mBuffers[index].records.end(), before);
        mBuffers[index].heaped = false;
        mMergeCursors[index] = 0;
    }
    const usize wanted = std::min<usize>(total, mCapacity);
    while (merged.size() < wanted) {
        usize best = mBuffers.size();
        for (usize index = 0; index < mBuffers.size(); ++index) {
            const std::vector<raw_contact> &records = mBuffers[index].records;
            if (mMergeCursors[index] >= records.size()) {
                continue;
            }
            if (best == mBuffers.size()
              || before(records[mMergeCursors[index]], mBuffers[best].records[mMergeCursors[best]])) {
                best = index;
            }
        }
        merged.push_back(mBuffers[best].records[mMergeCursors[best]]);
        ++mMergeCursors[best];
    }
    for (usize index = 0; index < mBuffers.size(); ++index) {
        const std::vector<raw_contact> &records = mBuffers[index].records;
        for (usize left = mMergeCursors[index]; left < records.size(); ++left) {
            count_drop(records[left].rank);
        }
    }
}

std::span<const u64> contact_collector::take_removed_pairs() {
    if (mRemovalCapacity == 0) {
        return {};
    }
    usize count = 0;
    for (const slot_buffer &slot : mBuffers) {
        count += slot.removedPairs.size() + slot.removedOverflow;
    }
    if (count == 0) {
        return {};
    }
    // A slot can receive every removal. Apply the same bound to the whole step even when
    // several slots shared the work, so a different job order never chooses whom to wake.
    const bool complete = count <= mRemovalCapacity && slot_drop_count() == 0;
    mRemovedPairs.clear();
    for (slot_buffer &slot : mBuffers) {
        if (complete) {
            mRemovedPairs.insert(mRemovedPairs.end(), slot.removedPairs.begin(), slot.removedPairs.end());
        }
        slot.removedPairs.clear();
        slot.removedOverflow = 0;
    }
    if (!complete) {
        if (count > mRemovalCapacity && mRemovalWarnings.should_log()) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "{} ended contacts exceed maxContactConstraints ({}), skipping dynamic support wakes this step",
              count,
              mRemovalCapacity
            );
        }
        return {};
    }
    std::sort(mRemovedPairs.begin(), mRemovedPairs.end());
    mRemovedPairs.erase(std::unique(mRemovedPairs.begin(), mRemovedPairs.end()), mRemovedPairs.end());
    return mRemovedPairs;
}

void contact_collector::clear() noexcept {
    const u32 slotDrops = slot_drop_count();
    if (slotDrops > 0 && mSlotErrors.should_log()) {
        CONJURE_LOG_ERROR(
          LOG_PHYSICS,
          "contact collector slot mismatch (first slot {} outside [0, {}), total drops {})",
          mFirstInvalidSlot,
          mSlotLimitAtDrop,
          slotDrops
        );
    }
    for (slot_buffer &buffer : mBuffers) {
        buffer.records.clear();
        buffer.heaped = false;
    }
    mTransitionDrops.store(0, std::memory_order_relaxed);
    mStayDrops.store(0, std::memory_order_relaxed);
    mSlotDrops.store(0, std::memory_order_relaxed);
    // A new order for the stays, fixed for as long as the buffers hold records compared by it.
    ++mStep;
    mStaySalt = mStep * 0x9E3779B97F4A7C15ull;
}

JPH::ValidateResult contact_collector::OnContactValidate(
  const JPH::Body &body1,
  const JPH::Body &body2,
  JPH::RVec3Arg baseOffset,
  const JPH::CollideShapeResult &collisionResult
) {
    if (mOneWay == nullptr) {
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }
    return mOneWay->accepts(body1, body2, baseOffset, collisionResult)
      ? JPH::ValidateResult::AcceptContact : JPH::ValidateResult::RejectContact;
}

void contact_collector::apply_surface_velocity(
  const JPH::Body &body1,
  const JPH::Body &body2,
  const JPH::ContactManifold &manifold,
  JPH::ContactSettings &settings
) const noexcept {
    if (mRecords.empty() || settings.mIsSensor) {
        return;
    }
    // Jolt orders both callbacks by body id. Its normal points from 1 to 2, while the surface velocity
    // is that of 2 minus that of 1. Moving the capsule itself here would move the character twice.
    const bool first = body1.IsKinematic();
    const JPH::Body &support = first ? body1 : body2;
    const JPH::Body &load = first ? body2 : body1;
    if (!support.IsKinematic() || !load.IsDynamic()) {
        return;
    }
    const body_record &row = mRecords[support.GetID().GetIndex()];
    const JPH::Vec3 normal = first ? manifold.mWorldSpaceNormal : -manifold.mWorldSpaceNormal;
    if (row.kind == record_kind::CHARACTER && !row.hasDesiredVelocity && row.can_carry(load, normal)) {
        const JPH::Vec3 velocity = jolt::to_jolt(row.stepVelocity);
        settings.mRelativeLinearSurfaceVelocity = first ? -velocity : velocity;
    }
}

void contact_collector::OnContactAdded(
  const JPH::Body &body1,
  const JPH::Body &body2,
  const JPH::ContactManifold &manifold,
  JPH::ContactSettings &settings
) {
    apply_surface_velocity(body1, body2, manifold, settings);
    if (mOneWay != nullptr) {
        mOneWay->touched(body1, body2, manifold);
    }
    raw_contact contact = {};
    contact.bodyA = body1.GetID().GetIndexAndSequenceNumber();
    contact.bodyB = body2.GetID().GetIndexAndSequenceNumber();
    contact.subShapeA = manifold.mSubShapeID1.GetValue();
    contact.subShapeB = manifold.mSubShapeID2.GetValue();
    contact.kind = raw_contact_kind::ADDED;
    contact.pointCount = clamp_count(manifold.mRelativeContactPointsOn1.size());
    contact.normal = jolt::from_jolt(manifold.mWorldSpaceNormal);
    if (contact.pointCount > 0) {
        contact.point = jolt::from_jolt(manifold.GetWorldSpaceContactPointOn1(0));
    }
    if (mEstimateImpulses && !body1.IsSensor() && !body2.IsSensor() && contact.pointCount > 0) {
        JPH::CollisionEstimationResult estimate = {};
        JPH::EstimateCollisionResponse(
          body1,
          body2,
          manifold,
          estimate,
          settings.mCombinedFriction,
          settings.mCombinedRestitution
        );
        f32 total = 0.0f;
        for (const JPH::CollisionEstimationResult::Impulse &impulse : estimate.mImpulses) {
            total += impulse.mContactImpulse;
        }
        contact.impulse = total;
    }
    record(contact);
}

void contact_collector::OnContactPersisted(
  const JPH::Body &body1,
  const JPH::Body &body2,
  const JPH::ContactManifold &manifold,
  JPH::ContactSettings &settings
) {
    // Apply friction and remember the surface even when the event budget below cannot retain a STAY for this pair.
    apply_surface_velocity(body1, body2, manifold, settings);
    if (mOneWay != nullptr) {
        mOneWay->touched(body1, body2, manifold);
    }
    raw_contact contact = {};
    contact.bodyA = body1.GetID().GetIndexAndSequenceNumber();
    contact.bodyB = body2.GetID().GetIndexAndSequenceNumber();
    // A pair that goes on while the table does not hold it lost its ADDED record to a full budget, or its
    // ENTER found no room (code sweep F063). The owner asks for these after such a step; this record is
    // then the pair's way into the table, and ranks with the transitions.
    const bool sensor = body1.IsSensor() || body2.IsSensor();
    // Only a live Is Trigger edit (or a lost transition) needs the old pair kind.
    bool untracked = false;
    bool changed = false;
    if (mCheckTriggers || mUntracked != untracked_pairs::AS_RECORDED) {
        const auto prior = mTracked->find(body_pair_key(contact));
        untracked = mUntracked != untracked_pairs::AS_RECORDED && prior == mTracked->end();
        changed = prior != mTracked->end() && prior->second.trigger != sensor;
    }
    if (untracked && mUntracked == untracked_pairs::SKIP) {
        if (!sensor) {
            count_drop(raw_contact_rank::STAY);
        }
        return;
    }
    if (sensor && !untracked && !changed) {
        // trigger_stays reads continuing overlaps from the pair table. Recording each one here would
        // spend the contact budget on every body inside a static trigger, even asleep, and crowd out
        // the ADDED and REMOVED records that other pairs need for ENTER and EXIT (code sweep F408).
        return;
    }
    contact.rank = untracked || changed ? raw_contact_rank::TRANSITION : raw_contact_rank::STAY;
    contact.subShapeA = manifold.mSubShapeID1.GetValue();
    contact.subShapeB = manifold.mSubShapeID2.GetValue();
    contact.kind = raw_contact_kind::PERSISTED;
    contact.pointCount = clamp_count(manifold.mRelativeContactPointsOn1.size());
    contact.normal = jolt::from_jolt(manifold.mWorldSpaceNormal);
    if (contact.pointCount > 0) {
        contact.point = jolt::from_jolt(manifold.GetWorldSpaceContactPointOn1(0));
    }
    record(contact);
}

void contact_collector::OnContactRemoved(const JPH::SubShapeIDPair &subShapePair) {
    // Bodies may already be gone here (Jolt forbids dereferencing them); the ids suffice.
    raw_contact contact = {};
    contact.bodyA = subShapePair.GetBody1ID().GetIndexAndSequenceNumber();
    contact.bodyB = subShapePair.GetBody2ID().GetIndexAndSequenceNumber();
    contact.subShapeA = subShapePair.GetSubShapeID1().GetValue();
    contact.subShapeB = subShapePair.GetSubShapeID2().GetValue();
    contact.kind = raw_contact_kind::REMOVED;
    if (mRemovalCapacity != 0) {
        const u32 index = core::jobs::job_system::current_parallel_slot();
        // record() below handles an invalid slot, including the diagnostic after the join.
        if (index < mBuffers.size()) {
            slot_buffer &slot = mBuffers[index];
            if (slot.removedPairs.size() < mRemovalCapacity) {
                slot.removedPairs.push_back(body_pair_key(contact));
            } else {
                ++slot.removedOverflow;
            }
        }
    }
    record(contact);
}

void contact_collector::record(const raw_contact &contact) noexcept {
    const u32 slotIndex = core::jobs::job_system::current_parallel_slot();
    CONJURE_ASSERT(slotIndex < mBuffers.size(), "contact slot {} outside [0, {})", slotIndex, mBuffers.size());
    if (slotIndex >= mBuffers.size()) {
        // Distribution omits the assert, and an assertion handler can continue. Only the first callback
        // saves the mismatch. The owner logs it after the join, outside Jolt's body locks.
        if (mSlotDrops.fetch_add(1, std::memory_order_relaxed) == 0) {
            mFirstInvalidSlot = slotIndex;
            mSlotLimitAtDrop = slot_count();
        }
        return;
    }
    slot_buffer &slot = mBuffers[slotIndex];
    std::vector<raw_contact> &records = slot.records;
    if (records.size() < mCapacity) {
        records.push_back(contact);
        return;
    }
    if (records.empty()) {
        count_drop(contact.rank);
        return;
    }
    // The slot is full: it keeps the records that rank first, so what it drops does not depend on the order
    // in which Jolt's jobs reported them. The heap's front is the record that ranks last.
    const u64 salt = mStaySalt;
    const auto before = [salt](const raw_contact &a, const raw_contact &b) {
        return ranks_before(a, b, salt);
    };
    if (!slot.heaped) {
        std::make_heap(records.begin(), records.end(), before);
        slot.heaped = true;
    }
    if (!before(contact, records.front())) {
        count_drop(contact.rank);
        return;
    }
    count_drop(records.front().rank);
    std::pop_heap(records.begin(), records.end(), before);
    records.back() = contact;
    std::push_heap(records.begin(), records.end(), before);
}

void contact_collector::count_drop(raw_contact_rank rank) noexcept {
    std::atomic<u32> &drops = rank == raw_contact_rank::TRANSITION ? mTransitionDrops : mStayDrops;
    drops.fetch_add(1, std::memory_order_relaxed);
}


/*===========================================================================*/
/*===========================================================================*/
// activation_collector

activation_collector::activation_collector() {}

activation_collector::~activation_collector() {}

void activation_collector::bind(std::atomic<u8> *awake, u32 count) noexcept {
    mAwake = awake;
    mCount = count;
}

void activation_collector::OnBodyActivated(const JPH::BodyID &bodyId, JPH::uint64 userData) {
    CONJURE_UNUSED(userData);
    const u32 index = bodyId.GetIndex();
    if (mAwake == nullptr || index >= mCount) {
        return;
    }
    mAwake[index].store(1, std::memory_order_relaxed);
}

void activation_collector::OnBodyDeactivated(const JPH::BodyID &bodyId, JPH::uint64 userData) {
    CONJURE_UNUSED(userData);
    const u32 index = bodyId.GetIndex();
    if (mAwake == nullptr || index >= mCount) {
        return;
    }
    mAwake[index].store(0, std::memory_order_relaxed);
}
}
