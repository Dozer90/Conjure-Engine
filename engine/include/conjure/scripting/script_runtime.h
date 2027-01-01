#pragma once

#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/containers/flat_map.h"
#include "conjure/core/containers/small_vector.h"
#include "conjure/core/delegate.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/memory/frame_allocator.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/world.h"

#include <array>
#include <compare>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

// The native side of script execution (docs/design/03_scripting.md 3.2-3.9, 4, 5). One script_runtime
// per process (asserted; script_runtime::active() is what the component hooks and the core table entries
// reach). It owns the host, the class registry, the store, the frame block, the pending queues and the
// DOD query scopes; attach_world() wires the ADDED/REMOVED observers of script_component and of the activity
// tags (set_activity_tags). The main thread owns the runtime and may run a queued load itself. Only a
// replacement with live instances processes activity. A worker checks only for runtime presence on a read.
// An import joined by the main thread can also read class names to write its parsed sets.

namespace conjure::scripting {

    enum class script_mode : u8 {
        EDIT,       // JSON is authoritative, no managed instances exist
        PLAY        // live instances are authoritative, JSON is a snapshot
    };

    /// <summary>
    /// One contact the engine forwards from physics_world::contact_events() (R6); dispatched to both
    /// participants' scripts with the normal flipped for b.
    /// </summary>
    struct collision_event {
        ecs::entity a = {};
        ecs::entity b = {};
        math::vec3 point = math::vec3(0.0f);
        math::vec3 normal = math::vec3(0.0f);
        f32 impulse = 0.0f;
        collision_kind kind = collision_kind::COLLISION_ENTER;
        u64 stepEnd = 0;   // completed physics steps including the sample, zero if unspecified
    };

    struct script_runtime_config {
        script_host_config host = {};
        std::filesystem::path gameAssemblyPath = {};        // optional at initialise time
        script_mode initialMode = script_mode::EDIT;
    };

    /// <summary>
    /// The managed heap figures of one frame (script_runtime::sample_managed_memory). allocatedBytes and the
    /// collections are what happened since the previous sample on the main thread's managed heap; heapBytes is the
    /// heap size now. Threads that scripts start are not counted.
    /// </summary>
    struct managed_memory_delta {
        u64 allocatedBytes = 0;
        u64 heapBytes = 0;
        u32 collections = 0;        // collections of any generation (every one collects gen 0)
        u32 fullCollections = 0;    // gen 2 collections

        [[nodiscard]] bool operator==(const managed_memory_delta &) const = default;
    };

    /// <summary>
    /// Where the entity names of the core entity_* entries live when the engine keeps them elsewhere: the
    /// bindings install one over the active scene's name component, so the scene is the one source of truth and
    /// this module needs no scene code. script_runtime::set_entity_name_source installs it; while
    /// keeps_names_of answers true for the runtime's world, the runtime's own name table is neither read nor
    /// written. Every call runs on the main thread.
    /// </summary>
    class CONJURE_API entity_name_source {
        public:
            entity_name_source();
            virtual ~entity_name_source();

            entity_name_source(const entity_name_source &) = delete;
            entity_name_source &operator=(const entity_name_source &) = delete;
            entity_name_source(entity_name_source &&) = delete;
            entity_name_source &operator=(entity_name_source &&) = delete;

        public:
            /// <summary>
            /// True while this source keeps the names of the entities of 'world'; false makes the runtime fall back
            /// to its own table (for example once the source's owner has shut down).
            /// </summary>
            [[nodiscard]] virtual bool keeps_names_of(const ecs::world &world) const noexcept = 0;

            /// <summary>
            /// The name of a live entity, "" when it has none or is not alive. The view stays valid for the
            /// lifetime of the process.
            /// </summary>
            [[nodiscard]] virtual std::string_view name_of(ecs::entity entity) const noexcept = 0;

            /// <summary>
            /// A live entity carrying the name (which one when several do is the source's documented order), or
            /// NULL_ENTITY; NULL_ENTITY for "".
            /// </summary>
            [[nodiscard]] virtual ecs::entity find(std::string_view name) = 0;

            /// <summary>
            /// Names an entity ("" clears the name): a live one, or one the runtime reserved in an open query scope
            /// (is_deferred_reserved), whose name is recorded behind its create. Anything else is ignored.
            /// </summary>
            virtual void assign(ecs::entity entity, std::string_view name) = 0;
    };

    /// <summary>
    /// One frame's game UI deliveries (docs/design/19_ui_system.md 8.5): one record per occurrence and live managed
    /// subscription, in delivery order, and the payload blob every record's payload_offset points into.
    /// </summary>
    struct ui_event_batch {
        std::span<conjure_ui_event_record> records = {};
        std::span<const u8> payload = {};
    };

    /// <summary>
    /// Where scripting.ui_dispatch takes the game UI's events from: the engine installs the UI runtime's queue
    /// (script_runtime::set_ui_event_source), so this module needs no UI code, as for the collision source. Every call
    /// runs on the main thread, in UPDATE.
    /// </summary>
    class CONJURE_API ui_event_source {
        public:
            ui_event_source();
            virtual ~ui_event_source();

            ui_event_source(const ui_event_source &) = delete;
            ui_event_source &operator=(const ui_event_source &) = delete;
            ui_event_source(ui_event_source &&) = delete;
            ui_event_source &operator=(ui_event_source &&) = delete;

        public:
            /// <summary>
            /// The deliveries of the occurrences queued since the last call, fanned out to the subscriptions live now:
            /// each record's status is PENDING, or RELEASED for a subscription whose instance is gone, and its payload
            /// range lies inside 'payload'. The source keeps both spans valid and unchanged until ui_events_dispatched
            /// returns. An empty batch makes no managed call and no ui_events_dispatched call.
            /// </summary>
            [[nodiscard]] virtual ui_event_batch take_ui_events() = 0;

            /// <summary>
            /// Called once after every take_ui_events that returned records, with those records: 'result' is what
            /// dispatch_ui_events returned (the handlers that returned), and each status is what managed wrote. When
            /// no managed call was made (the runtime is not ready), 'result' is negative and every status is as the
            /// source wrote it; when the managed call failed, 'result' is negative and a record managed did not reach
            /// keeps the status the source wrote.
            /// </summary>
            virtual void ui_events_dispatched(std::span<const conjure_ui_event_record> records, i32 result) = 0;
    };

    /// <summary>
    /// Snapshot of the runtime's size for diagnostics and tests.
    /// </summary>
    struct script_runtime_stats {
        u32 liveInstances = 0;
        u32 pendingCreates = 0;
        u32 pendingDestroys = 0;
        u32 pendingEntityDestroys = 0;
        u32 openQueryScopes = 0;
        u32 reloadCount = 0;
        u32 zombieAssemblies = 0;
        u32 cachedQueries = 0;      // ecs::query objects kept per (with, without) set pair for the DOD scopes
        u32 pendingActivityChanges = 0;     // entities an activity tag observer recorded, not yet processed
        // An eligible instance entered its first update dispatch since initialisation. The attempt counts
        // even if the instance destroys itself in that same call. Callback faults are reported separately.
        bool dispatchedStart = false;
    };

    class CONJURE_API script_runtime {
        public:
            /// <summary>
            /// Chunk views a query scope holds without touching the heap: 10,000 rows of a 12-byte component
            /// are 13 chunks of 819 rows. A larger scope spills its state once per size step; finished states
            /// are reused best-fit, so the spilled one keeps serving the large scope.
            /// </summary>
            static constexpr u32 QUERY_SCOPE_INLINE_CHUNKS = 16;

            /// <summary>
            /// Scope states (open and reusable) reserved up front: the nesting depth scripts realistically reach.
            /// </summary>
            static constexpr u32 QUERY_SCOPE_RESERVE = 4;

        private:
            struct pending_create {
                script_entry_id id = {};
            };

            /// <summary>
            /// A fault reported inside create_instances, before its slot was mapped (OnCreate or OnReload threw).
            /// </summary>
            struct faulted_slot {
                i32 slot = -1;
                script_callback callback = script_callback::COUNT;
            };

            struct live_asset {
                u64 hash = 0;
                core::uuid id = {};
            };

            struct query_scope_state {
                u32 id = 0;
                ecs::component_mask writtenAssets = {};
                ecs::iteration_scope lock = {};
                core::small_vector<conjure_chunk_view, QUERY_SCOPE_INLINE_CHUNKS> chunks = {};
                core::small_vector<ecs::component_id, static_cast<usize>(QUERY_MAX_COMPONENTS)> types = {};
            };

            /// <summary>
            /// An id the scripting entries reserved through mDeferredCommands that no flush has applied yet
            /// (17_demo_games.md P2). 'held' follows the components the commands recorded so far give it, so
            /// component_remove can answer whether there is something to remove; an instantiation root gets
            /// its archive's components at the flush, which the runtime cannot see ('heldKnown' false).
            /// </summary>
            struct deferred_reservation {
                ecs::component_mask held = {};
                u32 scriptSet = INVALID_SET_HANDLE;     // the scripts script_add staged on the id, until adopted
                bool heldKnown = true;
            };

            /// <summary>
            /// The component ids a scope requires ('with'), excludes ('without') and writes ('writes', a subset of
            /// 'with'), each sorted ascending, without repeats and padded with component_id::INVALID: the same sets
            /// in any order, {a, a} included, find the same cached query (columns still follow the request order),
            /// {a} without {b} is a different query from {a}, and a scope that only reads {a} is a different query
            /// from one that writes it (the query's write set is part of its description).
            /// </summary>
            struct query_cache_key {
                std::array<u16, static_cast<usize>(QUERY_MAX_COMPONENTS)> with = {};
                std::array<u16, static_cast<usize>(QUERY_MAX_COMPONENTS)> without = {};
                std::array<u16, static_cast<usize>(QUERY_MAX_COMPONENTS)> writes = {};
                bool includeSwitchedOff = false;

                [[nodiscard]] auto operator<=>(const query_cache_key &) const = default;
            };

            // Only edges wait for a fixed step. Levels, axes, movement, and scroll stay on the frame clock.
            struct CONJURE_API fixed_input_edges {
                static constexpr usize KEY_WORDS = std::extent_v<decltype(conjure_input_block::keys_pressed)>;
                static constexpr usize PADS = std::extent_v<decltype(conjure_input_block::gamepads)>;
                std::array<u64, KEY_WORDS> keysPressed = {};
                std::array<u64, KEY_WORDS> keysReleased = {};
                u32 mousePressed = 0;
                u32 mouseReleased = 0;
                std::array<u32, PADS> padPressed = {};
                std::array<u32, PADS> padReleased = {};

                void swap_with(conjure_input_block &input) noexcept;
            };

            std::unique_ptr<script_host> mHost = nullptr;
            conjure_native_api mNativeApi = {};
            std::unique_ptr<conjure_frame_block> mFrameBlock = nullptr;     // heap-allocated: 64-byte aligned (D4)
            fixed_input_edges mFixedInput = {};
            script_class_registry mClasses = {};
            script_store mStore = {};
            std::vector<pending_create> mPendingCreates = {};
            std::vector<i32> mPendingDestroySlots = {};
            std::vector<ecs::entity> mPendingEntityDestroys = {};
            ecs::world *mWorld = nullptr;
            ecs::component_registry *mRegistry = nullptr;
            std::unique_ptr<ecs::command_buffer> mDeferredCommands = nullptr;   // query-scope structural requests (R5)
            // Scope states live on the heap because managed holds a pointer into their chunk views for the
            // scope's lifetime: open scopes (oldest first) and the finished states kept for reuse.
            std::vector<std::unique_ptr<query_scope_state>> mQueryScopes = {};
            std::vector<std::unique_ptr<query_scope_state>> mFreeQueryScopes = {};
            core::flat_map<query_cache_key, ecs::query> mQueryCache = {};      // includes the switch filter
            // Ids reserved in mDeferredCommands, kept until the flush; clear() keeps the table's capacity.
            core::flat_hash_map<ecs::entity, deferred_reservation> mDeferredReserved = {};
            // Locked script edits: the waiting set, or INVALID_SET_HANDLE after a removal, until flush (F069).
            core::flat_hash_map<ecs::entity, u32> mPendingLockedSets = {};
            // Live entities gaining switchable components in this scope. Reads still see the world until flush.
            core::flat_hash_map<ecs::entity, ecs::component_mask> mLockedAdds = {};
            core::memory::frame_allocator mScratch;                           // no default: sized by the constructor
            std::vector<u8> mBlobBuffer = {};
            script_mode mMode = script_mode::EDIT;
            bool mStopRequested = false;
            script_phase mCurrentPhase = script_phase::COUNT;
            script_host_status mStatus = script_host_status::UNINITIALISED;
            ecs::component_id mScriptComponentId = {};
            ecs::observer_id mAddedObserver = {};
            ecs::observer_id mRemovedObserver = {};
            ecs::observer_id mDestroyedObserver = {};       // forgets the entity names
            core::small_vector<ecs::component_id, 2> mActivityTags = {};     // set_activity_tags
            std::vector<ecs::observer_id> mActivityObservers = {};          // ADDED and REMOVED per activity tag
            // Entities whose activity may have changed, recorded by the tag observers in PLAY mode only; the second
            // list is the one being processed (both keep their capacity).
            std::vector<ecs::entity> mActivityChanges = {};
            std::vector<ecs::entity> mActivityProcessing = {};
            std::vector<i32> mActivitySlotsOff = {};       // process_activity_changes' set_active batches
            std::vector<i32> mActivitySlotsOn = {};
            u16 mClassCallbacks = 0;                       // the callback bits of every loaded class, OR-ed
            std::filesystem::path mAssemblyPath = {};
            bool mAssemblyLoaded = false;
            std::function<core::result<void>(const std::filesystem::path &)> mLoadCheck = {};
            bool mInFlush = false;
            u32 mGameCodeDepth = 0;             // see runs_game_code()
            // Slots already returned by the host during OnCreate or OnReload, before map_slot.
            std::span<const conjure_create_request> mCreatingRequests = {};
            std::span<const script_entry_id> mCreatingEntries = {};
            bool mProcessingActivity = false;   // inside process_activity_changes' set_active calls
            u32 mNextScopeId = 1;
            u32 mReloadCount = 0;
            u64 mAssetRevision = 1;
            std::unordered_map<i32, std::vector<live_asset>> mLiveAssets = {};
            u32 mZombieAssemblies = 0;
            bool mDispatchedStart = false;
            std::vector<u64> mWarnedMissingClasses = {};
            std::vector<u64> mWarnedMirrorNames = {};
            std::vector<faulted_slot> mFaultedBeforeMapped = {};            // faults inside create_instances
            std::vector<conjure_collision_record> mCollisionRecords = {};   // dispatch_collision_events' batch
            std::unordered_map<ecs::entity, std::string> mEntityNames = {};
            entity_name_source *mNameSource = nullptr;      // non-owning; set_entity_name_source
            std::function<std::span<const collision_event>()> mCollisionSource = {};
            ui_event_source *mUiEventSource = nullptr;      // non-owning; set_ui_event_source
            std::function<f32()> mTimeScaleSource = {};     // set_time_scale_source
            conjure_managed_memory mManagedMemoryBaseline = {};   // the previous sample_managed_memory counters
            bool mHasManagedMemoryBaseline = false;

        public:
            explicit script_runtime(std::unique_ptr<script_host> host);

            /// <summary>
            /// destroy_all(false) when instances are still alive, then shuts the host down.
            /// </summary>
            ~script_runtime();

            script_runtime(const script_runtime &) = delete;
            script_runtime &operator=(const script_runtime &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // Lifetime

            /// <summary>
            /// Bindings must have filled native_api() before this call; the core entries are filled here, and then
            /// on_core_entries_filled runs over the complete table, before the table is validated, before the host's
            /// handshake and before any game assembly loads (so a wrap it installs sees every call the load makes).
            /// Initialises the host and loads config.gameAssemblyPath when set. A host start or table
            /// validation failure leaves the runtime DISABLED: entries keep their JSON with INVALID_SLOT and
            /// every phase is a no-op. A failure to load config.gameAssemblyPath is returned
            /// (ASSEMBLY_LOAD_FAILED) but leaves the runtime READY without an assembly (03_scripting.md 6:
            /// scenes still load); call load_game_assembly again once it is built.
            /// </summary>
            [[nodiscard]] core::result<void> initialise(const script_runtime_config &config);

            /// <summary>
            /// destroy_all(true), unload, host shutdown. The runtime may be initialised again.
            /// </summary>
            void shutdown();

            /// <summary>
            /// The world scripts act on (non-owning; nullptr detaches). Registers the script_component and
            /// activity tag observers on it and adopts the script sets its entities already carry (queuing their
            /// creates in PLAY mode); the owner must destroy_all() before destroying the world. Swapping
            /// to another world destroys the live instances of the old one without OnDestroy (WARN when
            /// any exist): instances are bound to the ids of the world they were created on. The recorded
            /// activity changes are forgotten; instances that outlived a detach from the same world are checked
            /// against their entity's tags again in PLAY mode.
            /// </summary>
            void attach_world(ecs::world *world);

            /// <summary>
            /// The registry [EcsComponent] types register into (non-owning). Needed for
            /// component_register_managed and component_lookup_type; defaults to none.
            /// </summary>
            void attach_registry(ecs::component_registry *registry);

            /// <summary>
            /// The source scripting.collision_dispatch reads (the engine binds physics_world::contact_events).
            /// </summary>
            void set_collision_source(std::function<std::span<const collision_event>()> source);

            /// <summary>
            /// The source scripting.ui_dispatch reads (non-owning; nullptr, the default, uninstalls it): the engine
            /// installs the game UI's event queue. The caller keeps it alive while it is installed, and does not
            /// install or uninstall a source from inside that source's own dispatch.
            /// </summary>
            void set_ui_event_source(ui_event_source *source) noexcept;

            /// <summary>
            /// The scale the next frame runs at (the engine binds the application's pending time scale): it is copied
            /// into the frame block's pending_time_scale at the start of flush_pending, run_phase,
            /// dispatch_collision_events and dispatch_ui_events (the OnDisable and OnDestroy that destroy_all and a
            /// reload run read the field as written last), so a script created by the editor's Play reads the scale
            /// its session starts at even when a Stop and a Play share one frame. An empty function (the default)
            /// leaves the field as it was written last.
            /// </summary>
            void set_time_scale_source(std::function<f32()> source);

            /// <summary>
            /// The component ids that make an entity inactive (the engine passes scene.disabled and scene.inactive,
            /// so this module needs no scene code): an instance is active while its entity is alive and carries
            /// none of them. Invalid ids are ignored; an empty span (the default) makes every instance active. The
            /// runtime observes ADDED and REMOVED of each tag on the attached world (again after attach_world) and
            /// records the entity only in PLAY mode, with a ready host, when it carries a script_component: nothing
            /// is recorded in EDIT mode, and set_mode and attach_world forget what was recorded, because a PLAY
            /// session creates every instance from its entity's current tags (CREATE_FLAG_INACTIVE). A recorded
            /// change takes effect where a Destroy does, at the first of: a flush_pending (the end of the phase that
            /// made it; for a change made outside a phase, also the flushes of frame_begin, frame_end and set_mode,
            /// which run no phase, so a query scope OnEnable or OnDisable opens there is refused with NOT_IN_PHASE),
            /// the start of the next run_phase, the start of dispatch_collision_events, and before a hot reload or a
            /// set replace (deserialize_entity_scripts, read_set_json) touches live instances. There the instances
            /// whose state differs get one conjure_managed_api::set_active call for those that became inactive
            /// (OnDisable), then one for those that became active (OnEnable, then OnStart before the next
            /// FIXED_UPDATE or UPDATE when it never ran); a change undone before that point calls nothing. An
            /// inactive instance joins no phase, gets no collision records and is not marked started. Changing the
            /// tags in PLAY mode re-checks every entity with live scripts at the next of those points.
            /// </summary>
            void set_activity_tags(std::span<const ecs::component_id> tags);

            /// <summary>
            /// The ids set_activity_tags kept (the valid ones, in the order given).
            /// </summary>
            [[nodiscard]] std::span<const ecs::component_id> activity_tags() const noexcept {
                return std::span<const ecs::component_id>(mActivityTags.data(), mActivityTags.size());
            }

            /// <summary>
            /// True when the entity is alive in the attached world and carries none of the activity tags; false
            /// without a world and for a dead entity.
            /// </summary>
            [[nodiscard]] bool is_entity_active(ecs::entity entity) const noexcept;

            /// <summary>
            /// True when a class of the loaded game assembly overrides the callback (the union of the callback
            /// masks, computed when an assembly load commits its classes); false without an assembly and for COUNT.
            /// The engine converts physics STAY contacts only while this answers true for COLLISION_STAY.
            /// </summary>
            [[nodiscard]] bool any_class_has(script_callback callback) const noexcept;

            /// <summary>
            /// True while a callback of the game's scripts runs, whoever caused it (a phase, a flush, a change of the
            /// mode, a hot reload), and while what they asked for is carried out. What changes in the world meanwhile
            /// is the game's doing: the editor tells it from its own edits by this.
            /// </summary>
            [[nodiscard]] bool runs_game_code() const noexcept {
                return mGameCodeDepth > 0;
            }

            /*---------------------------------------------------------------*/
            // Assemblies (3.8)

            /// <summary>
            /// Loads the game assembly: new load context, classes staged then committed, every entry whose
            /// class now exists is created in PLAY mode. With an assembly already loaded this is a reload.
            /// NOT_INITIALISED, ASSEMBLY_LOAD_FAILED, or NOT_SUPPORTED once a gated run's startup has ended
            /// (core::runtime_loading: a Distribution game loads no managed code after startup); nothing changes.
            /// </summary>
            [[nodiscard]] core::result<void> load_game_assembly(const std::filesystem::path &assemblyPath);

            /// <summary>
            /// Hot reload: load new -> collect fields -> destroy -> unload -> swap registries -> recreate. OnCreate
            /// runs once per entity lifetime: an entry whose OnCreate returned (the CREATED flag) is recreated with
            /// CREATE_FLAG_ALREADY_CREATED and runs OnReload after its fields are restored, an entry whose create
            /// was still queued, or whose OnCreate threw, runs OnCreate, and OnStart does not run again (an entry
            /// whose OnCreate threw never attempted it: it runs after that OnCreate). The destroys and activity changes
            /// still pending take effect first, on the old instances (OnDestroy, OnDisable, OnEnable); a recreated
            /// instance then starts in its entity's state (CREATE_FLAG_INACTIVE). A failed load leaves the running
            /// game untouched; a leaked load context is a WARN (ASSEMBLY_LEAKED is logged, not returned). A
            /// Distribution game has no hot reload: once its startup has ended this is NOT_SUPPORTED, as for
            /// load_game_assembly, and nothing changes.
            /// </summary>
            [[nodiscard]] core::result<void> reload_game_assembly(const std::filesystem::path &assemblyPath);

            /// <summary>
            /// Asked with the path before each load and reload; an error refuses it, is returned as it is and changes
            /// nothing. The editor loads only the current build of its project's scripts this way. An empty function,
            /// the default, lets every assembly load.
            /// </summary>
            void set_load_check(std::function<core::result<void>(const std::filesystem::path &)> check);

            /// <summary>
            /// Takes the game assembly away as a reload with an assembly without classes would: the instances are
            /// destroyed without OnDestroy, every entry keeps its fields, and no class is known until the next load.
            /// Nothing happens without an assembly.
            /// </summary>
            void unload_game_assembly();

            /*---------------------------------------------------------------*/
            // Frame flow (3.2-3.5)

            /// <summary>
            /// EDIT -> PLAY creates every instance of the attached world's entities (and flushes), the instances of
            /// an inactive entity with CREATE_FLAG_INACTIVE; PLAY -> EDIT destroys them (OnDisable for an active one,
            /// then OnDestroy) and clears their CREATED, STARTED, FAULTED and INACTIVE flags, so the next PLAY runs
            /// OnCreate and OnStart again (the created and started flags are for hot reload only). Both forget the
            /// recorded activity changes.
            /// </summary>
            void set_mode(script_mode mode);

            /// <summary>
            /// Give the SDK a chance to commit dirty game settings. At frame end the SDK rate-limits
            /// writes. A scene transition or end of Play forces a write even within that interval.
            /// </summary>
            void flush_saved_data(bool force);

            /// <summary>
            /// Ask the editor to leave the current Play after returning from managed code.
            /// Additional requests in this session coalesce and Stop clears the request.
            /// </summary>
            void request_play_stop() noexcept {
                mStopRequested = mMode == script_mode::PLAY;
            }

            /// <summary>
            /// Whether the current Play session requested Stop.
            /// </summary>
            [[nodiscard]] bool play_stop_requested() const noexcept {
                return mStopRequested;
            }

            /// <summary>
            /// Add this frame's routed button transitions to the next fixed script phase, once per frame
            /// after the input block is written. A press and release can both arrive before that step.
            /// </summary>
            void collect_fixed_input() noexcept;

            /// <summary>
            /// Drop waiting transitions when simulation stops or the window loses focus. The frame snapshot
            /// stays available to Update.
            /// </summary>
            void clear_fixed_input() noexcept {
                mFixedInput = {};
            }

            /// <summary>
            /// The recorded activity changes take effect first (set_activity_tags; their OnDisable and OnEnable run
            /// in the phase), then one managed call for the phase, then the open query scopes are force-closed
            /// (WARN), the deferred commands flushed and flush_pending() run while the phase is still current (so
            /// OnCreate/OnDestroy of that flush may open query scopes). Outside run_phase and
            /// dispatch_collision_events (FIXED_UPDATE) a query scope is refused with NOT_IN_PHASE: the
            /// flushes of frame_begin, frame_end and set_mode run no phase.
            /// </summary>
            void run_phase(script_phase phase, f32 deltaTime);

            /// <summary>
            /// Processes the pending destroys (OnDisable for an active instance, then OnDestroy, then entity
            /// destruction), the creates (one create_instances call: OnCreate, or OnReload for an entry a hot reload
            /// recreates, each with CREATE_FLAG_INACTIVE when its entity is inactive) and the recorded activity
            /// changes (set_activity_tags) until all three are empty or MAX_FLUSH_ITERATIONS passed.
            /// </summary>
            void flush_pending();

            /// <summary>
            /// Runs as the FIXED_UPDATE phase: the recorded activity changes take effect first (set_activity_tags),
            /// then one conjure_collision_record is built per participating live, active entry whose class overrides
            /// the callback of the event's kind (COLLISION_STAY included) and they go out in one dispatch_collisions
            /// call. The record buffer is kept between calls, so a warm dispatch allocates nothing.
            /// </summary>
            void dispatch_collision_events(std::span<const collision_event> events);

            /// <summary>
            /// Runs as scripting.ui_dispatch, in UPDATE before scripting.update (docs/design/19_ui_system.md 4.3):
            /// takes the installed source's batch and, when it holds records, makes one dispatch_ui_events call inside
            /// the UPDATE phase (the recorded activity changes take effect first, the handlers' open query scopes are
            /// force-closed and the deferred commands flushed afterwards) and reports the statuses back
            /// (ui_event_source::ui_events_dispatched). A runtime that is not ready makes no managed call and reports
            /// NOT_INITIALISED. No source, or an empty batch, does nothing. Allocates nothing.
            /// </summary>
            void dispatch_ui_events();

            /// <summary>
            /// Destroys every live instance (when asked, OnDisable for an active one, then OnDestroy) and clears the
            /// pending queues and the recorded activity changes; entries keep their JSON with INVALID_SLOT and lose
            /// their CREATED, STARTED, FAULTED and INACTIVE flags.
            /// </summary>
            void destroy_all(bool callOnDestroy);

            /// <summary>
            /// destroy_all for the scripts of the given entities only (a scene about to unload while others stay):
            /// the live instances of every listed entity that is alive in the attached world are destroyed in one
            /// managed call (when asked, OnDisable for an active one, then OnDestroy, the entities still alive),
            /// their pending creates and recorded activity changes are dropped, and their entries keep their JSON
            /// with INVALID_SLOT and lose their CREATED, STARTED, FAULTED and INACTIVE flags. The entities stay
            /// alive (the caller destroys them), and the instances, pending creates and recorded changes of every
            /// other entity are untouched, as are the instances already detached for a deferred OnDestroy and the
            /// destroys Entity.Destroy queued. Dead, unscripted and repeated entities are ignored; an empty span does
            /// nothing.
            /// </summary>
            void destroy_entities(std::span<const ecs::entity> entities, bool callOnDestroy);

            /*---------------------------------------------------------------*/
            // Scripts of an entity (3.3, 3.4, 3.6)

            /// <summary>
            /// Adds a script_component when missing, appends an entry with the given JSON fields (an object;
            /// invalid = defaults) and, in PLAY mode, queues its creation for the next flush. An invalid id
            /// when the entity is dead, the world detached or the entity already carries this class or
            /// MAX_SCRIPTS_PER_ENTITY scripts. A first script on a live entity while the world is locked is
            /// deferred: the set is made now and the script_component is recorded in deferred_commands(), so the
            /// flush adds it and queues the creation; the returned id stays valid (code sweep F069).
            /// An id is_deferred_reserved() answers true for takes the script anyway: the entry is staged in a
            /// set of its own and the script_component is recorded in deferred_commands() behind the earlier
            /// commands on the id, so the flush places the entity with the set and queues the creation (a
            /// destroy or a removal of script_component recorded later drops the staged scripts, as it drops
            /// the component). The returned id names the entry in that set; when the entity already holds a
            /// script_component at the flush (a deferred instantiation root whose archive carries scripts), the
            /// staged entries are appended to its set instead and the id goes stale; entries that would take that
            /// set past MAX_SCRIPTS_PER_ENTITY are dropped at the flush with a WARN. A class already on the root
            /// wins over the staged script, with an ERROR. Known duplicates fail immediately, even in a query.
            /// 'entityFields' names the top-level fields that hold entity references
            /// (script_entry::entityFields; stored sorted, without repeats and without empty names), so the entry's
            /// references survive save and load while the class's metadata is not loaded.
            /// </summary>
            [[nodiscard]] script_entry_id add_script(
              ecs::entity entity,
              u64 classHash,
              const core::json::value &fields,
              std::span<const std::string> entityFields = {}
            );

            /// <summary>
            /// The same by the class's full C# name, which the entry keeps (script_entry::className): its JSON form
            /// then names the class even while it is not loaded.
            /// </summary>
            [[nodiscard]] script_entry_id add_script(
              ecs::entity entity,
              std::string_view className,
              const core::json::value &fields,
              std::span<const std::string> entityFields = {}
            );

            /// <summary>
            /// True if adding this exact class would duplicate a known script, including deferred requests.
            /// A reserved prefab's own scripts become known at flush.
            /// </summary>
            [[nodiscard]] bool has_script(ecs::entity entity, u64 classHash) const noexcept;

            /// <summary>
            /// Destroys the entry's instance now (OnDisable when it is active, then OnDestroy, entity alive) and
            /// removes the entry. Ignored (DEBUG log) when the id does not belong to the entity's script set or no
            /// world is attached.
            /// </summary>
            void remove_script(ecs::entity entity, script_entry_id id);

            /// <summary>
            /// Rewrites one field's JSON; in PLAY mode also applies it to the live instance as a single-field
            /// blob. INSTANCE_NOT_FOUND, CLASS_NOT_FOUND, FIELD_NOT_FOUND, INVALID_ARGUMENT (type mismatch).
            /// </summary>
            [[nodiscard]] core::result<void> set_field(
              script_entry_id id,
              u64 fieldHash,
              const core::json::value &value
            );

            /// <summary>
            /// The entry's fields; for a live entry the JSON is refreshed from the instance first (unknown
            /// JSON keys preserved). INSTANCE_NOT_FOUND.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> collect_entry_fields(script_entry_id id);

            /// <summary>
            /// {"scripts":[{"class","hash","fields"}]} of the entity's set (live fields refreshed first), each
            /// entry with "started": true and "created": true when its STARTED and CREATED flags are set and with
            /// "entityFields", the sorted names of the top-level fields with entity references that its loaded class
            /// does not describe or that hold a real id (not null, not archive-local), when there are any: such a
            /// text stays right when it is read back after a reload took the class away.
            /// "class" is the loaded class's name, else the one the entry keeps, "" when neither is known;
            /// {"scripts":[]} for an entity without scripts. ENTITY_NOT_ALIVE through the ecs category.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> serialize_entity_scripts(ecs::entity entity);

            /// <summary>
            /// Replaces the entity's scripts from the serialize_entity_scripts form. A live instance stays when the
            /// JSON has a "created" entry of its class for it (or any entry of it when its OnCreate threw): the fields
            /// whose values differ are written to it, a field the JSON leaves out gets the class default, and no
            /// callback runs, so its private state goes on (#473). Every other live instance is destroyed (OnDisable
            /// when active, then OnDestroy), and in PLAY mode an instance is queued for every other entry: one with
            /// "created" gets OnReload instead of OnCreate, one with "started" no OnStart; without them (older JSON)
            /// both run. The activity changes still pending take effect first, on the live instances. INVALID_ARGUMENT
            /// for malformed JSON, among it an "entityFields" that is present but not an array of non-empty strings
            /// (null included; an empty array marks nothing and is not written back). A "class" that does not fit the
            /// "hash" beside it is dropped: the hash decides.
            /// </summary>
            [[nodiscard]] core::result<void> deserialize_entity_scripts(
              ecs::entity entity,
              const core::json::value &scripts
            );

            /// <summary>
            /// Rewrites every ENTITY field (and LIST of ENTITY) of the entity's scripts through 'remap' using
            /// the class schema, and every marked entity field the schema does not describe (all of them while the
            /// class is not loaded), then re-applies the fields when live.
            /// </summary>
            void remap_entity_fields(ecs::entity entity, const std::function<ecs::entity(ecs::entity)> &remap);

            /// <summary>
            /// Every entry id of the entity in set order (empty without scripts).
            /// </summary>
            [[nodiscard]] std::vector<script_entry_id> scripts_of(ecs::entity entity) const;

            /// <summary>
            /// The entry behind an id, or nullptr.
            /// </summary>
            [[nodiscard]] const script_entry *entry(script_entry_id id) const noexcept;

            /// <summary>
            /// The entry a managed slot belongs to, or an invalid id.
            /// </summary>
            [[nodiscard]] script_entry_id entry_of_slot(i32 slot) const noexcept;

            /// <summary>
            /// Sets one script's own saved switch. Updates and callbacks observe it at the next activity point.
            /// </summary>
            [[nodiscard]] core::result<void> set_entry_enabled(ecs::entity entity, u32 index, bool enabled);

            /// <summary>
            /// Reads the script's own switch immediately, even during creation. False for an unknown slot.
            /// </summary>
            [[nodiscard]] bool is_slot_enabled(i32 slot) const noexcept;

            /// <summary>
            /// Changes a script's own switch from its managed instance, including inside OnCreate and OnReload.
            /// </summary>
            [[nodiscard]] core::result<void> set_slot_enabled(i32 slot, bool enabled);

            /// <summary>
            /// Called by the REMOVED observer on script_component (and by ops.destruct for sets freed with live
            /// instances): detaches the set's slots and defers their OnDestroy (after OnDisable for an active
            /// instance) to the next flush.
            /// </summary>
            void on_component_removed(ecs::entity entity, const script_component &component);

            /// <summary>
            /// Called by the ADDED observer: adopts the set (owner = entity; for a zero handle the scripts
            /// add_script staged on a reserved id, or else an empty set) and queues creates in PLAY mode.
            /// </summary>
            void on_component_added(ecs::entity entity, script_component &component);

            /// <summary>
            /// Entity.Destroy() from C#: an entity with live scripts is destroyed at the next flush, after
            /// OnDestroy (preceded by OnDisable for an active instance) ran with the entity alive (even when
            /// requested inside a query scope); one without
            /// is destroyed now, or through deferred_commands() while the world is locked. An id
            /// is_deferred_reserved() answers true for (it has no instance yet) records the destroy in
            /// deferred_commands(), where it wins over every command on the id: the id never becomes alive. On a
            /// root is_deferred_instance() answers true for, the flush cancels the whole copy, so the archive's
            /// inner entities never become alive either. Anything else that is not alive is ignored.
            /// </summary>
            void request_entity_destroy(ecs::entity entity);

            /// <summary>
            /// script_mark_faulted: records the FAULTED flag on the entry of a slot with a WARN (an OnCreate or
            /// OnReload fault disables every callback of the instance, any other callback is disabled after three
            /// consecutive faults). A fault reported inside create_instances, before the slot is mapped, is
            /// applied and logged once the slot is.
            /// </summary>
            void mark_faulted(i32 slot, script_callback callback);

            /// <summary>
            /// The collision source set with set_collision_source(), or an empty function.
            /// </summary>
            [[nodiscard]] const std::function<std::span<const collision_event>()> &collision_source() const noexcept {
                return mCollisionSource;
            }

            /*---------------------------------------------------------------*/
            // Entity names of the core entity_* entries: the installed entity_name_source while it keeps the names
            // of the attached world (the bindings install the active scene's), otherwise the runtime's own table,
            // which lets Entity.Create(name) / Entity.Find(name) work with ecs alone

            /// <summary>
            /// The source the name calls below go to while its keeps_names_of answers true for the attached world
            /// (non-owning; nullptr, the default, uninstalls it). The caller keeps it alive while it is installed.
            /// </summary>
            void set_entity_name_source(entity_name_source *source) noexcept;

            /// <summary>
            /// The installed name source, or nullptr.
            /// </summary>
            [[nodiscard]] entity_name_source *name_source() const noexcept {
                return mNameSource;
            }

            /// <summary>
            /// Names an entity (empty erases). Through the name source when it keeps the attached world's names
            /// (entity_name_source::assign), otherwise in the runtime's table, where the name lives until the entity
            /// is destroyed, by any path (an observer of the attached world), or the world is detached. Without a
            /// world nothing happens.
            /// </summary>
            void set_entity_name(ecs::entity entity, std::string_view name);

            /// <summary>
            /// The name of a live entity, or "": from the name source when it keeps the attached world's names,
            /// otherwise from the runtime's table.
            /// </summary>
            [[nodiscard]] std::string_view entity_name(ecs::entity entity) const noexcept;

            /// <summary>
            /// A live entity named 'name', or NULL_ENTITY ("" finds nothing): the name source's find when it keeps
            /// the attached world's names, otherwise the first live entity of the runtime's table (in no
            /// particular order).
            /// </summary>
            [[nodiscard]] ecs::entity find_entity_by_name(std::string_view name) const;

            /// <summary>
            /// Entities with a name in the runtime's own table (diagnostics and tests); names kept by the name
            /// source are not counted.
            /// </summary>
            [[nodiscard]] usize entity_name_count() const noexcept {
                return mEntityNames.size();
            }

            /// <summary>
            /// component_lookup_type: true the first time a mirror name mismatches since the last assembly
            /// load, shutdown or world attach (the caller logs it then); false after that.
            /// </summary>
            [[nodiscard]] bool note_mirror_mismatch(u64 nameHash);

            /*---------------------------------------------------------------*/
            // DOD query scopes (3.9)

            /// <summary>
            /// Opens a scope over the archetypes holding every type of 'typeIds' (1..8) and none of 'withoutIds'
            /// (0..8): locks the world, fills the chunk views (columns in 'typeIds' order, null for an absent
            /// id) and bumps the change versions of the written columns. Required components must be on unless
            /// includeSwitchedOff is true. Exclusions test presence. Bit i of 'writeMask' marks typeIds[i] as
            /// written; a column whose id no set bit names is only read and keeps its change version, so change
            /// filters downstream (transform propagation) skip it (code sweep F610). An id repeated with and
            /// without its bit counts as written. WRONG_THREAD, NOT_IN_PHASE, NOT_INITIALISED, INVALID_ARGUMENT (no
            /// world, a bad or unregistered id in either list, a without id that is also in 'typeIds', a mask bit
            /// at or past the size of 'typeIds'; id 0 is never valid, R4). Allocation-free once warm: the ecs::query
            /// is cached by required, excluded, and written ids and the includeSwitchedOff option
            /// (cached_query_count()) and finished scope states are reused, so the scripting.update_10k_dod gate
            /// of 08_testing.md 7.1 holds.
            /// </summary>
            [[nodiscard]] core::result<u32> begin_query_scope(
              std::span<const u32> typeIds,
              std::span<const u32> withoutIds,
              u32 writeMask,
              conjure_query_scope &out,
              bool includeSwitchedOff = false
            );

            /// <summary>
            /// begin_query_scope with every column written (the bit of every id of 'typeIds' set).
            /// </summary>
            [[nodiscard]] core::result<u32> begin_query_scope(
              std::span<const u32> typeIds,
              std::span<const u32> withoutIds,
              conjure_query_scope &out
            );

            /// <summary>
            /// begin_query_scope(typeIds, {}, out): a scope that excludes nothing and writes every column.
            /// </summary>
            [[nodiscard]] core::result<u32> begin_query_scope(std::span<const u32> typeIds, conjure_query_scope &out);

            /// <summary>
            /// Closes a scope (unknown ids are ignored with a DEBUG log) and flushes deferred_commands()
            /// once no scope stays open.
            /// </summary>
            void end_query_scope(u32 scopeId);

            [[nodiscard]] u32 open_query_scope_count() const noexcept {
                return static_cast<u32>(mQueryScopes.size());
            }

            /// <summary>
            /// Distinct queries begin_query_scope has cached, including the switch filter,
            /// since the world was attached.
            /// </summary>
            [[nodiscard]] u32 cached_query_count() const noexcept {
                return static_cast<u32>(mQueryCache.size());
            }

            /*---------------------------------------------------------------*/
            // Ids reserved in deferred_commands() (17_demo_games.md P2)
            //
            // Entity.Create inside a query scope returns an id deferred_commands() reserved; the entity exists
            // once the flush applies the buffer. Changes requested on such an id before that are recorded in
            // the same buffer behind its create and applied in order. Until the flush the id is not alive:
            // is_alive, component_has and component_get answer as for a dead entity.

            /// <summary>
            /// Remembers an id create_entity() of deferred_commands() reserved, until the flush that makes it
            /// alive or releases it. 'recorded' are the components the caller already added to it in the buffer.
            /// A null id is ignored; noting an id twice adds the components to the first note.
            /// </summary>
            void note_deferred_reserved(ecs::entity entity, std::span<const ecs::component_id> recorded = {});

            /// <summary>
            /// Remembers the root deferred_commands().instantiate() returned, until the flush. Its archive
            /// gives it components the runtime does not see, so record_reserved_remove always records for it.
            /// A null id is ignored.
            /// </summary>
            void note_deferred_instance(ecs::entity root);

            /// <summary>
            /// True for an id note_deferred_reserved or note_deferred_instance remembered that no flush of
            /// deferred_commands() has applied yet (the world's is_alive answers false for it).
            /// </summary>
            [[nodiscard]] bool is_deferred_reserved(ecs::entity entity) const noexcept;

            /// <summary>
            /// True for a root note_deferred_instance remembered that no flush has applied yet. Such a root takes
            /// component, script and destroy requests like any reserved id; record_reserved_remove cannot tell
            /// what its archive holds, so it always records for it.
            /// </summary>
            [[nodiscard]] bool is_deferred_instance(ecs::entity entity) const noexcept;

            /// <summary>
            /// component_add on a reserved id: records add_raw in deferred_commands() and returns true; false
            /// (nothing recorded) for any other id or an unregistered component id. At the flush a second add of
            /// a component with a value overwrites the first, as a set would; an add without a payload gives the
            /// default value only when no earlier add on the id carried one, and otherwise keeps that value.
            /// </summary>
            bool record_reserved_add(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload);

            /// <summary>
            /// Records an add on a live entity in a locked world. A switch in this scope can target that addition.
            /// </summary>
            void record_locked_add(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload);

            /// <summary>
            /// Remove the script component during a query. A following add starts a new set.
            /// </summary>
            [[nodiscard]] bool record_locked_script_remove(ecs::entity entity);

            /// <summary>
            /// Sets a held component's own switch, recording the change during a query. False for a dead entity,
            /// an unknown or unswitchable type, or a missing component. A reserved prefab's contents resolve at flush.
            /// </summary>
            [[nodiscard]] bool set_component_enabled(ecs::entity entity, ecs::component_id id, bool enabled);

            /// <summary>
            /// component_set on a reserved id: records set_raw in deferred_commands() and returns true; false for
            /// any other id or an unregistered component id. A set the flush finds no component for (no add of the
            /// component on the id is left at the flush: none was recorded, or a later remove took it) is skipped
            /// and counted in the flush's DEBUG line. A
            /// tag has no value to write: nothing is recorded and the call still returns true.
            /// </summary>
            bool record_reserved_set(ecs::entity entity, ecs::component_id id, std::span<const std::byte> payload);

            /// <summary>
            /// component_remove on a reserved id: records remove_raw in deferred_commands() (cancelling the
            /// earlier adds and sets of the component on it) and returns true when the commands recorded so far
            /// give it the component, and always for an instantiation root. False, with nothing recorded, when
            /// there is nothing to remove, for any other id and for an unregistered component id. Removing
            /// script_component also drops the scripts add_script staged on the id.
            /// </summary>
            bool record_reserved_remove(ecs::entity entity, ecs::component_id id);

            /*---------------------------------------------------------------*/
            // Accessors

            [[nodiscard]] conjure_native_api &native_api() noexcept {
                return mNativeApi;
            }

            [[nodiscard]] conjure_frame_block &frame_block() noexcept {
                return *mFrameBlock;
            }

            [[nodiscard]] const script_class_registry &classes() const noexcept {
                return mClasses;
            }

            /// <summary>
            /// The registry the native script_register_class/field entries fill (staging while a load runs).
            /// </summary>
            [[nodiscard]] script_class_registry &classes_mutable() noexcept {
                return mClasses;
            }

            [[nodiscard]] script_store &store() noexcept {
                return mStore;
            }

            [[nodiscard]] const script_store &store() const noexcept {
                return mStore;
            }

            [[nodiscard]] script_host_status status() const noexcept {
                return mStatus;
            }

            [[nodiscard]] script_mode mode() const noexcept {
                return mMode;
            }

            /// <summary>
            /// Phase being run, or COUNT outside a script phase (query_begin is refused with NOT_IN_PHASE then; the
            /// bindings entries check the thread only, 15_bindings.md 3.2; R54).
            /// </summary>
            [[nodiscard]] script_phase current_phase() const noexcept {
                return mCurrentPhase;
            }

            /// <summary>
            /// The buffer bindings record structural requests into while world::is_locked(); flushed at
            /// query_end and at the phase-end force-close (R5, R54), when the world is not locked by anything
            /// else then. Valid while a world is attached. An id reserved here is passed to
            /// note_deferred_reserved / note_deferred_instance so later requests on it are recorded too.
            /// </summary>
            [[nodiscard]] ecs::command_buffer &deferred_commands() noexcept;

            [[nodiscard]] ecs::world *world() const noexcept {
                return mWorld;
            }

            [[nodiscard]] ecs::component_registry *registry() const noexcept {
                return mRegistry;
            }

            [[nodiscard]] script_host &host() noexcept {
                return *mHost;
            }

            [[nodiscard]] const script_host &host() const noexcept {
                return *mHost;
            }

            /// <summary>
            /// The backend of the host: NULL_HOST also in an editor that found no .NET runtime, where scripts cannot
            /// run and only their components are kept.
            /// </summary>
            [[nodiscard]] script_backend backend() const noexcept {
                return mHost->backend();
            }

            [[nodiscard]] ecs::component_id script_component_id() const noexcept {
                return mScriptComponentId;
            }

            [[nodiscard]] const std::filesystem::path &assembly_path() const noexcept {
                return mAssemblyPath;
            }

            [[nodiscard]] bool is_assembly_loaded() const noexcept {
                return mAssemblyLoaded;
            }

            [[nodiscard]] script_runtime_stats stats() const noexcept;

            /// <summary>
            /// Samples the managed heap through conjure_managed_api::sample_memory (the engine calls it once per
            /// frame, at step 15 of 06_engine_loop.md, on the main thread) and returns what changed since the
            /// previous sample. Every field is 0 without a ready host or when the sample fails, and the next
            /// sample then starts over. The first sample after initialise, and a sample whose cumulative counters
            /// went down (the managed runtime restarted), report the heap size and 0 for the rest.
            /// </summary>
            [[nodiscard]] managed_memory_delta sample_managed_memory();

            /// <summary>
            /// A change to the world sets, their authored fields or the available classes invalidates the engine's
            /// list of asset owners. Reading or writing an archive alone does not adopt its scripts.
            /// </summary>
            [[nodiscard]] u64 asset_revision() const noexcept {
                return mAssetRevision;
            }

            /// <summary>
            /// Visits the typed asset ids in a stored or loader-parsed set, including lists and code defaults.
            /// Main thread. No managed callbacks. The class and field belong to the current assembly.
            /// </summary>
            void visit_asset_fields(
              u32 handle,
              const std::function<void(const script_class_info &, const script_field_info &, core::uuid)> &visit,
              bool creatingOnly = false
            ) const;

            /// <summary>
            /// Prepare this batch of managed instances. Only the first batch of a flush starts a new wait period.
            /// </summary>
            core::delegate<void(std::span<const script_entry_id>, bool)> before_create_instances = {};

            /// <summary>Publish a live slot's typed asset ids without rewriting the saved scene fields.</summary>
            [[nodiscard]] bool update_asset_fields(
              i32 slot, std::span<const u64> fields, std::span<const conjure_uuid> ids
            );

            /// <summary>Track the written owner. Read back its final values only after the query flush.</summary>
            void note_component_write(ecs::entity owner, ecs::component_id id);

            /// <summary>Notifies the engine of an asset-bearing component touched by a script.</summary>
            core::delegate<void(ecs::entity, ecs::component_id, bool)> on_asset_write = {};

            /// <summary>Queue asynchronous loads of the final mirror values before audio and drawing.</summary>
            core::delegate<void()> on_late_writes = {};

            /// <summary>Release a pending script request before the editor cancels a deleted asset.</summary>
            core::delegate<void(assets::asset_id)> give_up = {};

            /// <summary>Append released ids to the cancellation list and suspend those types during detach.</summary>
            core::delegate<void(std::span<const assets::asset_type_id>, std::vector<assets::asset_id> &)> let_go_of{};

            /// <summary>Reconsider script references once the module operation has settled.</summary>
            core::delegate<void()> ask_again = {};

            /// <summary>
            /// Fires after a successful load or reload and after unload_game_assembly (editor refreshes inspectors).
            /// </summary>
            core::delegate<void()> on_reloaded = {};

            /// <summary>
            /// Fires during a load, before on_reloaded, when an [EcsComponent] struct lost a field that objects of
            /// the world had a value for. The fields it still has keep theirs.
            /// </summary>
            core::delegate<void()> on_component_values_dropped = {};

            /// <summary>
            /// Runs inside every initialise() once the core entries are filled, with the whole table: the one point
            /// where a wrap over every slot (the bindings' counting thunks and query_end hook) is in place before
            /// the handshake and the game assembly load call the table. initialise() refills the core slots each
            /// time, so the hook runs again on a runtime initialised again after shutdown(); a load or a hot reload
            /// refills nothing and does not run it. One target: binding another replaces it. A core slot the hook
            /// leaves null fails the table validation that follows (the runtime stays DISABLED).
            /// </summary>
            core::delegate<void(conjure_native_api &table)> on_core_entries_filled = {};

            /// <summary>
            /// The single runtime or nullptr. A loader running on a worker can only check presence. A queued
            /// load taken by the main thread uses the ordinary store, like a blocking load.
            /// </summary>
            [[nodiscard]] static script_runtime *active() noexcept;

            /// <summary>
            /// Loops flush_pending() runs for creates and destroys requested from inside OnCreate/OnDestroy.
            /// </summary>
            static constexpr u32 MAX_FLUSH_ITERATIONS = 8;

            /*---------------------------------------------------------------*/
            // Component hooks (called by the script_component ops and serializer, R29)

            /// <summary>
            /// ops.copy: deep-copy a stored or parsed set for a new instance (owner unknown until ADDED).
            /// </summary>
            [[nodiscard]] u32 clone_set_for_copy(u32 handle);

            /// <summary>
            /// ops.destruct: frees the set; live slots are detached and their OnDestroy (after OnDisable for an
            /// active instance) deferred.
            /// </summary>
            void free_set_from_destruct(u32 handle);

            /// <summary>
            /// serializer.writeJson: the {"scripts":[...]} object of a set (live fields refreshed first; the
            /// serialize_entity_scripts form, "started", "created" and "entityFields" included). An importer may
            /// write a parsed set on a worker while the main thread waits and the registry is stable.
            /// </summary>
            void write_set_json(u32 handle, core::json::writer &out);

            /// <summary>
            /// serializer.readJson: replaces the entries of a set from the {"scripts":[...]} object ("started"
            /// and "created" restore their flags, "entityFields" the marked fields, and live instances stay or go
            /// as in deserialize_entity_scripts); creates the set when 'handle' is INVALID_SET_HANDLE and returns the
            /// handle to store. INVALID_ARGUMENT, the set untouched, for malformed JSON, among it an "entityFields"
            /// that is present but not an array of non-empty strings (null included; an empty array marks nothing).
            /// </summary>
            [[nodiscard]] core::result<u32> read_set_json(u32 handle, const core::json::value &in);

            /// <summary>
            /// serializer.remapEntities: archive-local references become real through 'map'; real references
            /// that are targets of 'map' become archive-local (so the same hook serves capture and
            /// instantiation). The references are the ENTITY fields of the class schema, and among the fields it
            /// does not describe (all of them while the class is not loaded) the marked ones and those that hold
            /// archive-local references (find_archive_references), which are marked from then on.
            /// </summary>
            void remap_set_entities(u32 handle, const ecs::entity_remap &map);

        private:
            /*---------------------------------------------------------------*/
            // Internals (script_runtime.cpp)

            [[nodiscard]] bool is_ready() const noexcept;
            void notify_game_event(script_game_event event);
            [[nodiscard]] core::result<void> reload_internal(const std::filesystem::path &assemblyPath);

            /// <summary>
            /// What was asked of the running scripts takes effect while their assembly is still there.
            /// </summary>
            void finish_pending_script_work();

            /// <summary>
            /// The staged classes replace the active ones: the instances leave with their fields kept, the assembly
            /// loaded before is unloaded, and what the new classes describe is created again.
            /// </summary>
            void swap_to_staged_classes();
            void queue_create(script_entry_id id);
            void queue_creates_of_set(u32 handle);
            void adopt_world_sets(bool queueCreates, bool beginningPlay = false);
            void enter_phase(script_phase phase) noexcept;
            void leave_phase() noexcept;
            void refresh_pending_time_scale();
            void process_pending_destroys();
            void process_pending_creates(bool &firstBatch);
            void destroy_slots(std::span<const i32> slots, bool callOnDestroy, script_entry_id *lastPlace = nullptr);
            void refresh_live_fields(script_entry &entryValue);
            [[nodiscard]] core::result<void> apply_entry_fields(
              script_entry &entryValue,
              const core::json::value &fields
            );
            [[nodiscard]] core::result<void> apply_entry_fields_with(
              script_entry &entryValue,
              const script_class_info &info,
              const core::json::value &fields
            );
            void mark_started_entries();
            void register_activity_observers();
            void unregister_activity_observers();
            void recheck_live_entities();
            void note_activity_change(const ecs::world &owner, ecs::entity entity);
            void process_activity_changes();
            [[nodiscard]] script_entry_id switch_target(i32 slot) const noexcept;
            [[nodiscard]] ecs::query &cached_query(const query_cache_key &key, const ecs::query_desc &desc);
            [[nodiscard]] std::unique_ptr<query_scope_state> take_scope_state(usize chunkCount);
            void force_close_query_scopes();
            void flush_deferred_commands();
            void settle_deferred_reservations();
            void drop_deferred_reservations();
            [[nodiscard]] deferred_reservation *find_reservation(ecs::entity entity) noexcept;
            [[nodiscard]] script_entry_id stage_reserved_script(
              ecs::entity entity,
              deferred_reservation &reservation,
              script_entry entryValue
            );
            [[nodiscard]] bool remap_entry_entities(
              script_entry &entryValue,
              const std::function<ecs::entity(ecs::entity)> &remap,
              bool fromFile = false
            );
            void keep_what_the_reload_drops(script_entry &entryValue) const;
            [[nodiscard]] script_entry_id add_entry(ecs::entity entity, script_entry entryValue);
            void warn_missing_class_once(const script_entry &entryValue, ecs::entity owner);
            void log_faulted(i32 slot, script_callback callback, const script_entry &entryValue) const;
            void write_set_entries_json(const script_set &set, core::json::writer &out);
            [[nodiscard]] core::result<void> replace_set_entries(u32 handle, const core::json::value &in);
    };

    /// <summary>
    /// Fills the core-owned entries (log_*, script_*, the five entity_*, component_*, query_*) of a table
    /// with functions that act on script_runtime::active(). Called by script_runtime::initialise.
    /// </summary>
    CONJURE_API void fill_core_native_entries(conjure_native_api &api) noexcept;
}
