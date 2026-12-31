#pragma once

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"

#include "conjure/core/api.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The runtime asset manager (docs/design/05_assets.md 3.1-3.5, 4.5): slots, binding, the async
// load pipeline (dispatch, completions, budgeted finalisation, dependency gating, publish and
// retirement), explicit unloading, fallbacks, events and statistics. Every mutating call is
// main-thread only (D13); asset_ref / asset_handle reads are lock-free from any thread.

namespace conjure::assets {

    /// <summary>
    /// Construction parameters. update() stops finalising once finaliseBudgetSeconds have passed since
    /// it began finalising (dispatch and drain are not counted); it checks after each slot, so it
    /// finalises at least one ready slot and can overrun the budget by the slot in progress.
    /// blockingTimeoutSeconds sets the deadline of a load_blocking call, counted from its start, for jobs
    /// that already own a slot: until then a job a worker is running is waited for and a job still queued
    /// runs on the caller; once it has passed (at once with 0) the call neither runs nor waits for a job.
    /// For both, NaN and negative values count as 0 and values above 1e9 seconds (infinity included) as 1e9.
    /// </summary>
    struct asset_manager_desc {
        core::jobs::job_system *jobs = nullptr;                      // required; 0 workers = inline
        std::unique_ptr<asset_source> source = nullptr;              // the primary blob provider
        u32 maxJobsInFlight = DEFAULT_MAX_JOBS_IN_FLIGHT;
        f64 finaliseBudgetSeconds = 0.002;                           // per update()
        f64 blockingTimeoutSeconds = 30.0;                           // load_blocking
    };

    /// <summary>
    /// What happened to a slot.
    /// </summary>
    enum class asset_event_kind : u8 {
        LOADED = 0,
        RELOADED,
        RELOAD_FAILED,
        FAILED,
        UNLOADED
    };

    /// <summary>
    /// Delivered to subscribers on the main thread at the end of update(), in order.
    /// </summary>
    struct asset_event {
        asset_event_kind kind = asset_event_kind::LOADED;
        asset_id id = {};
        asset_type_id type = asset_type_id::INVALID;
        u32 version = 0;
        const core::error *error = nullptr;   // FAILED and RELOAD_FAILED only
    };

    using asset_event_callback = std::function<void(const asset_event &event)>;

    /// <summary>
    /// Called with the uuids that are about to be loaded (asset_manager::set_load_hook).
    /// </summary>
    using asset_load_hook = std::function<void(std::span<const asset_id> ids)>;

    /// <summary>
    /// Records a failed cache read for a later import (asset_manager::set_cache_repair_hook).
    /// </summary>
    using cache_repair_hook = std::function<core::result<void>(const asset_id &id)>;

    /// <summary>
    /// Whether asset_manager::load_blocking logs its once-per-frame hitch WARN when it is called inside a frame
    /// (R23), and in whose words. WARN_INSIDE_FRAME is the default and the right choice for native game code, where
    /// a blocking load is a mistake worth seeing. WARN_INSIDE_FRAME_SCRIPT is the same WARN for a C# script's
    /// AssetRef.LoadBlocking: its text names the C# call and the asynchronous one to use instead, since a script's
    /// author never sees the C++ API. EXPECTED is for a tool whose contract is to finish inside the call (the
    /// editor's prefab commands inside editor.batch and in undo and redo replays, code sweep F736): the load still
    /// blocks the frame, it is only not reported. Outside a frame none of them logs anything.
    /// </summary>
    enum class blocking_load_warning : u8 {
        WARN_INSIDE_FRAME = 0,
        EXPECTED,
        WARN_INSIDE_FRAME_SCRIPT
    };

    /// <summary>
    /// Why asset_manager::release_component_values is called. MODULE_CHANGE: a module is reloading or unloading
    /// while the engine runs on, so each LOADED asset that held values decodes again and logs one WARN.
    /// SHUTDOWN: the engine is closing, so the values are destroyed, a LOADED asset keeps its payload without them
    /// and nothing warns. A load waiting for finalise goes back to its queue under either reason; the engine runs
    /// no update() or load_blocking() between a SHUTDOWN release and shutdown(), which drops the queue, so nothing
    /// decodes again.
    /// </summary>
    enum class component_release_reason : u8 {
        MODULE_CHANGE = 0,
        SHUTDOWN
    };

    /// <summary>
    /// A callback of asset_manager::add_component_release_listener.
    /// </summary>
    using component_release_listener = std::function<bool(std::span<const u16>, component_release_reason)>;

    /// <summary>
    /// Token returned by subscribe(); 0 is invalid.
    /// </summary>
    struct asset_subscription {
        u64 id = 0;

        [[nodiscard]] bool is_valid() const noexcept {
            return id != 0;
        }
    };

    /// <summary>
    /// The handles of one load_batch() call.
    /// </summary>
    class CONJURE_API asset_load_batch {
        private:
            std::vector<asset_handle> mHandles = {};

        public:
            asset_load_batch();
            explicit asset_load_batch(std::vector<asset_handle> handles);
            ~asset_load_batch();

            asset_load_batch(const asset_load_batch &) = default;
            asset_load_batch &operator=(const asset_load_batch &) = default;
            asset_load_batch(asset_load_batch &&) noexcept = default;
            asset_load_batch &operator=(asset_load_batch &&) noexcept = default;

        public:
            /// <summary>
            /// True when every handle has settled: LOADED, RELOADING (its previous payload stays
            /// published) or FAILED; unbound handles count as settled and an empty batch is complete.
            /// </summary>
            [[nodiscard]] bool is_complete() const noexcept;

            /// <summary>
            /// Settled handles divided by total, 0..1 (1 for an empty batch).
            /// </summary>
            [[nodiscard]] f32 progress() const noexcept;

            /// <summary>
            /// Number of handles with a published payload (LOADED or RELOADING).
            /// </summary>
            [[nodiscard]] usize loaded_count() const noexcept;

            [[nodiscard]] std::span<const asset_handle> handles() const noexcept {
                return mHandles;
            }

            [[nodiscard]] usize size() const noexcept {
                return mHandles.size();
            }
    };

    /// <summary>
    /// Counters for tooling.
    /// </summary>
    struct asset_manager_stats {
        u32 slots = 0;
        u32 loaded = 0;
        u32 pending = 0;          // QUEUED + LOADING + FINALISING + RELOADING
        u32 failed = 0;
        u32 retired = 0;          // payloads awaiting destruction
        u32 jobsInFlight = 0;
        u64 bytesResident = 0;    // cooked bytes of the published payloads (LOADED and RELOADING slots)
        u64 frameIndex = 0;
    };

    /// <summary>
    /// Owns every slot, payload and the load pipeline. Outlives every handle. An untyped bind
    /// (bind_slot, make_handle), load or pin of a uuid that no source can type asks the sources
    /// again on each call, until one can.
    /// </summary>
    class CONJURE_API asset_manager {
        private:
            struct state;

            std::unique_ptr<state> mState{};

        public:
            explicit asset_manager(asset_manager_desc desc);

            /// <summary>
            /// Releases internal handles, destroys payloads and asserts that no external strong
            /// reference is left (logs and continues in Distribution).
            /// </summary>
            ~asset_manager();

            asset_manager(const asset_manager &) = delete;
            asset_manager &operator=(const asset_manager &) = delete;

        public:
            [[nodiscard]] asset_type_registry &types() noexcept;
            [[nodiscard]] const asset_type_registry &types() const noexcept;

            /// <summary>
            /// Adds a secondary source searched after the primary (plugin packs).
            /// </summary>
            void add_source(std::unique_ptr<asset_source> source);

            /// <summary>
            /// Replaces the primary source (editor: cache -> pack preview). Loaded payloads stay.
            /// Safe while loads are in flight: a job reading from the old source finishes its
            /// read first, and jobs that have not started resolve the new source.
            /// </summary>
            void swap_source(std::unique_ptr<asset_source> source);

            /*---------------------------------------------------------------*/
            // Binding (never loads)

            /// <summary>
            /// Finds or creates the slot and binds a typed reference. When the slot's type is not
            /// yet known it is taken from the source, else provisionally from AssetType. A conflicting
            /// first blob fails with TYPE_MISMATCH. Binding against a different recorded type logs an
            /// ERROR once per uuid and yields an unbound reference.
            /// </summary>
            template <declared_asset_type AssetType>
            [[nodiscard]] asset_ref<AssetType> bind(const asset_id &id) {
                const asset_slot *slot = bind_typed(id, asset_type_traits<AssetType>::id());
                if (slot == nullptr) {
                    return asset_ref<AssetType>(id);
                }
                return asset_ref<AssetType>(id, slot);
            }

            /// <summary>
            /// Untyped bind for the scene bind pass (R25). Null for the null uuid.
            /// </summary>
            [[nodiscard]] const asset_slot *bind_slot(const asset_id &id);

            /// <summary>
            /// The slot of a uuid without creating one: nullptr until something binds it. Read-only
            /// callers (the scripting bindings' state queries) use it so a uuid a script merely asks
            /// about never costs a permanent slot.
            /// </summary>
            [[nodiscard]] const asset_slot *find_slot(const asset_id &id) const noexcept;

            /// <summary>
            /// The asset type of a uuid: the bound slot's recorded type, else the first source that
            /// contains it; nullopt when no slot records it and no source knows it. Never binds.
            /// </summary>
            [[nodiscard]] std::optional<asset_type_id> type_of(const asset_id &id) const;

            /// <summary>
            /// Ask the current sources only. A cancelled slot may remember a type for a deleted file.
            /// </summary>
            [[nodiscard]] std::optional<asset_type_id> source_type_of(const asset_id &id) const;

            /// <summary>
            /// An owning handle on the slot; binds, never loads. Unbound for the null uuid.
            /// </summary>
            [[nodiscard]] asset_handle make_handle(const asset_id &id);

            /// <summary>
            /// Resolves "mount://path#sub" through the sources.
            /// </summary>
            [[nodiscard]] std::optional<asset_id> find(std::string_view assetPath) const;

            /*---------------------------------------------------------------*/
            // Loading

            /// <summary>
            /// Main thread. Sets what runs before any load: with the ids of load(), load_batch() (once, with all
            /// of them) and load_blocking(), and with the dependencies of an asset whose blob was just read, each
            /// time before the source is asked for them. The editor imports an asset there whose import was
            /// deferred (asset_database::import_deferred_for), so no load finds it missing. It is told about
            /// every request, for a resident asset too, so it has to be quick when there is nothing to do. It
            /// must not call the manager, and what it captures has to outlive the hook. An empty function takes
            /// it away, and so does shutdown(). A new hook is told at once about the loads that are still queued.
            /// A script's AssetRef.Load() does not get here while no source knows the type of its asset, which is
            /// refused first. So no script may run while the hook is what brings an asset into its source.
            /// </summary>
            void set_load_hook(asset_load_hook hook);

            /// <summary>
            /// Main thread. Runs on the main thread when a source read fails with CACHE_CORRUPT. The hook
            /// must not call the manager. A failure is included in the load warning. An empty hook or shutdown()
            /// removes it. What it captures must outlive it.
            /// </summary>
            void set_cache_repair_hook(cache_repair_hook hook);

            /// <summary>
            /// Supplies a field name for a failed load's existing log entry, empty when no field owns the request.
            /// Main thread. The hook may not call the manager. An empty hook or shutdown removes it.
            /// </summary>
            void set_load_context(std::function<std::string(const asset_id &)> context);

            /// <summary>
            /// Start queued reads up to the worker limit, without draining, publishing or sending events.
            /// Main thread. Lets a batch of startup requests run in parallel before a bounded wait.
            /// </summary>
            void dispatch_queued();

            /// <summary>
            /// A deadline shared across a batch of related requests, using this manager's blockingTimeoutSeconds.
            /// </summary>
            [[nodiscard]] std::chrono::steady_clock::time_point blocking_deadline() const noexcept;

            /// <summary>
            /// Finishes a request of this manager before the deadline, subject to load_blocking's inline work rule.
            /// A timeout leaves it on the async pipeline. Main thread, for work needed before a scene starts.
            /// </summary>
            [[nodiscard]] core::result<void> finish_load_before(
              const asset_handle &request,
              std::chrono::steady_clock::time_point deadline
            );

            /// <summary>
            /// Refreshes an UNLOADED slot's type from its source, queues it and returns a handle.
            /// Other states are left alone (FAILED needs retry_failed()), except that a cancelled LOADING slot
            /// keeps its job's result again. Unbound handle for the null uuid.
            /// </summary>
            [[nodiscard]] asset_handle load(
              const asset_id &id,
              asset_load_priority priority = asset_load_priority::NORMAL
            );

            [[nodiscard]] asset_load_batch load_batch(
              std::span<const asset_id> ids,
              asset_load_priority priority = asset_load_priority::NORMAL
            );

            /// <summary>
            /// Main thread. Refreshes the requested slot's type from its source if UNLOADED.
            /// Runs the pipeline inline, dependencies first, returning the LOADED handle or the failure.
            /// A failed reload keeps its old payload. A load job that already owns a slot of the walk is run
            /// by the caller while it is still queued and waited for while a worker is running it, until the
            /// call's deadline, blockingTimeoutSeconds after the call began. The deadline is one for the whole
            /// walk and cuts no load short: loads that run on the caller, inline or as a taken job, do not read
            /// the clock and can carry the call past it. TIMEOUT: a worker was still running the load at the
            /// deadline, or the deadline had already passed (a timeout of 0, or earlier loads of the same call
            /// used it up) when the walk reached a slot with an unfinished job, which is then neither run nor
            /// waited for. Such a slot stays with the async pipeline, which finishes it on a later update().
            /// Inside a frame it logs one WARN per frame (R23), worded for a native or a script caller as
            /// 'warning' says, unless 'warning' is blocking_load_warning::EXPECTED; an EXPECTED call does not
            /// use up the frame's WARN.
            /// </summary>
            [[nodiscard]] core::result<asset_handle> load_blocking(
              const asset_id &id,
              blocking_load_warning warning = blocking_load_warning::WARN_INSIDE_FRAME
            );

            /// <summary>
            /// Main thread. Gives up a first load that nothing waits for any more, for a caller about to
            /// discard the asset (the editor removing a prefab file it just wrote, code sweep FT10), so the
            /// load neither publishes the asset nor reports the source losing it. A QUEUED slot, or one in
            /// FINALISING waiting for its dependencies, returns to UNLOADED at once. A LOADING slot stays
            /// LOADING until the manager next drains its running job (update(), flush(), shutdown(), or a
            /// load_blocking() that waits for a job); the job's result is then dropped unread and the slot
            /// returns to UNLOADED, unless load(), load_batch() or load_blocking() asked for the asset again in
            /// between, which keeps the result. Dependencies the stage already queued are not cancelled: they
            /// load on, and collect() unloads them once nothing holds them. No event is fired for the given-up
            /// load. Returns true when the load was given up; false, changing nothing, while any
            /// asset_handle on the slot exists (a caller's or a dependent's), for a pinned slot (pin() asked for
            /// it to stay resident), for a slot that is not in a first load (UNLOADED, LOADED, RELOADING,
            /// FAILED), for an unknown or null uuid and after shutdown().
            /// </summary>
            bool cancel_load(const asset_id &id);

            /// <summary>
            /// Main thread. Applies cancel_load to outstanding first loads before detaching module loaders.
            /// Returns true if any were cancelled. Call flush to drain any job still using a loader.
            /// </summary>
            [[nodiscard]] bool cancel_unused_loads();

            /// <summary>
            /// Reads the type from the source record in every state. A change withdraws the old payload
            /// and restarts a requested load in the same slot once any previous job drains.
            /// For the same known type a LOADED slot keeps its payload until a reload succeeds. Queued
            /// work reads the latest blob once. A stage waiting to finalise restarts. Requests during an
            /// outstanding job coalesce into one further read, including when that job fails.
            /// UNLOADED and FAILED stay put for the same type. Use retry_failed() for a failed slot.
            /// </summary>
            void reload(const asset_id &id);

            /// <summary>
            /// FAILED -> QUEUED. Ignored in other states.
            /// </summary>
            void retry_failed(const asset_id &id);

            /// <summary>
            /// A pinned slot is never unloaded by collect(), and cancel_load() does not give up its first load.
            /// </summary>
            void pin(const asset_id &id, bool pinned);

            [[nodiscard]] bool is_pinned(const asset_id &id) const noexcept;

            /// <summary>
            /// Main thread, at a point where no load job can be decoding component values (the engine holds the
            /// component registry across a module request, so no loader is inside its registry read scope): a
            /// module's binary is about to close, and payloads may hold values its code made of the components
            /// 'componentIds' names (ecs::component_id values, passed to the loaders unread). Drains the finished
            /// load jobs first, then asks each type's loader (asset_loader::release_component_values) to destroy
            /// those values, with the binary still mapped, in every published, retired and fallback payload and in
            /// every load_cpu output waiting for finalise. A load waiting for finalise that held some goes back to its
            /// queue to decode again, for either reason (a first load to QUEUED; a reload stays RELOADING); after a
            /// SHUTDOWN release the engine calls shutdown() before any update() or load_blocking(), and shutdown()
            /// drops that queue entry with every other in-flight load. For MODULE_CHANGE, a LOADED asset that held some
            /// is reloaded, so it decodes again once the module is back (or keeps the data unresolved when it is not),
            /// and logs one WARN. The slot marks the stripped payload with componentValuesStripped until the manager
            /// replaces or withdraws it. A failed reload keeps the mark along with the incomplete payload. A
            /// RELOADING asset whose job has not run decodes again anyway. For SHUTDOWN, a LOADED asset keeps the
            /// payload without them, and one DEBUG line counts the assets. A pointer to a payload stays valid; a
            /// pointer into the archive it held does not. Returns the assets that held such values; 0 after shutdown().
            /// Known gap: a job that has left its loader (and the registry read scope) but has not yet queued its
            /// completion is out of reach of the drain, so its output can still hold the closing binary's values when
            /// it lands.
            /// </summary>
            u32 release_component_values(std::span<const u16> componentIds, component_release_reason reason);

            /// <summary>
            /// Main thread. Registers a callback that release_component_values runs after the loaders, with the
            /// same ids and reason and with the binary still mapped: for a holder outside the manager that shares
            /// decoded component values with a payload and has to let go of them too (an open scene keeps the
            /// prefab versions its copies were joined with). The callback answers whether it still listens: one
            /// that answers false is dropped, so a holder that may end before the manager needs no call to take
            /// its callback back. It must not call into the manager.
            /// </summary>
            void add_component_release_listener(component_release_listener listener);

            /*---------------------------------------------------------------*/
            // Fallbacks and queries

            /// <summary>
            /// The type's fallback payload, created lazily from its loader; nullptr when the type
            /// is unregistered or has no fallback. Pinned for the manager's lifetime.
            /// </summary>
            template <declared_asset_type AssetType>
            [[nodiscard]] AssetType *fallback() noexcept {
                return static_cast<AssetType *>(fallback_payload(asset_type_traits<AssetType>::id()));
            }

            /// <summary>
            /// ref.get(), or AssetType's fallback if nothing of that type is published.
            /// </summary>
            template <declared_asset_type AssetType>
            [[nodiscard]] AssetType *get_or_fallback(const asset_ref<AssetType> &ref) noexcept {
                AssetType *loaded = ref.get();
                if (loaded != nullptr) {
                    return loaded;
                }
                return fallback<AssetType>();
            }

            /// <summary>
            /// The error of a FAILED slot (or of the last failed reload, until collect() unloads the
            /// slot), else nullptr. Valid until the slot changes state.
            /// </summary>
            [[nodiscard]] const core::error *last_error(const asset_id &id) const noexcept;

            /// <summary>
            /// UNLOADED for unknown uuids.
            /// </summary>
            [[nodiscard]] asset_state state_of(const asset_id &id) const noexcept;

            /// <summary>
            /// Slots that are FAILED with the given code (the hot reload controller repairs
            /// CACHE_MISS). Main thread.
            /// </summary>
            [[nodiscard]] std::vector<asset_id> failed_ids(assets_error code) const;

            /*---------------------------------------------------------------*/
            // Frame

            void begin_frame(u64 frameIndex);

            /// <summary>
            /// Dispatches queued loads, drains completions, finalises under the budget (at least
            /// one slot per call), destroys retired payloads and fires events.
            /// </summary>
            void update();

            void end_frame();

            /// <summary>
            /// Unloads every LOADED slot with zero strong references that is not pinned, releasing
            /// its dependency handles, until nothing changes. Returns how many were unloaded.
            /// </summary>
            u32 collect();

            /// <summary>
            /// Runs update() until no load is in flight: every queued load is terminal, or UNLOADED when
            /// cancel_load() gave it up.
            /// </summary>
            void flush();

            /// <summary>
            /// Refuses new work, waits for in-flight jobs, discards their completions and returns
            /// queued slots to UNLOADED.
            /// </summary>
            void shutdown();

            [[nodiscard]] bool is_shut_down() const noexcept;

            /*---------------------------------------------------------------*/
            // Events and statistics

            [[nodiscard]] asset_subscription subscribe(asset_event_callback callback);

            /// <summary>
            /// Takes effect immediately, including for events the current update() has not
            /// delivered yet.
            /// </summary>
            void unsubscribe(asset_subscription subscription);

            [[nodiscard]] asset_manager_stats stats() const noexcept;
            [[nodiscard]] u64 frame_index() const noexcept;

        private:
            /// <summary>The watcher must distinguish a type switch from a reload it can defer.</summary>
            friend class hot_reload_controller;
            /// <summary>
            /// Refreshes the type without requesting residency for an UNLOADED slot.
            /// Returns true when a known type replaces another.
            /// </summary>
            [[nodiscard]] bool refresh_record_type(const asset_id &id);
            [[nodiscard]] const asset_slot *bind_typed(const asset_id &id, asset_type_id type);
            [[nodiscard]] void *fallback_payload(asset_type_id type) noexcept;
    };
}
