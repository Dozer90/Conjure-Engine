#pragma once

#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_service.h"
#include "conjure/modules/module_types.h"
#include "conjure/modules/module_version.h"

#include "conjure/core/api.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The module manager (docs/design/07_modules.md 3 and 4.5): discovers manifests, resolves
// dependencies, loads, unloads and reloads modules in order and hands registrations to consumers.
// Every mutator runs on the main thread at the engine's structural sync point (asserted); request_*
// enqueue work that apply_pending() performs there, between two frames: application::run_frame calls it
// before the next frame opens, with the component registry held across it, and leaves the requests queued
// for a later frame while the registry is busy and cannot be held.
//
// Module roots, binaries, the shadow-copy cache and export folders may lie past Windows' MAX_PATH: from
// 248 characters on the manager opens them in the extended-length form, which Windows accepts up to about
// 32,767 characters; a library the module depends on is still found in the module's own folder. A failed
// load of such a path names the path in its classic form, its length and MAX_PATH in its BINARY_LOAD_FAILED.

namespace conjure::modules {

    struct module_record;

    /// <summary>
    /// A snapshot of the manifests, registered assemblies, and source folders to ship. The export
    /// can write it on a worker while the host continues to use the registry on its own thread.
    /// </summary>
    class CONJURE_API module_export_layout final {
        private:
            friend class module_manager;
            struct layout_entry {
                module_manifest manifest = {};
                std::filesystem::path rootDirectory = {};
            };
            std::vector<layout_entry> mSources = {};

        public:
            /// <summary>
            /// Writes the captured layout. progress receives bytes done and total within each file.
            /// Returning false cancels the copy. As for export_layout, use a staging folder.
            /// </summary>
            [[nodiscard]] core::result<void> write(
              const std::filesystem::path &outputDirectory,
              build_config targetConfig,
              const std::function<bool(u64, u64)> &progress = {}
            ) const;
    };

    namespace detail {
        class shadow_cache_instance;
    }

    /// <summary>
    /// A manifest that module_manager::add_manifest() did not add, with the error it gave.
    /// </summary>
    struct discover_rejection {
        std::filesystem::path manifest = {};
        core::error reason = {};
    };

    /// <summary>
    /// What module_manager::discover() did with the manifests it found.
    /// </summary>
    struct discover_report {
        u32 added = 0;
        std::vector<discover_rejection> rejected = {};          // in name order; a module that was there already is one
    };

    struct module_manager_desc {
        module_host_kind host = module_host_kind::RUNTIME;
        semantic_version engineVersion = host_engine_version();
        module_feature_flags engineFeatures = host_feature_flags();
        build_config binaryConfig = host_build_config();        // selects bin/<platform>-<arch>-<config>
        bool allowSharedLibraries = true;
        bool shadowCopyBinaries = false;
        bool keepBinariesResident = false;                      // debug aid: never close a binary

        // With shadowCopyBinaries: the root below which each manager, at its first shadow copy, makes its own
        // folder p<pid>-<8 hex>/, holds a core::file_lock on the folder's instance.lock while it lives, and copies
        // binaries to <name>/<n>/ inside it (07 D9). Destruction removes the folder, leaving what it cannot remove
        // (a library some code still maps) for a construction in a later process; on a file system without locks
        // such leftovers are kept until deleted by hand. Construction removes the folders whose lock it can take
        // and what older builds left in the root; it stops deleting after 8 entries or once its deletions took
        // 50 ms (checked between entries; the liveness checks are not counted) and keeps the rest. Managers
        // sharing a root never touch each other's copies, across processes only where the file system enforces
        // the lock (conjure/core/file_lock.h); a build older than per-instance folders still empties the whole
        // root.
        std::filesystem::path shadowCopyDirectory = {};
        unload_policy defaultUnloadPolicy = unload_policy::REFUSE_IF_IN_USE;
        // The engine loop's hook: whether a frame of the loop that owns this manager is running. It is called with
        // insideFrameUser, so each manager asks its own host; null = always outside.
        bool (*isInsideFrame)(void *user) = nullptr;
        void *insideFrameUser = nullptr;                        // handed to isInsideFrame as it is; not owned
    };

    class CONJURE_API module_manager {
        private:
            enum class pending_kind : u8 {
                LOAD,
                UNLOAD,
                RELOAD
            };

            struct pending_operation {
                pending_kind kind = pending_kind::LOAD;
                module_id id = {};
                unload_policy policy = unload_policy::REFUSE_IF_IN_USE;
                reload_scope scope = reload_scope::FULL;
            };

            module_manager_desc mDesc = {};

            // Made at the first shadow copy. Declared before mRegistry so it is destroyed after it: the registry
            // unmaps the keepBinariesResident images before the instance folder holding their copies is removed.
            std::unique_ptr<detail::shadow_cache_instance> mShadowInstance{};
            module_registry mRegistry = {};
            service_table mServices = {};
            std::vector<module_consumer *> mConsumers = {};     // non-owning; attach order
            std::vector<discover_rejection> mRejections = {};   // see rejected_manifests()
            std::vector<pending_operation> mPending = {};
            std::atomic<bool> mHasPending = false;
            core::event_bus *mEvents = nullptr;
            std::string mLoadRefusal = {};                      // what refuse_loading() was told about mLoading
            module_id mLoading = {};                            // see loading()
            u32 mNextLoadOrder = 1;

        public:
            module_manager(const module_manager_desc &desc, core::event_bus &events);
            ~module_manager();                                  // unload_all(); FAULTED binaries stay mapped

            module_manager(const module_manager &) = delete;
            module_manager &operator=(const module_manager &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // Host setup: before anything is LOADED.

            /// <summary>
            /// Adds a consumer; consumers attach in add order and detach in reverse. Asserts when
            /// a module is LOADED or the consumer was already added.
            /// </summary>
            void add_consumer(module_consumer &consumer);

            /// <summary>
            /// Removes a consumer. Asserts when a module is LOADED.
            /// </summary>
            void remove_consumer(module_consumer &consumer);

            /// <summary>
            /// Adds a consumer to a manager that may have LOADED modules, without unloading any. For each loaded
            /// module in load order: validate(), then attach() with the registrations its entry made. A module
            /// the consumer refuses stays LOADED for the other consumers and is never attached to this one (one
            /// ERROR names the module and the reason); the first refusal is returned as REGISTRATION_CONFLICT, and
            /// the consumer is added either way. It is asked can_detach(), detach(), restore() and
            /// live_use_count() for a module it refused as for any other. Asserts, changes nothing and returns
            /// core INVALID_ARGUMENT when the consumer was already added. Main thread, outside a frame (asserted,
            /// and refused with core INVALID_STATE, as load()).
            /// </summary>
            [[nodiscard]] core::result<void> add_late_consumer(module_consumer &consumer);

            /// <summary>
            /// Provides a host service to module contexts. Asserts when a module is LOADED.
            /// </summary>
            template <typename ServiceType>
            void provide_service(ServiceType &service) {
                CONJURE_ASSERT(!any_loaded(), "provide_service while a module is loaded");
                if (any_loaded()) {
                    return;
                }
                mServices.provide(service);
            }

            /*---------------------------------------------------------------*/
            // Registration.

            /// <summary>
            /// Registers a module compiled into the host. The descriptor must outlive the manager.
            /// MANIFEST_INVALID, INVALID_NAME or DUPLICATE_NAME on a bad manifest.
            /// </summary>
            [[nodiscard]] core::result<module_id> add_static_module(const static_module_desc &desc);

            /// <summary>
            /// Registers a module from its module.json; the module root is the file's directory.
            /// A manifest that excludes the host platform is registered as SKIPPED.
            /// </summary>
            [[nodiscard]] core::result<module_id> add_manifest(const std::filesystem::path &manifestPath);

            /// <summary>
            /// Registers every immediate subdirectory of 'searchDirectory' that holds a module.json,
            /// in name order, and reports how many were added and which were rejected and why: a bad manifest
            /// keeps no other module out, and a folder discovered a second time reports its modules as
            /// DUPLICATE_NAME. An error only when nothing could be looked at: a directory that is missing or
            /// cannot be listed is MANIFEST_NOT_FOUND.
            /// </summary>
            [[nodiscard]] core::result<discover_report> discover(const std::filesystem::path &searchDirectory);

            /*---------------------------------------------------------------*/
            // Synchronous operations (main thread, outside a frame).

            /// <summary>
            /// Resolves every registered module and loads them in order, continuing past failures.
            /// Returns the first error.
            /// </summary>
            [[nodiscard]] core::result<void> load_all();

            /// <summary>
            /// Loads the module and the transitive closure of its dependencies in order, stopping
            /// at the first failure (earlier successes stay loaded).
            /// </summary>
            [[nodiscard]] core::result<void> load(module_id id);

            /// <summary>
            /// Unloads a LOADED module without LOADED dependents. Pre-checks (HAS_DEPENDENTS, the
            /// consumers' can_detach) are side-effect free.
            /// </summary>
            [[nodiscard]] core::result<void> unload(module_id id, unload_policy policy);
            [[nodiscard]] core::result<void> unload(module_id id);

            /// <summary>
            /// Reloads the module and its LOADED dependents: detach with snapshots in reverse load
            /// order, close and reopen the binaries (FULL), attach in order and restore. A failing
            /// load leaves that module and the rest UNLOADED with their snapshots kept for the next
            /// successful load. The id stays valid across a reload.
            /// </summary>
            [[nodiscard]] core::result<void> reload(module_id id, reload_scope scope);

            /// <summary>
            /// Unloads every LOADED module in reverse load order without the can_detach pre-check
            /// (consumers detach as under REMOVE_INSTANCES). Called by the destructor.
            /// </summary>
            void unload_all();

            /*---------------------------------------------------------------*/
            // Deferred operations: enqueue now, performed by apply_pending().

            void request_load(module_id id);
            void request_unload(module_id id, unload_policy policy);
            void request_reload(module_id id, reload_scope scope);

            /// <summary>
            /// Performs every request in order. Costs one relaxed atomic load when idle. Requests
            /// for stale ids are dropped with a warning; failures are logged and kept in last_error().
            /// </summary>
            void apply_pending();

            /// <summary>
            /// Number of requests waiting for apply_pending().
            /// </summary>
            [[nodiscard]] usize pending_count() const noexcept;

            /*---------------------------------------------------------------*/
            // Views.

            [[nodiscard]] const module_registry &registry() const noexcept;

            /// <summary>
            /// Mutable registry for consumers recording ownership in attach().
            /// </summary>
            [[nodiscard]] module_registry &registry() noexcept;

            /// <summary>
            /// The manifests that add_manifest() and discover() found and rejected, in the order they were first
            /// found, by absolute path and with the last error: why a plugin that is on disk is not in registry().
            /// Each is in it once. One that is accepted later leaves the list, and so does one whose file is gone when
            /// it is added again. A folder whose module is registered already is not in it, although finding it again
            /// is a DUPLICATE_NAME: that plugin is there. Main thread; valid until the next registration.
            /// </summary>
            [[nodiscard]] std::span<const discover_rejection> rejected_manifests() const noexcept;

            [[nodiscard]] const service_table &services() const noexcept;
            [[nodiscard]] const module_manager_desc &desc() const noexcept;

            /// <summary>
            /// True while at least one module is LOADED.
            /// </summary>
            [[nodiscard]] bool any_loaded() const noexcept;

            /// <summary>
            /// The module whose own code a load is running: from its entry until its onActivated returned, or
            /// until the load was given up. An invalid id at any other time. A host service reads it to tell a
            /// call made by a loading module from any other; the module's state is LOADED during onActivated and
            /// not before. While a module loads another one from its own code this is the inner module, and the
            /// outer one again once that load has ended.
            /// </summary>
            [[nodiscard]] module_id loading() const noexcept;

            /// <summary>
            /// Fails the load of the module loading() names, for a host service that cannot give that module what
            /// it asked for. Told during the entry, the load ends as if the entry had failed with 'reason'
            /// (ENTRY_FAILED; nothing was attached). Told later, up to the end of onActivated, the load had
            /// succeeded, so the module is taken out again as an unload would (its onDeactivating runs, the
            /// consumers detach, its library closes) and ends FAILED with 'reason', never announced by
            /// module_loaded_event. In a reload it is taken out as a reload does it, with a new snapshot: like after
            /// any failed reload, the next successful load restores it. Either way no code of the module runs
            /// afterwards. Several reasons are joined. Asserts and does nothing when no module is loading.
            /// </summary>
            void refuse_loading(std::string_view reason);

            /// <summary>
            /// True when 'address' lies inside the shared library the module 'id' is loaded from. False for a
            /// stale id and for a module without a loaded library (one built into the program included). For a
            /// listener of module_binary_closing_event.
            /// </summary>
            [[nodiscard]] bool binary_contains(module_id id, const void *address) const noexcept;

            /// <summary>
            /// EXPORT_FAILED when a module export_layout would write requires an editor-only module, which stays
            /// out of the export: the game could not load it. An optional dependency is no obstacle. Writes nothing;
            /// a host asks before it starts an export.
            /// </summary>
            [[nodiscard]] core::result<void> check_export() const;

            /// <summary>
            /// Checks the current module set and copies the export inputs while the registry is stable.
            /// </summary>
            [[nodiscard]] core::result<module_export_layout> capture_export_layout() const;

            /// <summary>
            /// Writes &lt;out&gt;/modules/&lt;name&gt;/ (manifest without editorOnly and with an
            /// empty content list, since the host cooks a module's content into the game's pack, the
            /// bin/&lt;platform&gt;-&lt;arch&gt;-&lt;config&gt;/ directory and the managed assemblies) for every
            /// LOADED module that is not an engine module, not editor-only and not static, after check_export().
            /// A module that is not LOADED is left out without a word; the host decides what that means.
            /// The bin directory is copied entry by entry with its subfolders, following links, and leaves
            /// out every file or folder named *.lib, *.exp, *.ilk, *.a, *.pdb or *.dSYM (ASCII case ignored):
            /// dependent libraries and data files ship, link and debug by-products and native symbols do not.
            /// Files already in the output are overwritten. Other files of an earlier export stay, except that
            /// such by-products anywhere under the output bin directory are removed first (links there are not
            /// followed), unless that directory is the module's own bin directory or holds it.
            /// BINARY_NOT_FOUND names the missing configuration; EXPORT_FAILED any create, write, list, resolve,
            /// remove or copy error, an entry that is neither a file nor a folder (a broken link), a link back to a
            /// folder being copied and a missing managed assembly. It is also EXPORT_FAILED, with the module's folder
            /// as it was, when that is where the module would be written. A failure leaves the files copied before
            /// it in place. Paths past Windows' MAX_PATH are read and written in their extended-length form; a manifest
            /// that cannot be written carries the JSON writer's message, which names the path in that form.
            /// </summary>
            [[nodiscard]] core::result<void> export_layout(
              const std::filesystem::path &outputDirectory,
              build_config targetConfig
            ) const;

        private:
            [[nodiscard]] bool check_sync_point(const char *operation) const;
            [[nodiscard]] core::result<module_record *> checked_record(module_id id);
            // Keeps mRejections by what add_manifest() answered for the manifest at this absolute path.
            void remember_rejection(const std::filesystem::path &manifestPath, const core::result<module_id> &added);
            [[nodiscard]] core::result<module_id> register_manifest(
              module_manifest manifest,
              const std::filesystem::path &rootDirectory,
              const static_module_desc *staticDesc
            );
            [[nodiscard]] core::result<void> load_one(module_record &record);
            [[nodiscard]] core::result<void> take_back_refused(
              module_record &record,
              std::string_view reason,
              bool keepSnapshot
            );
            [[nodiscard]] core::result<void> load_resolved(const std::vector<module_id> &order, bool stopAtFailure);
            [[nodiscard]] core::result<void> unload_checked(module_record &record);
            [[nodiscard]] core::result<void> precheck_unload(module_record &record, unload_policy policy);
            void detach_record(module_record &record, bool reloading, reload_context *snapshot);
            void close_binary(module_record &record);
            [[nodiscard]] const module_record *failed_dependency_of(const module_record &record) const noexcept;
            void fail_record(module_record &record, core::error failure);
            void link_dependencies(module_record &record);
            void unlink_dependencies(module_record &record);
            void collect_reload_cascade(module_record &record, std::vector<module_id> &cascade) const;
            [[nodiscard]] core::result<void> reload_full(const std::vector<module_id> &cascade);
            [[nodiscard]] core::result<void> reload_managed(const std::vector<module_id> &cascade);
            void enqueue(pending_operation operation);
            void apply_one(const pending_operation &operation);
    };
}
