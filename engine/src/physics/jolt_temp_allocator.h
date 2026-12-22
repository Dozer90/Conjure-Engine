#pragma once

#include "physics/jolt_include.h"

#include "conjure/core/types.h"

#include <Jolt/Core/TempAllocator.h>

#include <algorithm>

// conjure::physics::jolt_temp_allocator: where PhysicsSystem::Update and the characters take a step's scratch
// memory from (docs/design/14_physics.md P15; code sweep F418). One block of
// physics_settings::tempAllocatorBytes is used as a stack, like JPH::TempAllocatorImpl. That class ends the
// process when its block is full, and how much a step needs depends on the scene and on
// maxContactConstraints, not only on the setting. Here a request that does not fit the block is served from
// the heap (through Jolt's hooks, so core::memory tracks it) and counted: a step that is too big for the
// block pays for heap calls and is reported by physics_world, it does not end the game. One call at a time:
// Jolt orders the calls, which can come from any job thread, through its job dependencies. Read the counters
// only after Update has returned.

namespace conjure::physics {

    class jolt_temp_allocator final : public JPH::TempAllocator {
        private:
            JPH::TempAllocatorImpl mBlock;
            u64 mHeapRequests = 0;        // requests served from the heap since construction
            usize mHeapBytesInUse = 0;    // heap bytes handed out and not freed yet
            usize mPeakBytes = 0;         // the most scratch memory in use at once, block and heap together

        public:
            JPH_OVERRIDE_NEW_DELETE

            explicit jolt_temp_allocator(usize blockBytes) :
                mBlock(blockBytes) {}

            /// <summary>
            /// JPH::TempAllocator: 'inSize' bytes from the block, or from the heap when the block has no room.
            /// </summary>
            void *Allocate(JPH::uint inSize) override {
                void *address = nullptr;
                if (mBlock.CanAllocate(inSize)) {
                    address = mBlock.Allocate(inSize);
                } else {
                    address = JPH::AlignedAllocate(inSize, JPH_RVECTOR_ALIGNMENT);
                    ++mHeapRequests;
                    mHeapBytesInUse += inSize;
                }
                mPeakBytes = std::max(mPeakBytes, mBlock.GetUsage() + mHeapBytesInUse);
                return address;
            }

            /// <summary>
            /// JPH::TempAllocator: returns a request, in the reverse order of Allocate.
            /// </summary>
            void Free(void *inAddress, JPH::uint inSize) override {
                if (inAddress == nullptr) {
                    return;
                }
                if (mBlock.OwnsMemory(inAddress)) {
                    mBlock.Free(inAddress, inSize);
                    return;
                }
                JPH::AlignedFree(inAddress);
                mHeapBytesInUse -= inSize;
            }

            /// <summary>
            /// Requests that did not fit the block, since construction.
            /// </summary>
            [[nodiscard]] u64 heap_requests() const noexcept {
                return mHeapRequests;
            }

            /// <summary>
            /// The most scratch memory that was in use at one time, in bytes: what tempAllocatorBytes has to
            /// be for the steps so far to fit the block.
            /// </summary>
            [[nodiscard]] usize peak_bytes() const noexcept {
                return mPeakBytes;
            }

            /// <summary>
            /// The size of the block, in bytes.
            /// </summary>
            [[nodiscard]] usize block_bytes() const noexcept {
                return mBlock.GetSize();
            }
    };
}
