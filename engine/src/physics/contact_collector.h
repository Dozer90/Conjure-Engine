#pragma once

#include "physics/body_record.h"
#include "physics/jolt_include.h"
#include "physics/warn_limiter.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/types.h"

#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Collision/ContactListener.h>

#include <atomic>
#include <span>
#include <vector>

// Lock-free contact collection (docs/design/14_physics.md P11, 3.6). Jolt calls the listener from any
// job thread with the bodies locked; every call appends one raw record to the buffer of the calling
// thread's job_system::current_parallel_slot(). The activation listener writes the awake flag of a row.
//
// The budget (maxContactEventsPerStep, code sweep F063). A slot holds that many records and merge_into
// hands the owner that many, so every buffer is sized once. When a step makes more, the ones kept are the
// ones that rank first (ranks_before): a full slot keeps its smallest in a heap, and the merge takes the
// smallest of all slots. The records of a step are the same whatever thread reported which, and the
// smallest of the whole set are among the smallest of each slot, so the choice is the same for any worker
// count. Records that start or end a contact rank before the ones that only say it goes on; which of the
// latter are kept changes from step to step, so no pair is left out for as long as the budget is short.

namespace conjure::physics {

    class one_way_filter;

    enum class raw_contact_kind : u8 {
        ADDED,
        PERSISTED,
        REMOVED
    };

    /// <summary>
    /// How a record competes for room in a step that makes more records than the budget holds.
    /// </summary>
    enum class raw_contact_rank : u8 {
        TRANSITION,   // starts or ends a contact: ADDED, REMOVED, the PERSISTED of a pair the table does not hold
        STAY          // the PERSISTED of a pair the table holds
    };

    /// <summary>
    /// Per body pair bookkeeping of the contact table (3.6): the pairs whose ENTER was reported and whose
    /// EXIT was not yet.
    /// </summary>
    struct contact_pair_state {
        // Sub-shape contacts between the two bodies, counted from the ADDED and REMOVED records. Exact as
        // long as no such record of the pair was dropped.
        u16 subShapePairs = 0;
        bool trigger = false;
        // The count cannot be trusted (code sweep F063): a step dropped ADDED or REMOVED records, or the pair
        // was found late through a PERSISTED record. Whether the pair goes on is then asked of Jolt.
        bool approximate = false;
        u32 liveStamp = 0;   // the collect that last saw an ADDED or PERSISTED record of the pair

        // A refused exit (also the old half of a change of kind) keeps its first date until delivered
        // or cancelled. An enter without a table row can only be dated when first retained.
        u64 deferredStepEnd = 0;

        [[nodiscard]] u64 transition_step(u64 current) const noexcept {
            return deferredStepEnd == 0 ? current : deferredStepEnd;
        }

        // Even when the exact count is lost, zero distinguishes a deferred exit from a continuing visit.
        void set_approximate(bool touching) noexcept {
            subShapePairs = touching ? 1 : 0;
            approximate = true;
        }
    };

    using contact_pair_table = core::flat_hash_map<u64, contact_pair_state>;

    /// <summary>
    /// What the listener does with the PERSISTED record of a pair the table does not hold.
    /// </summary>
    enum class untracked_pairs : u8 {
        // Nothing special, and no look at the table: no step lost the start of a contact.
        AS_RECORDED,
        // An earlier step lost a pair's ADDED record or could not report its ENTER. The record ranks as a
        // transition, and the one of a trigger pair is recorded at all: this is how the owner finds the
        // pair again.
        PROMOTE,
        // The table is full, so the owner could not report the pair: the record is dropped and counted, and
        // leaves its room to the pairs that are being reported.
        SKIP
    };

    /// <summary>
    /// One listener callback, as recorded on the job thread.
    /// </summary>
    struct raw_contact {
        u32 bodyA = 0;                                    // BodyID::GetIndexAndSequenceNumber(), A < B
        u32 bodyB = 0;
        u32 subShapeA = 0;
        u32 subShapeB = 0;
        math::vec3 point = math::vec3(0.0f);
        math::vec3 normal = math::vec3(0.0f);
        f32 impulse = 0.0f;
        raw_contact_kind kind = raw_contact_kind::ADDED;
        u8 pointCount = 0;
        raw_contact_rank rank = raw_contact_rank::TRANSITION;
    };

    /// <summary>
    /// The order in which records are kept when there are more than the budget holds: transitions before
    /// stays; transitions by body pair, stays by a hash of the body pair and 'staySalt' (a different order
    /// every step); then by sub-shape pair, kind and payload, so two records compare equal only when
    /// keeping either gives the same result.
    /// </summary>
    [[nodiscard]] bool ranks_before(const raw_contact &a, const raw_contact &b, u64 staySalt) noexcept;

    class contact_collector final : public JPH::ContactListener {
        private:
            struct slot_buffer {
                std::vector<raw_contact> records = {};
                // Separate from events. Losing an EXIT to the event budget must never change a simulation.
                std::vector<u64> removedPairs = {};
                usize removedOverflow = 0;
                bool heaped = false;   // full: records is a heap whose front ranks last
            };

            std::vector<slot_buffer> mBuffers = {};                // one per step participant slot
            std::vector<u64> mRemovedPairs = {};                   // owner only, after the join
            u32 mRemovalCapacity = 0;
            warn_limiter mRemovalWarnings = {};
            std::vector<u32> mMergeCursors = {};                   // merge_into: next record of each slot
            std::atomic<u32> mTransitionDrops = 0;
            std::atomic<u32> mStayDrops = 0;
            std::atomic<u32> mSlotDrops = 0;
            one_way_filter *mOneWay = nullptr;
            const contact_pair_table *mTracked = nullptr;          // read by the job threads during a step
            std::span<const body_record> mRecords = {};           // immutable until the Jolt jobs join
            u64 mStep = 0;
            u64 mStaySalt = 0;
            untracked_pairs mUntracked = untracked_pairs::AS_RECORDED;
            bool mTriggerPending = false;
            bool mCheckTriggers = false;
            u32 mFirstInvalidSlot = 0;                             // one writer, owner reads after join
            u32 mSlotLimitAtDrop = 0;
            warn_limiter mSlotErrors = {};
            u32 mCapacity = 0;
            bool mEstimateImpulses = true;

        public:
            contact_collector();
            ~contact_collector() override;

        public:
            /// <summary>
            /// Sizes the event and support buffers per slot, including outside waiters. No support
            /// tracking when removalCapacity is zero, for example in a world with sleeping disabled.
            /// </summary>
            void init(u32 slotCount, u32 capacity, bool estimateImpulses, u32 removalCapacity = 0);

            /// <summary>
            /// Grows the per-slot buffer set when the job system gained workers.
            /// </summary>
            void ensure_slots(u32 slotCount);

            [[nodiscard]] u32 slot_count() const noexcept {
                return static_cast<u32>(mBuffers.size());
            }

            /// <summary>
            /// The pair table the owner keeps. The listener reads it during a step, which never changes it.
            /// </summary>
            void bind_pairs(const contact_pair_table *tracked) noexcept;

            /// <summary>
            /// Borrow the body table indexed by Jolt id only during an update with characters.
            /// </summary>
            void bind_characters(std::span<const body_record> records) noexcept;

            void bind_platforms(one_way_filter *filter) noexcept {
                mOneWay = filter;
            }

            /// <summary>
            /// Called by the owner before a step, with what the step does about the PERSISTED record of a
            /// pair the table does not hold.
            /// </summary>
            void begin_step(untracked_pairs untracked) noexcept;

            void note_trigger_change() noexcept {
                mTriggerPending = true;
            }

            void retry_trigger_changes() noexcept {
                mTriggerPending = mTriggerPending || mCheckTriggers;
            }

            /// <summary>
            /// The records of one slot.
            /// </summary>
            [[nodiscard]] std::span<const raw_contact> buffer(u32 slotIndex) const noexcept;

            /// <summary>
            /// Owner, after the join: the records of every slot, or the 'capacity' of them that rank first
            /// when there are more (the rest count as budget drops). Reorders the slots' own buffers.
            /// </summary>
            void merge_into(std::vector<raw_contact> &merged);

            /// <summary>
            /// Owner after each Jolt update. Each distinct pair once, sorted by both full body IDs.
            /// Consumes only the support lists. The span lasts until the next call or reinitialisation.
            /// </summary>
            [[nodiscard]] std::span<const u64> take_removed_pairs();

            /// <summary>
            /// Records refused because the contact budget was full since the last clear.
            /// </summary>
            [[nodiscard]] u32 budget_drop_count() const noexcept {
                return transition_drop_count() + mStayDrops.load(std::memory_order_relaxed);
            }

            /// <summary>
            /// The budget drops that started or ended a contact: after one, the owner's pair table may be
            /// wrong and is checked against Jolt.
            /// </summary>
            [[nodiscard]] u32 transition_drop_count() const noexcept {
                return mTransitionDrops.load(std::memory_order_relaxed);
            }

            /// <summary>
            /// Records refused because the participant had no buffer since the last clear.
            /// </summary>
            [[nodiscard]] u32 slot_drop_count() const noexcept {
                return mSlotDrops.load(std::memory_order_relaxed);
            }

            /// <summary>
            /// Rate-limits slot errors and resets the buffers and per-step counts on the owner after the join.
            /// </summary>
            void clear() noexcept;

            // JPH::ContactListener
            [[nodiscard]] JPH::ValidateResult OnContactValidate(
              const JPH::Body &body1,
              const JPH::Body &body2,
              JPH::RVec3Arg baseOffset,
              const JPH::CollideShapeResult &collisionResult
            ) override;
            void OnContactAdded(
              const JPH::Body &body1,
              const JPH::Body &body2,
              const JPH::ContactManifold &manifold,
              JPH::ContactSettings &settings
            ) override;
            void OnContactPersisted(
              const JPH::Body &body1,
              const JPH::Body &body2,
              const JPH::ContactManifold &manifold,
              JPH::ContactSettings &settings
            ) override;
            void OnContactRemoved(const JPH::SubShapeIDPair &subShapePair) override;

        private:
            void apply_surface_velocity(
              const JPH::Body &body1,
              const JPH::Body &body2,
              const JPH::ContactManifold &manifold,
              JPH::ContactSettings &settings
            ) const noexcept;
            void record(const raw_contact &contact) noexcept;
            void count_drop(raw_contact_rank rank) noexcept;
    };

    /// <summary>
    /// Mirrors Jolt's activation callbacks into a per-row atomic flag array indexed by body index.
    /// </summary>
    class activation_collector final : public JPH::BodyActivationListener {
        private:
            std::atomic<u8> *mAwake = nullptr;
            u32 mCount = 0;

        public:
            activation_collector();
            ~activation_collector() override;

        public:
            /// <summary>
            /// Binds the flag array (one entry per body index).
            /// </summary>
            void bind(std::atomic<u8> *awake, u32 count) noexcept;

            void OnBodyActivated(const JPH::BodyID &bodyId, JPH::uint64 userData) override;
            void OnBodyDeactivated(const JPH::BodyID &bodyId, JPH::uint64 userData) override;
    };
}
