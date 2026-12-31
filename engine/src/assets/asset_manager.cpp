#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/log_category.h"
#include "assets/asset_slot_table.h"
#include "assets/completion_queue.h"
#include "assets/durations.h"
#include "assets/load_pipeline.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

/*===========================================================================*/
/*===========================================================================*/
// asset_load_batch

namespace {
    /// <summary>
    /// A batch member that needs no more waiting. A RELOADING slot keeps its previous payload
    /// published, so a hot reload does not make a complete batch incomplete again. Dependency
    /// gating uses is_terminal() instead: it must wait for a reloading dependency.
    /// </summary>
    bool is_settled(const asset_handle &handle) noexcept {
        if (!handle.is_bound()) {
            return true;
        }
        const asset_state current = handle.state();
        return current == asset_state::LOADED || current == asset_state::RELOADING || current == asset_state::FAILED;
    }
}

asset_load_batch::asset_load_batch() {}

asset_load_batch::asset_load_batch(std::vector<asset_handle> handles) :
    mHandles(std::move(handles)) {}

asset_load_batch::~asset_load_batch() {}

bool asset_load_batch::is_complete() const noexcept {
    for (const asset_handle &handle : mHandles) {
        if (!is_settled(handle)) {
            return false;
        }
    }
    return true;
}

f32 asset_load_batch::progress() const noexcept {
    if (mHandles.empty()) {
        return 1.0f;
    }
    usize settled = 0;
    for (const asset_handle &handle : mHandles) {
        if (is_settled(handle)) {
            ++settled;
        }
    }
    return static_cast<f32>(settled) / static_cast<f32>(mHandles.size());
}

usize asset_load_batch::loaded_count() const noexcept {
    usize loaded = 0;
    for (const asset_handle &handle : mHandles) {
        const asset_state current = handle.state();
        if (current == asset_state::LOADED || current == asset_state::RELOADING) {
            ++loaded;
        }
    }
    return loaded;
}

/*===========================================================================*/
/*===========================================================================*/
// Private state

namespace {
    using detail::asset_slot_table;
    using detail::completion_queue;
    using detail::load_completion;
    using detail::load_stage_result;
    using detail::slot_data;

    constexpr usize priority_index(asset_load_priority priority) noexcept {
        return static_cast<usize>(priority);
    }

    constexpr std::array<asset_load_priority, ASSET_LOAD_PRIORITY_COUNT> DISPATCH_ORDER = {
        asset_load_priority::HIGH,
        asset_load_priority::NORMAL,
        asset_load_priority::LOW,
    };

    struct retired_payload {
        asset_payload payload = make_null_payload();
        u64 retireFrame = 0;
        asset_type_id type = asset_type_id::INVALID;   // so unregistering the type can free it (code sweep A9-1)
    };

    struct pending_event {
        asset_event_kind kind = asset_event_kind::LOADED;
        asset_id id = {};
        asset_type_id type = asset_type_id::INVALID;
        u32 version = 0;
        std::optional<core::error> error = std::nullopt;
    };

    struct subscriber {
        u64 id = 0;
        asset_event_callback callback = {};
    };

    bool asset_manager_is_in_flight(asset_state state) noexcept {
        return state == asset_state::QUEUED || state == asset_state::LOADING || state == asset_state::FINALISING ||
          state == asset_state::RELOADING;
    }
}

struct asset_manager::state {
    core::jobs::job_system *jobs = nullptr;
    std::vector<component_release_listener> releaseListeners = {};   // add_component_release_listener
    u32 maxJobsInFlight = DEFAULT_MAX_JOBS_IN_FLIGHT;
    std::chrono::steady_clock::duration finaliseBudget = {};    // asset_manager_desc::finaliseBudgetSeconds
    std::chrono::steady_clock::duration blockingTimeout = {};   // asset_manager_desc::blockingTimeoutSeconds

    asset_type_registry types = {};
    mutable std::shared_mutex sourcesMutex = {};
    std::vector<std::unique_ptr<asset_source>> sources = {};   // [0] is the primary; guarded by sourcesMutex

    asset_slot_table slots = {};
    std::array<std::deque<u32>, ASSET_LOAD_PRIORITY_COUNT> queues = {};
    u64 nextSequence = 1;
    u32 jobsInFlight = 0;
    completion_queue completions = {};
    std::vector<load_completion> drained = {};
    // One entry per asynchronously waiting stage, priority first and FIFO within each level.
    // Before changing the sort key or clearing awaitingFinalise outside the pass on a reusable
    // slot, leave_finalise_list must erase its entry. A blocking load can temporarily take a stage
    // off the list while keeping awaitingFinalise set for cycle detection.
    std::vector<u32> finalising = {};
    std::vector<u32> failedSlots = {};                         // slots that entered FAILED; compacted by failed_ids
    std::vector<retired_payload> retired = {};
    std::vector<pending_event> events = {};
    std::vector<subscriber> subscribers = {};
    u64 nextSubscription = 1;
    asset_load_hook loadHook = {};
    cache_repair_hook cacheRepairHook = {};
    std::function<std::string(const asset_id &)> loadContext = {};

    core::flat_hash_map<asset_type_id, asset_payload> fallbacks = {};
    core::flat_hash_set<asset_type_id> fallbackAttempted = {};

    u64 frameIndex = 0;
    bool inFrame = false;
    bool blockingWarnedThisFrame = false;
    bool shutDown = false;

    /*-------------------------------------------------------------------*/
    // Sources

    /// <summary>
    /// Reads the blob of an asset from the first source that knows it. The shared lock is held
    /// for the whole read, so swap_source() / add_source() (unique lock) can never destroy a
    /// source while a job is inside its read(); load_cpu then runs on the copy without the lock.
    /// Any thread.
    /// </summary>
    [[nodiscard]] core::result<cooked_blob> read_blob(const asset_id &id) const {
        const std::shared_lock lock(sourcesMutex);
        for (const auto &source : sources) {
            if (source->contains(id)) {
                return source->read(id);
            }
        }
        return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is not in any source", id));
    }

    [[nodiscard]] std::optional<asset_type_id> source_type_of(const asset_id &id) const {
        const std::shared_lock lock(sourcesMutex);
        for (const auto &source : sources) {
            if (source->contains(id)) {
                return source->type_of(id);
            }
        }
        return std::nullopt;
    }

    /*-------------------------------------------------------------------*/
    // Slots

    // The sole writer of the public object/type pair. A reader seeing the new type must also
    // see the withdrawal of the old object. Same-type publication replaces it in a single store.
    void write_slot(
      asset_slot &slot,
      asset_type_id type,
      std::optional<asset_payload> next = std::nullopt,
      bool destroying = false
    ) {
        slot_data &data = slots.data(slot);
        const asset_type_id old = slot.type.load(std::memory_order_acquire);
        const bool published = data.payload != nullptr;
        slot.object.store(next.has_value() ? next->get() : nullptr, std::memory_order_release);
        slot.componentValuesStripped.store(false, std::memory_order_release);
        if (published && !destroying) {
            retired.push_back(retired_payload{std::move(data.payload), frameIndex, old});
            if (!next.has_value()) {
                const u32 version = slot.version.load(std::memory_order_acquire) + 1;
                events.push_back(pending_event{
                  .kind = asset_event_kind::UNLOADED, .id = slot.id, .type = old, .version = version
                });
            }
        }
        if (next.has_value() || (published && !destroying)) {
            slot.version.fetch_add(1, std::memory_order_acq_rel);
        }
        if (old != type) {
            CONJURE_ASSERT(slot.object.load() == nullptr, "asset {} cannot change type with a live object", slot.id);
            CONJURE_ASSERT(type != asset_type_id::INVALID, "asset {} cannot lose its type", slot.id);
            slot.type.store(type, std::memory_order_release);
        }
        data.payload = next.has_value() ? std::move(*next) : make_null_payload();
    }

    [[nodiscard]] asset_slot *find_or_create(const asset_id &id, bool refreshUnloaded = false) {
        bool created = false;
        asset_slot *slot = slots.find_or_create(id, created);
        if (slot == nullptr) {
            return nullptr;
        }
        if (slot->type.load(std::memory_order_acquire) == asset_type_id::INVALID &&
            slots.data(*slot).pendingType == asset_type_id::INVALID) {
            const std::optional<asset_type_id> known = source_type_of(id);
            if (known.has_value()) {
                write_slot(*slot, *known);
            }
        } else if (refreshUnloaded && slot->state.load(std::memory_order_acquire) == asset_state::UNLOADED) {
            static_cast<void>(refresh_type(*slot));
        }
        return slot;
    }

    void set_state(asset_slot &slot, asset_state newState) noexcept {
        slot.state.store(newState, std::memory_order_release);
    }

    void finish_attempt(
      asset_slot &slot,
      slot_data &data,
      asset_event_kind kind,
      std::optional<core::error> error = std::nullopt
    ) {
        pending_event event = {};
        event.kind = kind;
        event.id = slot.id;
        event.type = slot.type.load(std::memory_order_acquire);
        event.version = slot.version.load(std::memory_order_acquire);
        event.error = std::move(error);
        events.push_back(std::move(event));
        data.wasTerminal = true;
        const asset_state terminal = kind == asset_event_kind::FAILED ? asset_state::FAILED : asset_state::LOADED;
        if (data.refreshRequested) {
            queue_refresh(slot, data, terminal);
        } else {
            set_state(slot, terminal);
        }
    }

    void enqueue(asset_slot &slot, slot_data &data, asset_load_priority priority) {
        CONJURE_ASSERT(!data.jobOutstanding, "asset {} is still owned by its worker", slot.id);
        data.priority = priority;
        data.sequence = nextSequence;
        ++nextSequence;
        data.queued = true;
        queues[priority_index(priority)].push_back(slot.index);
    }

    // A request to change importer supersedes the whole stage, even during a same-type reload.
    // A running job keeps its handle and type until drain, so blocking loads and shutdown still wait.
    void retype(asset_slot &slot, slot_data &data, asset_type_id type, bool inlineLoad = false) {
        const asset_state current = slot.state.load(std::memory_order_acquire);
        write_slot(slot, data.jobOutstanding ? slot.type.load(std::memory_order_acquire) : type);
        leave_finalise_list(slot, data);
        data.cpuOutput = make_null_payload();
        data.pendingDependencyHandles.clear();
        data.dependencyHandles.clear();
        data.dependencyIds.clear();
        data.payloadBytes = 0;
        data.pendingPayloadBytes = 0;
        data.lastError.reset();
        data.isReload = false;
        data.refreshRequested = false;
        data.dependencyFailureWarned = false;
        if (data.jobOutstanding || inlineLoad) {
            data.pendingType = data.jobOutstanding ? type : asset_type_id::INVALID;
            set_state(slot, asset_state::LOADING);
        } else if (current != asset_state::UNLOADED) {
            set_state(slot, asset_state::QUEUED);
            if (!data.queued) {
                enqueue(slot, data, data.priority);
            }
        }
    }

    // True only when a new type supersedes a request. First discovery keeps a matching decode.
    [[nodiscard]] bool refresh_type(asset_slot &slot) {
        const std::optional<asset_type_id> known = source_type_of(slot.id);
        slot_data &data = slots.data(slot);
        if (!known.has_value() || *known == asset_type_id::INVALID || *known == data.pendingType) {
            return false;
        }
        const asset_type_id current = slot.type.load(std::memory_order_acquire);
        const asset_state slotState = slot.state.load(std::memory_order_acquire);
        if (current == asset_type_id::INVALID && asset_manager_is_in_flight(slotState)) {
            write_slot(slot, *known);
        } else if (*known == current && data.pendingType == asset_type_id::INVALID) {
            data.provisional = false;
        } else if (!data.provisional) {
            retype(slot, data, *known);
            return true;
        }
        return false;   // a provisional bind must still agree with its first blob
    }

    /*-------------------------------------------------------------------*/
    // Pipeline stages

    void dispatch() {
        for (const asset_load_priority priority : DISPATCH_ORDER) {
            std::deque<u32> &queue = queues[priority_index(priority)];
            while (!queue.empty() && jobsInFlight < maxJobsInFlight) {
                const u32 index = queue.front();
                queue.pop_front();

                asset_slot &slot = slots.at(index);
                slot_data &data = slots.data(slot);
                const asset_state current = slot.state.load(std::memory_order_acquire);
                const bool live = data.queued && data.priority == priority &&
                  (current == asset_state::QUEUED || current == asset_state::RELOADING);
                if (!live) {
                    continue;   // stale entry: the slot was taken inline, re-prioritised or reset
                }
                data.queued = false;
                if (current == asset_state::QUEUED) {
                    set_state(slot, asset_state::LOADING);
                }
                schedule_load(slot, data);
            }
        }
    }

    void schedule_load(asset_slot &slot, slot_data &data) {
        CONJURE_ASSERT(!data.jobOutstanding, "asset {} already has a load job in flight", slot.id);
        ++data.generation;
        ++jobsInFlight;
        data.jobOutstanding = true;
        const u32 index = slot.index;
        const u32 generation = data.generation;
        const asset_id id = slot.id;
        const asset_type_id expected = slot.type.load(std::memory_order_acquire);
        data.jobType = expected;
        data.decodingType.store(asset_type_id::INVALID);
        std::atomic<asset_type_id> *decoding = &data.decodingType;
        state *self = this;
        data.job = jobs->schedule([self, index, generation, id, expected, decoding]() {
            load_completion completion = {};
            completion.slotIndex = index;
            completion.generation = generation;
            core::result<cooked_blob> blob = self->read_blob(id);
            asset_type_id checked = expected;
            if (expected == asset_type_id::INVALID && blob.has_value()) {
                // Announce the actual decoder before rechecking the source. If removal already
                // saw a different record, reject the old bytes before looking up their loader.
                // Otherwise type_in_use protects it through drain. See the asset_source class summary for ordering.
                decoding->store(blob.value().header.type);
                checked = self->source_type_of(id).value_or(asset_type_id::INVALID);
            }
            load_stage_result stage = detail::load_cpu_stage(self->types, id, checked, std::move(blob));
            completion.header = stage.header;
            completion.dependencies = std::move(stage.dependencies);
            completion.output = std::move(stage.output);
            self->completions.push(std::move(completion));
        });
    }

    /// <summary>
    /// Runs the worker stage inline on the caller (load_blocking).
    /// </summary>
    [[nodiscard]] load_stage_result run_stage_inline(const asset_slot &slot) const {
        return detail::load_cpu_stage(types, slot.id, slot.type.load(std::memory_order_acquire), read_blob(slot.id));
    }

    void drain_completions() {
        completions.drain(drained);
        for (load_completion &completion : drained) {
            // Every scheduled job produces exactly one completion, so the in-flight count comes
            // down here whatever became of the slot meanwhile; dispatch concurrency never leaks.
            if (jobsInFlight > 0) {
                --jobsInFlight;
            }
            asset_slot &slot = slots.at(completion.slotIndex);
            slot_data &data = slots.data(slot);
            if (completion.generation != data.generation || !data.jobOutstanding) {
                continue;   // superseded by a later load
            }
            data.jobOutstanding = false;
            data.job.reset();
            // A first record can arrive during an untyped read. Keep a matching decode, but retry
            // an earlier miss or obsolete blob under the confirmed type, even if the job just finished.
            if (data.jobType == asset_type_id::INVALID && !data.provisional &&
                data.pendingType == asset_type_id::INVALID) {
                const asset_type_id learned = slot.type.load(std::memory_order_acquire);
                data.pendingType = learned == completion.header.type ? asset_type_id::INVALID : learned;
            }
            if (data.pendingType != asset_type_id::INVALID) {
                // The worker's old type is still protected up to this drain. No stale output
                // reaches the replacement loader, even if the source changed back in between.
                write_slot(slot, std::exchange(data.pendingType, asset_type_id::INVALID));
                data.refreshRequested = false;   // the replacement has yet to read its blob
                if (!shutDown && !data.loadCancelled) {
                    set_state(slot, asset_state::QUEUED);
                    enqueue(slot, data, data.priority);
                    continue;
                }
            }
            if (shutDown || data.loadCancelled) {
                // A cancelled load's result is dropped unread, so a source that has lost the asset meanwhile
                // (the caller deleted it on purpose) reports nothing (code sweep FT10).
                discard_in_flight(slot, data);
                continue;
            }
            const asset_state current = slot.state.load(std::memory_order_acquire);
            if (current != asset_state::LOADING && current != asset_state::RELOADING) {
                continue;   // the slot left the pipeline while the job ran: its result is stale
            }
            load_stage_result stage = {
              .header = completion.header,
              .dependencies = std::move(completion.dependencies),
              .output = std::move(completion.output),
            };
            accept_stage(slot, data, std::move(stage));
        }
        drained.clear();
    }

    /// <summary>
    /// Accepts a matching decode for finalisation or fails the stage. A confirmed header conflict
    /// matching the current record requeues the new type or retries an inline load once.
    /// </summary>
    void accept_stage(asset_slot &slot, slot_data &data, load_stage_result &&stage, bool inlineLoad = false) {
        // The source may have changed between dispatch and read. Only a confirmed slot and
        // a matching record can turn a header conflict into a fresh load.
        const asset_type_id expected = slot.type.load(std::memory_order_acquire);
        const bool conflict = stage.output.has_value() ?
          expected != asset_type_id::INVALID && stage.header.type != expected :
          stage.output.get_error().is(assets_error::TYPE_MISMATCH);
        if (conflict && !data.provisional && stage.header.type != asset_type_id::INVALID &&
            stage.header.type != expected && source_type_of(slot.id) == stage.header.type) {
            retype(slot, data, stage.header.type, inlineLoad);
            if (!inlineLoad) {
                return;
            }
            stage = run_stage_inline(slot);   // retry once, with the new type
        }
        if (!stage.output.has_value()) {
            core::error failure = std::move(stage.output).get_error();
            // Both blocking and queued reads arrive here on the main thread, even before the first update.
            if (cacheRepairHook && stage.header.type == asset_type_id::INVALID &&
                failure.is(assets_error::CACHE_CORRUPT)) {
                const auto marked = cacheRepairHook(slot.id);
                if (!marked.has_value()) {
                    failure = core::make_error(
                      assets_error::CACHE_CORRUPT,
                      std::format("{}; cannot save cache repair: {}", failure.message(), marked.get_error().message())
                    );
                }
            }
            fail(slot, data, std::move(failure));
            return;
        }

        if (slot.type.load(std::memory_order_acquire) == asset_type_id::INVALID) {
            write_slot(slot, stage.header.type);
        }
        if (stage.header.type != slot.type.load(std::memory_order_acquire)) {
            // An untyped job can finish after a typed bind. Never pass its output to a different loader.
            fail(
              slot,
              data,
              core::make_error(
                assets_error::TYPE_MISMATCH,
                std::format("asset {} was bound to another type while loading", slot.id)
              )
            );
            return;
        }
        data.provisional = false;
        data.cpuOutput = std::move(stage.output).value();
        data.dependencyIds = std::move(stage.dependencies);
        data.pendingPayloadBytes = stage.header.payloadSize;
        data.pendingDependencyHandles.clear();
        before_load(data.dependencyIds);
        for (const asset_id &dependency : data.dependencyIds) {
            data.pendingDependencyHandles.push_back(load(dependency, data.priority, false));
        }

        std::vector<u32> cycle = {};
        while (finds_cycle(slot.index, cycle)) {
            // A job may have read the old direction of a dependency before a refresh. Retire every
            // obsolete stage on that cycle and check again for other cycles through this slot.
            bool restarted = false;
            for (const u32 member : cycle) {
                asset_slot &memberSlot = slots.at(member);
                slot_data &memberData = slots.data(memberSlot);
                if (memberData.refreshRequested) {
                    restart_stage(memberSlot, memberData);
                    restarted = true;
                }
            }
            if (data.queued) {
                return;
            }
            if (restarted) {
                continue;
            }
            for (const u32 member : cycle) {
                asset_slot &memberSlot = slots.at(member);
                slot_data &memberData = slots.data(memberSlot);
                fail(
                  memberSlot,
                  memberData,
                  core::make_error(
                    assets_error::CYCLIC_DEPENDENCY,
                    std::format("asset {} is part of a dependency cycle", memberSlot.id)
                  )
                );
            }
            return;
        }

        set_state(slot, data.isReload ? asset_state::RELOADING : asset_state::FINALISING);
        data.awaitingFinalise = true;
        insert_finaliser(slot.index);
    }

    /// <summary>
    /// Iterative depth-first search from 'start' (whose dependency list was just received) over
    /// the slots waiting to finalise. Only those lists are authoritative: a QUEUED, LOADING or
    /// in-flight RELOADING slot still carries the ids of its previous blob, and it runs its own
    /// check when its stage completes, so following it would report cycles that no longer exist
    /// (a user reversing a dependency, for instance). Terminal and UNLOADED slots cannot be
    /// waiting on anything. Fills 'outCycle' with the members of the first cycle through 'start'.
    /// </summary>
    [[nodiscard]] bool finds_cycle(u32 start, std::vector<u32> &outCycle) {
        struct frame {
            u32 index = 0;
            usize nextDependency = 0;
        };
        std::vector<frame> path = {};
        core::flat_hash_set<u32> visited = {};
        path.push_back(frame{start, 0});
        visited.insert(start);

        while (!path.empty()) {
            frame &current = path.back();
            const slot_data &data = slots.data(slots.at(current.index));
            if (current.nextDependency >= data.dependencyIds.size()) {
                path.pop_back();
                continue;
            }
            const asset_slot *next = slots.find(data.dependencyIds[current.nextDependency]);
            ++current.nextDependency;
            if (next == nullptr) {
                continue;
            }
            if (next->index == start) {
                outCycle.clear();
                for (const frame &member : path) {
                    outCycle.push_back(member.index);
                }
                return true;
            }
            if (!slots.data(*next).awaitingFinalise || !visited.insert(next->index).second) {
                continue;
            }
            path.push_back(frame{next->index, 0});
        }
        return false;
    }

    [[nodiscard]] bool dependencies_terminal(const slot_data &data) const noexcept {
        for (const asset_handle &dependency : data.pendingDependencyHandles) {
            if (!dependency.is_terminal()) {
                return false;
            }
        }
        return true;
    }

    void insert_finaliser(u32 index) {
        CONJURE_ASSERT(
          std::find(finalising.begin(), finalising.end(), index) == finalising.end(),
          "asset slot {} already awaits finalise",
          index
        );
        // Jobs can finish out of order. Priorities and sequence numbers stay fixed until
        // the slot leaves this list, so a frame with no arrivals needs no sorting.
        const auto before = [this](u32 left, u32 right) {
            const slot_data &a = slots.data(slots.at(left));
            const slot_data &b = slots.data(slots.at(right));
            if (a.priority != b.priority) {
                return a.priority > b.priority;
            }
            return a.sequence < b.sequence;
        };
        const auto position = std::upper_bound(finalising.begin(), finalising.end(), index, before);
        finalising.insert(position, index);
    }

    void leave_finalise_list(const asset_slot &slot, slot_data &data) {
        // finalise_slot clears the flag before it can fail. The pass itself compacts that
        // entry, so an error there must never erase from the vector being traversed.
        if (data.awaitingFinalise) {
            data.awaitingFinalise = false;
            std::erase(finalising, slot.index);
        }
    }

    void finalise_pass() {
        if (finalising.empty()) {
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        usize remaining = 0;
        bool budgetExhausted = false;
        for (const u32 index : finalising) {
            asset_slot &slot = slots.at(index);
            slot_data &data = slots.data(slot);
            if (!data.awaitingFinalise) {
                continue;   // defensive: an abandoned stage should already have left the list
            }
            if (budgetExhausted || !dependencies_terminal(data)) {
                finalising[remaining] = index;
                ++remaining;
                continue;
            }
            finalise_slot(slot, data);
            budgetExhausted = std::chrono::steady_clock::now() - start >= finaliseBudget;
        }
        finalising.resize(remaining);
    }

    void finalise_slot(asset_slot &slot, slot_data &data) {
        data.awaitingFinalise = false;
        const asset_type_id type = slot.type.load(std::memory_order_acquire);
        const asset_loader *loader = types.find_loader(type);
        if (loader == nullptr) {
            fail(
              slot,
              data,
              core::make_error(
                assets_error::NO_LOADER,
                std::format("no loader for type {:#x}", static_cast<u64>(type))
              )
            );
            return;
        }

        finalise_context context = {};
        context.id = slot.id;
        context.dependencies = data.pendingDependencyHandles;
        context.frameIndex = frameIndex;
        context.isReload = data.isReload;
        finalise_notes notes = {};
        context.notes = &notes;
        core::result<asset_payload> finished = loader->finalise(context, std::move(data.cpuOutput));
        data.cpuOutput = make_null_payload();
        // After the loader, which may have said in its own words that a dependency is missing and what that
        // means for this asset. Only what it did not name gets the general line.
        for (const asset_handle &dependency : data.pendingDependencyHandles) {
            const bool named = std::find(notes.reportedMissing.begin(), notes.reportedMissing.end(), dependency.id()) !=
              notes.reportedMissing.end();
            if (dependency.state() == asset_state::FAILED && !named && !data.dependencyFailureWarned) {
                data.dependencyFailureWarned = true;
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "asset {} depends on {} which failed to load; it will read the fallback",
                  slot.id,
                  dependency.id()
                );
            }
        }
        if (!finished.has_value()) {
            const core::error &failure = finished.get_error();
            if (failure.is_category<assets_error>()) {
                fail(slot, data, failure);
            } else {
                fail(
                  slot,
                  data,
                  core::make_error(
                    assets_error::FINALISE_FAILED,
                    std::format("finalise of {} failed: {}", slot.id, failure.to_string())
                  )
                );
            }
            return;
        }
        publish(slot, data, std::move(finished).value(), notes.tookStrippedValues);
    }

    /// <summary>
    /// Queue a reload of a resident payload or a retry of a failed first load. Do this before dependents
    /// can see the slot as terminal and before collect() can unload the just-published payload.
    /// </summary>
    void queue_refresh(asset_slot &slot, slot_data &data, asset_state previous) {
        data.refreshRequested = false;
        data.isReload = previous == asset_state::LOADED;
        if (!data.isReload) {
            data.lastError.reset();
        }
        set_state(slot, data.isReload ? asset_state::RELOADING : asset_state::QUEUED);
        enqueue(slot, data, data.priority);
    }

    [[nodiscard]] bool dependents_hold_copy(asset_type_id type) const noexcept {
        const asset_type_desc *desc = types.find(type);
        return desc != nullptr && has_flag(desc->flags, asset_type_flags::DEPENDENTS_HOLD_COPY);
    }

    /// <summary>
    /// A slot whose type is flagged DEPENDENTS_HOLD_COPY has published again: every asset that depends on it took
    /// the payload before into its own, and so did every asset that depends on one of those, as far out as the
    /// flagged types go. All of them are queued here, at once: one that is loaded loads again, and one that failed
    /// is tried again, since it may have failed on what it took. Each then waits in finalise for what it depends
    /// on, so each loads once, and from the inside out, whichever way the first one came (a change on disk, a
    /// deferred reload, a retry, a module that came back). Queued one level at a time, a file that holds this slot
    /// both by itself and inside another prefab loaded too early, with a mix of new and old parts, and then again.
    /// One whose load is in flight needs nothing itself: its finalise waits and reads the new payload. A dependent
    /// this slot depends on itself is left alone and reported: the two lie in a circle, and each would wake the
    /// other without end.
    /// </summary>
    void reload_holders(const asset_slot &published) {
        if (!dependents_hold_copy(published.type.load(std::memory_order_acquire))) {
            return;
        }
        std::vector<std::vector<u32>> dependents(slots.size());
        for (u32 index = 0; index < slots.size(); ++index) {
            for (const asset_id &dependency : slots.data(slots.at(index)).dependencyIds) {
                const asset_slot *on = slots.find(dependency);
                if (on != nullptr && on->index != index) {
                    dependents[on->index].push_back(index);
                }
            }
        }
        if (dependents[published.index].empty()) {
            return;
        }
        std::vector<bool> below(slots.size(), false);      // what this slot depends on, at any depth
        std::vector<u32> open = {published.index};
        while (!open.empty()) {
            const u32 index = open.back();
            open.pop_back();
            for (const asset_id &dependency : slots.data(slots.at(index)).dependencyIds) {
                const asset_slot *next = slots.find(dependency);
                if (next != nullptr && next->index != published.index && !below[next->index]) {
                    below[next->index] = true;
                    open.push_back(next->index);
                }
            }
        }
        std::vector<u32> holders = {};
        std::vector<bool> seen(slots.size(), false);
        seen[published.index] = true;
        open.push_back(published.index);
        while (!open.empty()) {
            const u32 inner = open.back();
            open.pop_back();
            for (const u32 index : dependents[inner]) {
                if (seen[index]) {
                    continue;
                }
                seen[index] = true;
                const asset_slot &holder = slots.at(index);
                if (below[index]) {
                    CONJURE_LOG_ERROR(
                      LOG_ASSETS,
                      "asset {} holds {} and is held by it (CYCLIC_DEPENDENCY), so neither can take the other's new "
                      "version, and both fail at the next start. Take one of the two files out of the project folder, "
                      "delete its placeholder in the other, save that, and put the file back",
                      holder.id,
                      published.id
                    );
                    continue;
                }
                const asset_state current = holder.state.load(std::memory_order_acquire);
                // Neither state has a stage awaiting finalise, so the list being finalised stays as it is.
                if (!slots.data(holder).jobOutstanding &&
                    (current == asset_state::LOADED || current == asset_state::FAILED)) {
                    holders.push_back(index);
                } else if (!asset_manager_is_in_flight(current)) {
                    continue;   // unloaded: it holds no copy, and nothing that is loaded can depend on it
                }
                if (dependents_hold_copy(holder.type.load(std::memory_order_acquire))) {
                    open.push_back(index);
                }
            }
        }
        for (const u32 index : holders) {
            const asset_slot &holder = slots.at(index);
            if (holder.state.load(std::memory_order_acquire) == asset_state::LOADED) {
                reload(holder.id);
            } else {
                retry_failed(holder.id);
            }
        }
    }

    void publish(asset_slot &slot, slot_data &data, asset_payload &&payload, bool tookStrippedValues) {
        const bool wasReload = data.isReload;
        const bool seenBefore = data.wasTerminal;
        write_slot(slot, slot.type.load(std::memory_order_acquire), std::move(payload));
        // What the payload took from a dependency that lost values to a module is missing here too. The loader
        // says whether it took any: an asset that only names such a dependency, or holds an own whole copy of
        // what it once held, is complete.
        if (tookStrippedValues) {
            slot.componentValuesStripped.store(true, std::memory_order_release);
        }
        data.dependencyHandles = std::move(data.pendingDependencyHandles);
        data.pendingDependencyHandles.clear();
        data.payloadBytes = data.pendingPayloadBytes;
        data.lastError.reset();
        data.isReload = false;
        finish_attempt(slot, data, wasReload ? asset_event_kind::RELOADED : asset_event_kind::LOADED);
        // A slot that nothing has seen loaded or failed has no dependent that was finalised. One that is loading
        // once more already (a second change during the first load) wakes them too: they wait for that load, and
        // take this payload if it fails, where they used to keep the one before for good.
        const asset_state now = slot.state.load(std::memory_order_acquire);
        if (seenBefore && (now == asset_state::LOADED || now == asset_state::RELOADING)) {
            reload_holders(slot);
        }
    }

    void fail(asset_slot &slot, slot_data &data, core::error failure) {
        if (slot.state.load(std::memory_order_acquire) == asset_state::FAILED && !data.isReload) {
            return;   // already reported
        }
        // The job handle is left alone: an outstanding job still drains (and is waited for at
        // shutdown) through drain_completions(), which owns the in-flight accounting.
        data.cpuOutput = make_null_payload();
        data.pendingDependencyHandles.clear();
        // A cycle can fail a waiting stage between passes. A retry gets a new sequence number.
        leave_finalise_list(slot, data);
        const std::string owner = loadContext ? loadContext(slot.id) : std::string();
        const std::string suffix = owner.empty() ? std::string() : std::format(" ({})", owner);
        data.lastError = failure;
        if (data.isReload) {
            // The old payload stays published, and so do its dependencies.
            data.isReload = false;
            restore_published_dependencies(data);
            CONJURE_LOG_WARN(LOG_ASSETS, "reload of asset {} failed: {}{}", slot.id, failure.to_string(), suffix);
            finish_attempt(slot, data, asset_event_kind::RELOAD_FAILED, std::move(failure));
            return;
        }
        if (!data.inFailedList) {
            data.inFailedList = true;
            failedSlots.push_back(slot.index);
        }
        if (failure.is(assets_error::NOT_FOUND)) {
            if (!data.notFoundLogged) {
                data.notFoundLogged = true;
                CONJURE_LOG_ERROR(LOG_ASSETS, "asset {} failed to load: {}{}", slot.id, failure.to_string(), suffix);
            }
        } else {
            CONJURE_LOG_WARN(LOG_ASSETS, "asset {} failed to load: {}{}", slot.id, failure.to_string(), suffix);
        }
        finish_attempt(slot, data, asset_event_kind::FAILED, std::move(failure));
    }

    void discard_in_flight(asset_slot &slot, slot_data &data) {
        data.cpuOutput = make_null_payload();
        data.pendingDependencyHandles.clear();
        leave_finalise_list(slot, data);
        data.queued = false;
        data.loadCancelled = false;
        data.refreshRequested = false;
        if (!data.jobOutstanding) {
            data.job.reset();
        }
        if (data.isReload) {
            data.isReload = false;
            restore_published_dependencies(data);
            set_state(slot, asset_state::LOADED);
            return;
        }
        set_state(slot, asset_state::UNLOADED);
    }

    /// <summary>
    /// accept_stage() replaced the dependency list with the one of the load in flight; when that
    /// load is abandoned the published payload's list (the ids of its dependency handles) is back.
    /// </summary>
    void restore_published_dependencies(slot_data &data) {
        data.dependencyIds.clear();
        for (const asset_handle &dependency : data.dependencyHandles) {
            data.dependencyIds.push_back(dependency.id());
        }
    }

    void retire_pass() {
        std::erase_if(retired, [this](const retired_payload &item) {
            return item.retireFrame + RETIRE_FRAMES <= frameIndex;
        });
    }

    /// <summary>
    /// Frees the retired payloads of a type now, without waiting RETIRE_FRAMES: the type is being
    /// unregistered, and its deleter is code of the module that registered it, which may close its
    /// binary right after (code sweep A9-1). A pointer to such a payload is only usable by code that
    /// knows the type, and that code goes with the module.
    /// </summary>
    void release_retired(asset_type_id type) {
        std::erase_if(retired, [type](const retired_payload &item) {
            return item.type == type;
        });
    }

    void fire_events() {
        if (events.empty()) {
            return;
        }
        std::vector<pending_event> firing = {};
        firing.swap(events);

        // The copy keeps a running callback alive; the live list decides who is still called; a
        // subscriber added during delivery starts with the next update().
        const std::vector<subscriber> listeners = subscribers;
        for (const pending_event &pending : firing) {
            asset_event event = {};
            event.kind = pending.kind;
            event.id = pending.id;
            event.type = pending.type;
            event.version = pending.version;
            event.error = pending.error.has_value() ? &*pending.error : nullptr;
            for (const subscriber &listener : listeners) {
                if (listener.callback && is_subscribed(listener.id)) {
                    listener.callback(event);
                }
            }
        }
    }

    [[nodiscard]] bool is_subscribed(u64 subscriptionId) const noexcept {
        return std::any_of(subscribers.begin(), subscribers.end(), [subscriptionId](const subscriber &listener) {
            return listener.id == subscriptionId;
        });
    }

    /*-------------------------------------------------------------------*/
    // Public operations implemented on the state

    void before_load(std::span<const asset_id> ids) const {
        if (loadHook && !shutDown && !ids.empty()) {
            loadHook(ids);
        }
    }

    [[nodiscard]] asset_handle load(const asset_id &id, asset_load_priority priority, bool refresh = true) {
        asset_slot *slot = find_or_create(id, refresh && !shutDown);
        if (slot == nullptr) {
            return asset_handle();
        }
        slot_data &data = slots.data(*slot);
        const asset_state current = slot->state.load(std::memory_order_acquire);
        if (current == asset_state::UNLOADED) {
            if (shutDown) {
                fail(*slot, data, core::make_error(assets_error::SHUTTING_DOWN, "the asset manager is shut down"));
            } else {
                set_state(*slot, asset_state::QUEUED);
                enqueue(*slot, data, priority);
            }
        } else if (current == asset_state::QUEUED && priority > data.priority && data.queued) {
            enqueue(*slot, data, priority);   // the old queue entry becomes stale
        } else if (current == asset_state::LOADING) {
            data.loadCancelled = false;   // asked for again before the cancelled job drained: its result counts
        }
        return asset_handle(slot);
    }

    [[nodiscard]] bool cancel_load(const asset_id &id) {
        asset_slot *slot = slots.find(id);
        if (slot == nullptr || shutDown) {
            return false;
        }
        if (slot->strongRefs.load(std::memory_order_acquire) != 0) {
            return false;   // a handle (a caller's or a dependent's) still waits for the load
        }
        slot_data &data = slots.data(*slot);
        if (data.pinned) {
            return false;   // pin() asked for the asset to stay resident
        }
        const asset_state current = slot->state.load(std::memory_order_acquire);
        if (current == asset_state::LOADING && data.jobOutstanding) {
            // The job owns the slot until its completion drains; drain_completions() then drops the result.
            data.loadCancelled = true;
            return true;
        }
        if (current != asset_state::QUEUED && current != asset_state::LOADING && current != asset_state::FINALISING) {
            return false;   // not in a first load: UNLOADED, LOADED, RELOADING or FAILED
        }
        leave_finalise_list(*slot, data);
        discard_in_flight(*slot, data);   // a queue entry left behind is stale (queued is false)
        data.dependencyIds.clear();       // the list of a stage nothing will finalise
        return true;
    }

    void reload(const asset_id &id) {
        asset_slot *slot = slots.find(id);
        if (slot == nullptr || shutDown) {
            return;
        }
        const asset_type_id previous = slot->type.load(std::memory_order_acquire);
        if (refresh_type(*slot)) {
            return;
        }
        slot_data &data = slots.data(*slot);
        const asset_state current = slot->state.load(std::memory_order_acquire);
        if (current == asset_state::LOADED) {
            queue_refresh(*slot, data, current);
        } else if (data.awaitingFinalise) {
            restart_stage(*slot, data);
        } else if (data.jobOutstanding && previous != asset_type_id::INVALID &&
          data.pendingType == asset_type_id::INVALID) {
            // A queued stage or pending replacement will read the new bytes anyway.
            data.refreshRequested = true;
        }
    }

    void retry_failed(const asset_id &id) {
        asset_slot *slot = slots.find(id);
        if (slot == nullptr || shutDown) {
            return;
        }
        if (slot->state.load(std::memory_order_acquire) != asset_state::FAILED || refresh_type(*slot)) {
            return;
        }
        queue_refresh(*slot, slots.data(*slot), asset_state::FAILED);
    }

    /// <summary>
    /// A refresh or component release invalidated a load_cpu output. Destroy the output now and
    /// the stage runs again from the blob. A first load goes back to QUEUED; a reload stays RELOADING with its
    /// published payload's dependency list back, as when it is abandoned.
    /// </summary>
    void restart_stage(asset_slot &slot, slot_data &data) {
        data.refreshRequested = false;
        data.cpuOutput = make_null_payload();
        data.pendingDependencyHandles.clear();
        leave_finalise_list(slot, data);
        if (data.isReload) {
            restore_published_dependencies(data);
        } else {
            data.dependencyIds.clear();
            set_state(slot, asset_state::QUEUED);
        }
        enqueue(slot, data, data.priority);
    }

    u32 release_component_values(std::span<const u16> componentIds, component_release_reason reason) {
        if (shutDown || componentIds.empty()) {
            return 0;
        }
        // A finished job's output lands in its slot first, so the loaders see it; a stale one is destroyed here,
        // while the module's binary is still mapped.
        drain_completions();
        const bool decodeAgain = reason == component_release_reason::MODULE_CHANGE;
        u32 released = 0;
        for (u32 index = 0; index < slots.size(); ++index) {
            asset_slot &slot = slots.at(index);
            slot_data &data = slots.data(slot);
            const asset_loader *loader = types.find_loader(slot.type.load(std::memory_order_acquire));
            if (loader == nullptr) {
                continue;
            }
            const asset_state current = slot.state.load(std::memory_order_acquire);
            bool held = false;
            // Under either reason: the slot stays a consistent queued load. After a SHUTDOWN release the engine
            // runs no update() or load_blocking() before shutdown(), which drops the queue entry, so nothing decodes
            // again.
            if (data.cpuOutput != nullptr &&
                loader->release_component_values(data.cpuOutput, asset_payload_stage::INTERMEDIATE, componentIds)) {
                restart_stage(slot, data);
                held = true;
            }
            if (data.payload != nullptr &&
                loader->release_component_values(data.payload, asset_payload_stage::PUBLISHED, componentIds)) {
                if (decodeAgain) {
                    // The old payload is no longer a complete copy. A failed reload retains it, so only
                    // write_slot can clear this mark. A RELOADING asset already has another decode pending.
                    slot.componentValuesStripped.store(true, std::memory_order_release);
                }
                held = true;
            }
            // After a failed read the old payload has no more values to release. A later module change
            // can make the file readable again, so retry even when this pass released nothing.
            if (decodeAgain && current == asset_state::LOADED &&
                slot.componentValuesStripped.load(std::memory_order_acquire)) {
                reload(slot.id);
            }
            if (!held) {
                continue;
            }
            ++released;
            if (decodeAgain) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "asset {} held component values made by a module that is unloading; they were destroyed and the "
                  "asset decodes again",
                  slot.id
                );
            }
        }
        for (retired_payload &item : retired) {
            const asset_loader *loader = types.find_loader(item.type);
            if (loader != nullptr && item.payload != nullptr) {
                static_cast<void>(
                  loader->release_component_values(item.payload, asset_payload_stage::PUBLISHED, componentIds)
                );
            }
        }
        for (auto &fallback : fallbacks) {
            const asset_loader *loader = types.find_loader(fallback.first);
            if (loader != nullptr && fallback.second != nullptr) {
                static_cast<void>(
                  loader->release_component_values(fallback.second, asset_payload_stage::PUBLISHED, componentIds)
                );
            }
        }
        if (!decodeAgain && released > 0) {
            CONJURE_LOG_DEBUG(
              LOG_ASSETS,
              "{} assets dropped component values made by a module that is unloading at shutdown",
              released
            );
        }
        return released;
    }

    [[nodiscard]] core::result<asset_handle> load_blocking(const asset_id &id, blocking_load_warning warning) {
        if (shutDown) {
            return core::make_error(assets_error::SHUTTING_DOWN, "the asset manager is shut down");
        }
        asset_slot *slot = find_or_create(id, true);
        if (slot == nullptr) {
            return core::error(core::error_code::INVALID_ARGUMENT, "cannot load the null asset id");
        }
        slots.data(*slot).loadCancelled = false;   // asked for again: a cancelled job's result counts
        if (inFrame && warning != blocking_load_warning::EXPECTED && !blockingWarnedThisFrame) {
            blockingWarnedThisFrame = true;
            if (warning == blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "AssetRef.LoadBlocking() of {} inside frame {} is a hitch; prefer AssetRef.Load() and check "
                  "IsLoaded on a later frame",
                  id,
                  frameIndex
                );
            } else {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "load_blocking({}) inside frame {} is a hitch; prefer load() or load_batch()",
                  id,
                  frameIndex
                );
            }
        }

        blocking_context context = {};
        context.deadline = std::chrono::steady_clock::now() + blockingTimeout;
        core::result<void> loaded = load_blocking_slot(*slot, context);
        if (!loaded.has_value()) {
            return std::move(loaded).get_error();
        }
        return asset_handle(slot);
    }

    /// <summary>
    /// Slots on the blocking walk and the deadline shared by dependencies and follow-up reads.
    /// </summary>
    struct blocking_context {
        core::flat_hash_set<u32> visiting = {};
        std::chrono::steady_clock::time_point deadline = {};
        bool boundedBatch = false;
    };

    /// <summary>
    /// True while a scheduled job is responsible for the slot: a first load (LOADING) or a reload
    /// that was dispatched (RELOADING whose job has not drained yet).
    /// </summary>
    [[nodiscard]] static bool job_owns_slot(const asset_slot &slot, const slot_data &data) noexcept {
        const asset_state current = slot.state.load(std::memory_order_acquire);
        if (current == asset_state::LOADING) {
            return true;
        }
        return current == asset_state::RELOADING && !data.queued && data.jobOutstanding;
    }

    [[nodiscard]] core::error cycle_error(const asset_slot &slot) const {
        return core::make_error(
          assets_error::CYCLIC_DEPENDENCY,
          std::format("asset {} is part of a dependency cycle", slot.id)
        );
    }

    [[nodiscard]] core::result<void> load_blocking_slot(
      asset_slot &slot,
      blocking_context &context,
      const slot_data *parent = nullptr
    ) {
        slot_data &data = slots.data(slot);
        core::flat_hash_set<u32> &visiting = context.visiting;
        if (!visiting.insert(slot.index).second) {
            // accept_stage checks the live dependencies. A slot on this walk can belong to a stage
            // already restarted or failed, so unwind without failing the slot again.
            return cycle_error(slot);
        }

        core::result<void> loaded = load_blocking_attempt(slot, data, context);
        // A successful or failed attempt can have queued one coalesced refresh. Finish it before
        // returning this handle or finalising a parent. Both attempts share the original deadline.
        // A cycle can also have invalidated the parent. Unwind its obsolete dependency list before
        // following any edge back to it. Its retry or the async pipeline takes the queued child.
        if (data.queued && (parent == nullptr || parent->awaitingFinalise)) {
            loaded = load_blocking_attempt(slot, data, context);
        }
        visiting.erase(slot.index);
        return loaded;
    }

    /// <summary>
    /// Loads what 'slot' depends on, at any depth, as far as it is of a type whose dependents hold a copy and is
    /// loading at the moment. A failed one keeps its last version, which is what the caller gets then. TIMEOUT.
    /// </summary>
    [[nodiscard]] core::result<void> load_copies_in_flight(const asset_slot &slot, blocking_context &context) {
        std::vector<u32> inFlight = {};
        std::vector<bool> seen(slots.size(), false);
        std::vector<u32> open = {slot.index};
        seen[slot.index] = true;
        while (!open.empty()) {
            const u32 index = open.back();
            open.pop_back();
            for (const asset_id &dependency : slots.data(slots.at(index)).dependencyIds) {
                const asset_slot *next = slots.find(dependency);
                if (next == nullptr || seen[next->index]) {
                    continue;
                }
                seen[next->index] = true;
                if (!dependents_hold_copy(next->type.load(std::memory_order_acquire))) {
                    continue;
                }
                if (asset_manager_is_in_flight(next->state.load(std::memory_order_acquire))) {
                    inFlight.push_back(next->index);
                }
                open.push_back(next->index);
            }
        }
        for (const u32 index : inFlight) {
            asset_slot &inner = slots.at(index);
            if (!asset_manager_is_in_flight(inner.state.load(std::memory_order_acquire))) {
                continue;   // loaded on the way, as a part of one before it
            }
            const core::result<void> loaded = load_blocking_slot(inner, context);
            if (!loaded.has_value() && loaded.get_error().is(assets_error::TIMEOUT)) {
                return loaded;
            }
        }
        return core::status::success();
    }

    [[nodiscard]] core::result<void> load_blocking_attempt(
      asset_slot &slot,
      slot_data &data,
      blocking_context &context
    ) {
        // Wait for a job that already owns this slot, then let the drained completion advance it. A job still
        // queued runs here, on the caller; one a worker is running is waited for until the deadline. The caller
        // used to yield for both, and timed out while its own job sat in the queue behind busy workers (code
        // sweep F584). Only drain_completions() resets data.job, on this thread and never inside the wait.
        while (job_owns_slot(slot, data)) {
            if (data.job.is_complete()) {
                drain_completions();
                continue;
            }
            if (!jobs->wait_until(data.job, context.deadline)) {
                return core::make_error(
                  assets_error::TIMEOUT,
                  std::format("load_blocking of {} timed out", slot.id)
                );
            }
        }

        asset_state current = slot.state.load(std::memory_order_acquire);
        if (current == asset_state::LOADED) {
            // A loaded asset that holds copies is only as new as what it holds. One of those that is loading at
            // the moment is loaded here first. Its publish queues this slot, and the attempt starts again.
            CONJURE_TRY(load_copies_in_flight(slot, context));
            if (slot.state.load(std::memory_order_acquire) == asset_state::LOADED) {
                return core::status::success();
            }
            return load_blocking_attempt(slot, data, context);
        }
        if (current == asset_state::FAILED) {
            return data.lastError.value_or(core::make_error(assets_error::LOAD_FAILED, "asset is FAILED"));
        }

        if (current == asset_state::UNLOADED || current == asset_state::QUEUED ||
            (current == asset_state::RELOADING && data.queued)) {
            if (context.boundedBatch && std::chrono::steady_clock::now() >= context.deadline) {
                return core::make_error(assets_error::TIMEOUT, "the load deadline expired before {}", slot.id);
            }
            data.queued = false;   // the queue entry (if any) becomes stale
            if (current != asset_state::RELOADING) {
                set_state(slot, asset_state::LOADING);
            }
            load_stage_result stage = run_stage_inline(slot);
            accept_stage(slot, data, std::move(stage), true);
            std::erase(finalising, slot.index);
            current = slot.state.load(std::memory_order_acquire);
            if (current == asset_state::FAILED) {
                return *data.lastError;
            }
            if (current == asset_state::LOADED || data.queued) {
                // A failed reload keeps the old payload. A queued retry has no stage to finalise.
                return data.lastError.has_value() ? core::result<void>(*data.lastError) : core::status::success();
            }
        }

        // FINALISING (or RELOADING with a completed stage): dependencies first, depth-first.
        std::erase(finalising, slot.index);
        // Each successful decode can queue a new group of dependencies. Use every available worker
        // before waiting on the first, then refill the batch as waits drain completions.
        if (context.boundedBatch && !data.dependencyIds.empty()) {
            dispatch();
        }
        for (usize index = 0; index < data.dependencyIds.size(); ++index) {
            asset_slot *dependency = slots.find(data.dependencyIds[index]);
            if (dependency == nullptr) {
                continue;
            }
            core::result<void> dependencyLoaded = load_blocking_slot(*dependency, context, &data);
            if (context.boundedBatch) {
                dispatch();
            }
            // A newly decoded dependency can close a cycle and fail this stage too.
            // A failed reload restored the old payload and has no CPU output left to finalise.
            if (data.queued) {
                // Loading the dependency restarted this stage or queued it after failure. Its caller retries.
                return cycle_error(slot);
            }
            if (!data.awaitingFinalise && data.lastError.has_value()) {
                return *data.lastError;
            }
            if (!dependencyLoaded.has_value() &&
              (dependencyLoaded.get_error().is(assets_error::TIMEOUT) ||
                (dependencyLoaded.get_error().is(assets_error::CYCLIC_DEPENDENCY) &&
                  asset_manager_is_in_flight(dependency->state.load(std::memory_order_acquire))))) {
                // Still FINALISING/RELOADING: the async pipeline finalises it once the dependency lands.
                const bool listed = std::find(finalising.begin(), finalising.end(), slot.index) != finalising.end();
                if (data.awaitingFinalise && !listed) {
                    insert_finaliser(slot.index);
                }
                return dependencyLoaded;
            }
        }
        if (slot.state.load(std::memory_order_acquire) == asset_state::FAILED) {
            return *data.lastError;
        }
        finalise_slot(slot, data);
        if (slot.state.load(std::memory_order_acquire) == asset_state::FAILED) {
            return *data.lastError;
        }
        if (data.lastError.has_value()) {
            return *data.lastError;   // a reload that failed and kept the old payload
        }
        return core::status::success();
    }

    u32 collect() {
        u32 unloaded = 0;
        bool changed = true;
        while (changed) {
            changed = false;
            for (u32 index = 0; index < slots.size(); ++index) {
                asset_slot &slot = slots.at(index);
                slot_data &data = slots.data(slot);
                if (slot.state.load(std::memory_order_acquire) != asset_state::LOADED || data.pinned) {
                    continue;
                }
                if (slot.strongRefs.load(std::memory_order_acquire) != 0) {
                    continue;
                }
                write_slot(slot, slot.type.load(std::memory_order_acquire));
                set_state(slot, asset_state::UNLOADED);
                data.dependencyHandles.clear();
                data.dependencyIds.clear();
                data.payloadBytes = 0;
                data.lastError.reset();   // an earlier failed reload says nothing about the next load
                ++unloaded;
                changed = true;
            }
        }
        return unloaded;
    }

    [[nodiscard]] bool has_pending() const noexcept {
        for (u32 index = 0; index < slots.size(); ++index) {
            if (asset_manager_is_in_flight(slots.at(index).state.load(std::memory_order_acquire))) {
                return true;
            }
        }
        return false;
    }

    void wait_for_jobs() {
        for (u32 index = 0; index < slots.size(); ++index) {
            slot_data &data = slots.data(slots.at(index));
            if (data.job.is_valid() && !data.job.is_complete()) {
                jobs->wait(data.job);
            }
        }
    }

    void update() {
        dispatch();
        drain_completions();
        finalise_pass();
        retire_pass();
        fire_events();
    }

    void flush() {
        while (has_pending() && !shutDown) {
            update();
            if (has_pending()) {
                wait_for_jobs();
            }
        }
    }

    void shutdown() {
        if (shutDown) {
            return;
        }
        shutDown = true;
        loadHook = {};   // it can point at a database that goes before the manager
        cacheRepairHook = {};
        loadContext = {};
        wait_for_jobs();
        drain_completions();
        for (auto &queue : queues) {
            queue.clear();
        }
        for (u32 index = 0; index < slots.size(); ++index) {
            asset_slot &slot = slots.at(index);
            slot_data &data = slots.data(slot);
            if (asset_manager_is_in_flight(slot.state.load(std::memory_order_acquire))) {
                discard_in_flight(slot, data);
            }
        }
        finalising.clear();
        events.clear();
        jobsInFlight = 0;
    }

    [[nodiscard]] void *fallback_payload(asset_type_id type) {
        const auto existing = fallbacks.find(type);
        if (existing != fallbacks.end()) {
            return existing->second.get();
        }
        // Nothing is recorded for a type without a loader: a later registration may provide one,
        // and its fallback must then be created on the next request.
        const asset_loader *loader = types.find_loader(type);
        if (loader == nullptr) {
            return nullptr;
        }
        if (!fallbackAttempted.insert(type).second) {
            return nullptr;
        }
        core::result<asset_payload> created = loader->create_fallback();
        if (!created.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "fallback for type {:#x} failed: {}",
              static_cast<u64>(type),
              created.get_error().to_string()
            );
            return nullptr;
        }
        if (created.value() == nullptr) {
            return nullptr;
        }
        void *object = created.value().get();
        fallbacks.insert_or_assign(type, std::move(created).value());
        return object;
    }

    /// <summary>
    /// Main thread. Protects resident and in-flight types, including the scheduled and pending types.
    /// An untyped job guards its worker's announced decoder and the current source type, or every
    /// type if the source does not know the id (before-U0 W2 review N4).
    /// </summary>
    [[nodiscard]] bool type_in_use(asset_type_id type) const {
        for (u32 index = 0; index < slots.size(); ++index) {
            const asset_slot &slot = slots.at(index);
            const slot_data &data = slots.data(slot);
            if (data.jobOutstanding) {
                // A typed bind can change the slot's hint after dispatch. Guard what the job
                // could be decoding, including the N4 source lookup for an untyped job.
                if (data.jobType == type || data.pendingType == type) {
                    return true;
                }
                if (data.jobType == asset_type_id::INVALID) {
                    const std::optional<asset_type_id> known = source_type_of(slot.id);
                    if (!known.has_value() || *known == type || data.decodingType.load() == type) {
                        return true;
                    }
                }
            }
            const asset_state current = slot.state.load(std::memory_order_acquire);
            if (current != asset_state::LOADED && !asset_manager_is_in_flight(current)) {
                continue;
            }
            const asset_type_id slotType = slot.type.load(std::memory_order_acquire);
            if (slotType == type) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] asset_manager_stats stats() const noexcept {
        asset_manager_stats result = {};
        result.slots = slots.size();
        for (u32 index = 0; index < slots.size(); ++index) {
            const asset_slot &slot = slots.at(index);
            const asset_state current = slot.state.load(std::memory_order_acquire);
            if (current == asset_state::LOADED || current == asset_state::RELOADING) {
                ++result.loaded;
                result.bytesResident += slots.data(slot).payloadBytes;
            }
            if (asset_manager_is_in_flight(current)) {
                ++result.pending;
            }
            if (current == asset_state::FAILED) {
                ++result.failed;
            }
        }
        result.retired = static_cast<u32>(retired.size());
        result.jobsInFlight = jobsInFlight;
        result.frameIndex = frameIndex;
        return result;
    }
};

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

asset_manager::asset_manager(asset_manager_desc desc) :
    mState(std::make_unique<state>()) {
    CONJURE_ASSERT(desc.jobs != nullptr, "asset_manager needs a job system");
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager must be created on the main thread");
    mState->jobs = desc.jobs;
    mState->maxJobsInFlight = std::max<u32>(1, desc.maxJobsInFlight);
    mState->finaliseBudget = detail::to_steady_duration(desc.finaliseBudgetSeconds);
    mState->blockingTimeout = detail::to_steady_duration(desc.blockingTimeoutSeconds);
    if (desc.source != nullptr) {
        mState->sources.push_back(std::move(desc.source));
    }

    asset_type_registry_hooks hooks = {};
    state *self = mState.get();
    hooks.isInUse = [self](asset_type_id type) {
        return self->type_in_use(type);
    };
    hooks.onRegistered = [self](const asset_type_desc &typeDesc) {
        if (has_flag(typeDesc.flags, asset_type_flags::PINNED_FALLBACK)) {
            static_cast<void>(self->fallback_payload(typeDesc.id));
        }
    };
    hooks.onUnregistering = [self](asset_type_id type) {
        self->release_retired(type);
    };
    hooks.onUnregistered = [self](asset_type_id type) {
        self->fallbacks.erase(type);
        self->fallbackAttempted.erase(type);
    };
    mState->types.set_hooks(std::move(hooks));
}

asset_manager::~asset_manager() {
    mState->shutdown();

    // The mismatch log is process-wide (asset_ref has no manager to ask); a new manager, such as a
    // reopened project, reports its mismatches afresh.
    detail::forget_type_mismatches();

    // Internal handles go first so the external count below is exact.
    for (u32 index = 0; index < mState->slots.size(); ++index) {
        slot_data &data = mState->slots.data(mState->slots.at(index));
        data.dependencyHandles.clear();
        data.pendingDependencyHandles.clear();
    }

    i32 externalReferences = 0;
    for (u32 index = 0; index < mState->slots.size(); ++index) {
        externalReferences += mState->slots.at(index).strongRefs.load(std::memory_order_acquire);
    }
    if (externalReferences != 0) {
        CONJURE_LOG_ERROR(LOG_ASSETS, "asset_manager destroyed with {} live asset_handle(s)", externalReferences);
    }
    CONJURE_ASSERT(externalReferences == 0, "asset_manager destroyed with {} live asset_handle(s)", externalReferences);

    // Payloads are destroyed while their loaders (owned by the registry inside the state) exist.
    for (u32 index = 0; index < mState->slots.size(); ++index) {
        asset_slot &slot = mState->slots.at(index);
        slot_data &data = mState->slots.data(slot);
        mState->write_slot(slot, slot.type.load(std::memory_order_acquire), std::nullopt, true);
        data.cpuOutput = make_null_payload();
    }
    mState->retired.clear();
    mState->fallbacks.clear();
}

/*===========================================================================*/
/*===========================================================================*/
// Public methods

asset_type_registry &asset_manager::types() noexcept {
    return mState->types;
}

const asset_type_registry &asset_manager::types() const noexcept {
    return mState->types;
}

void asset_manager::add_source(std::unique_ptr<asset_source> source) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::add_source is main-thread only");
    if (source == nullptr) {
        return;
    }
    const std::unique_lock lock(mState->sourcesMutex);
    mState->sources.push_back(std::move(source));
}

void asset_manager::swap_source(std::unique_ptr<asset_source> source) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::swap_source is main-thread only");

    // The unique lock waits for every read in flight (state::read_blob holds the shared lock
    // around source->read()), so the old source is never destroyed under a running read. Jobs
    // that have not started yet resolve the new source; the old one dies after the lock is gone.
    std::unique_ptr<asset_source> retired = nullptr;
    {
        const std::unique_lock lock(mState->sourcesMutex);
        if (source == nullptr) {
            if (!mState->sources.empty()) {
                retired = std::move(mState->sources.front());
                mState->sources.erase(mState->sources.begin());
            }
        } else if (mState->sources.empty()) {
            mState->sources.push_back(std::move(source));
        } else {
            retired = std::move(mState->sources.front());
            mState->sources.front() = std::move(source);
        }
    }
    retired.reset();
}

const asset_slot *asset_manager::bind_typed(const asset_id &id, asset_type_id type) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::bind is main-thread only");
    asset_slot *slot = mState->find_or_create(id);
    if (slot == nullptr) {
        return nullptr;
    }
    const asset_type_id recorded = slot->type.load(std::memory_order_acquire);
    if (recorded == asset_type_id::INVALID) {
        mState->write_slot(*slot, type);
        mState->slots.data(*slot).provisional = true;
        return slot;
    }
    if (recorded != type) {
        detail::report_type_mismatch(id, type, recorded);
        return nullptr;
    }
    return slot;
}

const asset_slot *asset_manager::bind_slot(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::bind_slot is main-thread only");
    return mState->find_or_create(id);
}

asset_handle asset_manager::make_handle(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::make_handle is main-thread only");
    return asset_handle(mState->find_or_create(id));
}

const asset_slot *asset_manager::find_slot(const asset_id &id) const noexcept {
    return mState->slots.find(id);
}

std::optional<asset_type_id> asset_manager::source_type_of(const asset_id &id) const {
    return mState->source_type_of(id);
}

std::optional<asset_type_id> asset_manager::type_of(const asset_id &id) const {
    const asset_slot *slot = mState->slots.find(id);
    if (slot != nullptr) {
        const asset_type_id recorded = slot->type.load(std::memory_order_acquire);
        if (recorded != asset_type_id::INVALID) {
            return recorded;
        }
    }
    const std::shared_lock lock(mState->sourcesMutex);
    for (const auto &source : mState->sources) {
        const std::optional<asset_type_id> type = source->type_of(id);
        if (type.has_value()) {
            return type;
        }
    }
    return std::nullopt;
}

std::optional<asset_id> asset_manager::find(std::string_view assetPath) const {
    const std::shared_lock lock(mState->sourcesMutex);
    for (const auto &source : mState->sources) {
        const std::optional<asset_id> found = source->find_by_path(assetPath);
        if (found.has_value()) {
            return found;
        }
    }
    return std::nullopt;
}

void asset_manager::set_cache_repair_hook(cache_repair_hook hook) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::set_cache_repair_hook is main-thread only");
    mState->cacheRepairHook = std::move(hook);
}

void asset_manager::set_load_hook(asset_load_hook hook) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::set_load_hook is main-thread only");
    mState->loadHook = std::move(hook);
    // What was asked for before the hook was there reads its blob at the next update(), and no other hook runs then.
    std::vector<asset_id> waiting = {};
    for (u32 index = 0; index < mState->slots.size(); ++index) {
        const asset_slot &slot = mState->slots.at(index);
        if (mState->slots.data(slot).queued) {
            waiting.push_back(slot.id);
        }
    }
    mState->before_load(waiting);
}

asset_handle asset_manager::load(const asset_id &id, asset_load_priority priority) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::load is main-thread only");
    mState->before_load(std::span<const asset_id>(&id, 1));
    return mState->load(id, priority);
}

asset_load_batch asset_manager::load_batch(std::span<const asset_id> ids, asset_load_priority priority) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::load_batch is main-thread only");
    mState->before_load(ids);
    std::vector<asset_handle> handles = {};
    handles.reserve(ids.size());
    for (const asset_id &id : ids) {
        handles.push_back(mState->load(id, priority));
    }
    return asset_load_batch(std::move(handles));
}

void asset_manager::set_load_context(std::function<std::string(const asset_id &)> context) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::set_load_context is main-thread only");
    mState->loadContext = std::move(context);
}

void asset_manager::dispatch_queued() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::dispatch_queued is main-thread only");
    if (!mState->shutDown) {
        mState->dispatch();
    }
}

std::chrono::steady_clock::time_point asset_manager::blocking_deadline() const noexcept {
    return std::chrono::steady_clock::now() + mState->blockingTimeout;
}

core::result<void> asset_manager::finish_load_before(
  const asset_handle &request,
  std::chrono::steady_clock::time_point deadline
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::finish_load_before is main-thread only");
    asset_slot *slot = request.slot();
    if (slot == nullptr || find_slot(request.id()) != slot || mState->shutDown) {
        return core::error(core::error_code::INVALID_ARGUMENT, "cannot finish a foreign or unbound request");
    }
    if (std::chrono::steady_clock::now() >= deadline) {
        return core::make_error(assets_error::TIMEOUT, "the load deadline expired before {}", slot->id);
    }
    state::blocking_context context = {};
    context.deadline = std::min(deadline, blocking_deadline());
    context.boundedBatch = true;
    return mState->load_blocking_slot(*slot, context);
}

core::result<asset_handle> asset_manager::load_blocking(const asset_id &id, blocking_load_warning warning) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::load_blocking is main-thread only");
    mState->before_load(std::span<const asset_id>(&id, 1));
    return mState->load_blocking(id, warning);
}

bool asset_manager::cancel_load(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::cancel_load is main-thread only");
    return mState->cancel_load(id);
}

bool asset_manager::cancel_unused_loads() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::cancel_unused_loads is main-thread only");
    bool cancelled = false;
    for (u32 index = 0; index < mState->slots.size(); ++index) {
        const asset_slot &slot = mState->slots.at(index);
        if (asset_manager_is_in_flight(slot.state.load(std::memory_order_acquire))) {
            cancelled = mState->cancel_load(slot.id) || cancelled;
        }
    }
    return cancelled;
}

bool asset_manager::refresh_record_type(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::refresh_record_type is main-thread only");
    asset_slot *slot = mState->slots.find(id);
    return slot != nullptr && !mState->shutDown && mState->refresh_type(*slot);
}

void asset_manager::reload(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::reload is main-thread only");
    mState->reload(id);
}

void asset_manager::retry_failed(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::retry_failed is main-thread only");
    mState->retry_failed(id);
}

u32 asset_manager::release_component_values(std::span<const u16> componentIds, component_release_reason reason) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::release_component_values is main-thread only");
    const u32 released = mState->release_component_values(componentIds, reason);
    if (!componentIds.empty()) {
        // After the payloads: a holder that shared values with one of them is the last to have them now.
        std::erase_if(mState->releaseListeners, [&](const component_release_listener &listener) {
            return !listener(componentIds, reason);
        });
    }
    return released;
}

void asset_manager::add_component_release_listener(component_release_listener listener) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::add_component_release_listener is main-thread only");
    if (listener) {
        mState->releaseListeners.push_back(std::move(listener));
    }
}

void asset_manager::pin(const asset_id &id, bool pinned) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::pin is main-thread only");
    asset_slot *slot = mState->find_or_create(id);
    if (slot == nullptr) {
        return;
    }
    mState->slots.data(*slot).pinned = pinned;
}

bool asset_manager::is_pinned(const asset_id &id) const noexcept {
    const asset_slot *slot = mState->slots.find(id);
    if (slot == nullptr) {
        return false;
    }
    return mState->slots.data(*slot).pinned;
}

void *asset_manager::fallback_payload(asset_type_id type) noexcept {
    return mState->fallback_payload(type);
}

const core::error *asset_manager::last_error(const asset_id &id) const noexcept {
    const asset_slot *slot = mState->slots.find(id);
    if (slot == nullptr) {
        return nullptr;
    }
    const slot_data &data = mState->slots.data(*slot);
    if (!data.lastError.has_value()) {
        return nullptr;
    }
    return &*data.lastError;
}

asset_state asset_manager::state_of(const asset_id &id) const noexcept {
    const asset_slot *slot = mState->slots.find(id);
    if (slot == nullptr) {
        return asset_state::UNLOADED;
    }
    return slot->state.load(std::memory_order_acquire);
}

std::vector<asset_id> asset_manager::failed_ids(assets_error code) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::failed_ids is main-thread only");
    // The list holds every slot fail() moved to FAILED; the ones that left FAILED since (retried,
    // loaded) drop out here, so the hot reload controller's per-frame query never walks every slot.
    std::vector<u32> &failedSlots = mState->failedSlots;
    std::erase_if(failedSlots, [this](u32 index) {
        const asset_slot &slot = mState->slots.at(index);
        if (slot.state.load(std::memory_order_acquire) == asset_state::FAILED) {
            return false;
        }
        mState->slots.data(slot).inFailedList = false;
        return true;
    });
    std::sort(failedSlots.begin(), failedSlots.end());

    std::vector<asset_id> ids = {};
    for (const u32 index : failedSlots) {
        const asset_slot &slot = mState->slots.at(index);
        const slot_data &data = mState->slots.data(slot);
        if (data.lastError.has_value() && data.lastError->is(code)) {
            ids.push_back(slot.id);
        }
    }
    return ids;
}

void asset_manager::begin_frame(u64 frameIndex) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::begin_frame is main-thread only");
    mState->frameIndex = frameIndex;
    mState->inFrame = true;
    mState->blockingWarnedThisFrame = false;
}

void asset_manager::update() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::update is main-thread only");
    if (mState->shutDown) {
        return;
    }
    mState->update();
}

void asset_manager::end_frame() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::end_frame is main-thread only");
    mState->inFrame = false;
}

u32 asset_manager::collect() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::collect is main-thread only");
    return mState->collect();
}

void asset_manager::flush() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::flush is main-thread only");
    mState->flush();
}

void asset_manager::shutdown() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::shutdown is main-thread only");
    mState->shutdown();
}

bool asset_manager::is_shut_down() const noexcept {
    return mState->shutDown;
}

asset_subscription asset_manager::subscribe(asset_event_callback callback) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::subscribe is main-thread only");
    if (!callback) {
        return asset_subscription();
    }
    const u64 id = mState->nextSubscription;
    ++mState->nextSubscription;
    mState->subscribers.push_back(subscriber{id, std::move(callback)});
    return asset_subscription{id};
}

void asset_manager::unsubscribe(asset_subscription subscription) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_manager::unsubscribe is main-thread only");
    std::erase_if(mState->subscribers, [subscription](const subscriber &listener) {
        return listener.id == subscription.id;
    });
}

asset_manager_stats asset_manager::stats() const noexcept {
    return mState->stats();
}

u64 asset_manager::frame_index() const noexcept {
    return mState->frameIndex;
}
