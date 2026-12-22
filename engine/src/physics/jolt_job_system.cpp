#include "physics/jolt_job_system.h"

#include "conjure/physics/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/log.h"

#include <Jolt/Physics/PhysicsUpdateContext.h>

#include <algorithm>
#include <new>
#include <utility>

namespace conjure::physics {

static_assert(jolt_job_system::MAX_CONCURRENCY == static_cast<u32>(JPH::PhysicsUpdateContext::cMaxConcurrency));

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

jolt_job_system::jolt_job_system() {}

jolt_job_system::~jolt_job_system() {
    drain_queue();
    const std::scoped_lock lock(mPoolMutex);
    CONJURE_ASSERT(mLiveJobs == 0, "jolt_job_system: destroyed while a handle still holds a job");
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

void jolt_job_system::init(u32 maxJobs, u32 maxBarriers, core::jobs::job_system &jobs) {
    CONJURE_ASSERT(maxJobs <= MAX_JOBS, "jolt_job_system: maxJobs {} is above Jolt's limit of {}", maxJobs, MAX_JOBS);
    const u32 slots = std::min(maxJobs, MAX_JOBS);
    mJobs = &jobs;
    JobSystemWithBarrier::Init(maxBarriers);
    const std::scoped_lock lock(mPoolMutex);
    grow_queue(slots);
    add_slots(slots);
}

void jolt_job_system::set_max_concurrency(u32 maxConcurrency) noexcept {
    CONJURE_ASSERT(maxConcurrency != 0, "jolt_job_system: the concurrency limit must be at least 1");
    CONJURE_ASSERT(
      !mParallelActive.load(std::memory_order_acquire),
      "jolt_job_system: the concurrency limit cannot change while a step runs"
    );
    mMaxConcurrency = std::clamp<u32>(maxConcurrency, 1, MAX_CONCURRENCY);
}

u32 jolt_job_system::helper_count() const noexcept {
    CONJURE_FATAL_ASSERT(mJobs != nullptr, "physics_world must call init before helper_count");
    return mJobs == nullptr ? 0 : mJobs->worker_count();
}

u32 jolt_job_system::contact_slot_count() const noexcept {
    CONJURE_FATAL_ASSERT(mJobs != nullptr, "physics_world must call init before contact_slot_count");
    if (mJobs == nullptr) {
        return 0;
    }
    return mJobs->parallel_slot_count(static_cast<usize>(helper_count()) + 1, 1);
}

u32 jolt_job_system::pool_growths() const noexcept {
    return mPoolGrowths.load(std::memory_order_relaxed);
}

int jolt_job_system::GetMaxConcurrency() const {
    return static_cast<int>(std::min(helper_count() + 1, mMaxConcurrency));
}

JPH::JobHandle jolt_job_system::CreateJob(
  const char *name,
  JPH::ColorArg color,
  const JobFunction &function,
  JPH::uint32 dependencyCount
) {
    void *slot = take_slot();
    if (slot == nullptr) {
        return JobHandle();
    }
    Job *job = new (slot) Job(name, color, this, function, dependencyCount);
    JobHandle handle(job);
    if (dependencyCount == 0) {
        QueueJob(job);
    }
    return handle;
}


/*===========================================================================*/
/*===========================================================================*/
// JPH::JobSystem queue

void jolt_job_system::QueueJob(Job *job) {
    if (!mParallelActive.load(std::memory_order_acquire)) {
        // No helpers: run the job now, exactly like JobSystemSingleThreaded.
        job->Execute();
        return;
    }
    job->AddRef();
    if (!push(job)) {
        // The queue has a slot for every slot of the pool and grows with it, so this is a programming
        // error; executing inline keeps the simulation correct.
        CONJURE_ASSERT(false, "jolt_job_system: queue full");
        job->Execute();
        job->Release();
        return;
    }
    mGeneration.fetch_add(1, std::memory_order_release);
    mGeneration.notify_one();
}

void jolt_job_system::QueueJobs(Job **jobs, JPH::uint count) {
    for (JPH::uint index = 0; index < count; ++index) {
        QueueJob(jobs[index]);
    }
}

void jolt_job_system::FreeJob(Job *job) {
    job->~Job();
    // The job was built at the start of its slot (take_slot), so its address is the slot's.
    job_slot *slot = reinterpret_cast<job_slot *>(job);
    const std::scoped_lock lock(mPoolMutex);
    slot->nextFree = mFreeSlots;
    mFreeSlots = slot;
    --mLiveJobs;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

void jolt_job_system::begin_parallel() noexcept {
    mParallelActive.store(true, std::memory_order_release);
}

void jolt_job_system::end_parallel() noexcept {
    mParallelActive.store(false, std::memory_order_release);
    mGeneration.fetch_add(1, std::memory_order_release);
    mGeneration.notify_all();
}

void jolt_job_system::help_until_done() {
    while (true) {
        // Read the generation before looking at the queue: a push that lands after this read changes
        // it, so the wait below returns at once instead of sleeping past the new job.
        const u32 generation = mGeneration.load(std::memory_order_acquire);
        Job *job = pop();
        if (job != nullptr) {
            job->Execute();
            job->Release();
            continue;
        }
        if (!mParallelActive.load(std::memory_order_acquire)) {
            return;
        }
        mGeneration.wait(generation, std::memory_order_acquire);
    }
}

void jolt_job_system::drain_queue() {
    // Jolt waited for every job on its barrier, so the queue is normally empty; a job that was queued
    // but already executed by the barrier thread still holds the queue's reference.
    while (true) {
        Job *job = pop();
        if (job == nullptr) {
            return;
        }
        job->Execute();
        job->Release();
    }
}

bool jolt_job_system::push(Job *job) noexcept {
    const std::scoped_lock lock(mQueueMutex);
    if (mQueued == mCapacity) {
        return false;
    }
    mQueue[(mHead + mQueued) % mCapacity] = job;
    ++mQueued;
    return true;
}

JPH::JobSystem::Job *jolt_job_system::pop() noexcept {
    const std::scoped_lock lock(mQueueMutex);
    if (mQueued == 0) {
        return nullptr;
    }
    Job *job = mQueue[mHead];
    mQueue[mHead] = nullptr;
    mHead = (mHead + 1) % mCapacity;
    --mQueued;
    return job;
}

void *jolt_job_system::take_slot() {
    u32 grownFrom = 0;
    u32 grownTo = 0;
    job_slot *slot = nullptr;
    {
        const std::scoped_lock lock(mPoolMutex);
        if (mFreeSlots == nullptr) {
            // Past MAX_JOBS Jolt writes beyond its own arrays, so the process stops here instead.
            CONJURE_FATAL_ASSERT(
              mPoolCapacity < MAX_JOBS,
              "jolt_job_system: a step needs more than {} jobs at once; lower physics_settings::collisionSteps",
              MAX_JOBS
            );
            if (mPoolCapacity >= MAX_JOBS) {
                return nullptr;
            }
            // Waiting for a slot could last for ever: the update keeps a handle to every job it built
            // before the step ran until it returns, so nothing says that a slot comes back. Doubling keeps
            // the number of times a world can grow small.
            grownFrom = mPoolCapacity;
            grownTo = std::min(mPoolCapacity + std::max<u32>(mPoolCapacity, 1), MAX_JOBS);
            // The queue first, so that a job in a new slot always finds room in it.
            grow_queue(grownTo);
            add_slots(grownTo - grownFrom);
            mPoolGrowths.fetch_add(1, std::memory_order_relaxed);
        }
        slot = mFreeSlots;
        mFreeSlots = slot->nextFree;
        ++mLiveJobs;
    }
    if (grownTo != 0) {
        CONJURE_LOG_WARN(
          LOG_PHYSICS,
          "job pool exhausted ({} jobs); grew to {} inside a step; raise physics_settings::maxJobs",
          grownFrom,
          grownTo
        );
    }
    return slot->storage;
}

// The caller holds mPoolMutex.
void jolt_job_system::add_slots(u32 count) {
    std::unique_ptr<job_slot[]> block = std::make_unique<job_slot[]>(count);
    // Linked from the back, so the pool hands the block out front to back.
    for (u32 index = count; index > 0; --index) {
        job_slot &slot = block[index - 1];
        slot.nextFree = mFreeSlots;
        mFreeSlots = &slot;
    }
    mBlocks.push_back(std::move(block));
    mPoolCapacity += count;
}

void jolt_job_system::grow_queue(u32 capacity) {
    const std::scoped_lock lock(mQueueMutex);
    // The waiting jobs keep their order and move to the front of the new ring.
    std::vector<Job *> queue(capacity, nullptr);
    for (u32 index = 0; index < mQueued; ++index) {
        queue[index] = mQueue[(mHead + index) % mCapacity];
    }
    mQueue = std::move(queue);
    mCapacity = capacity;
    mHead = 0;
}
}
