#pragma once

#include "conjure/core/file_lock.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

// Windows locks a loaded DLL (docs/design/07_modules.md D9). With module_manager_desc::shadowCopyBinaries the
// manager copies a module binary (and its .pdb / .dSYM when present) below its own instance folder and loads the
// copy, so a rebuild can overwrite the original while the module is loaded:
//
//   <shadowCopyDirectory>/                    the root, shared by every manager on the project
//     p<pid>-<8 hex>/                         one per manager, made at its first shadow copy
//       instance.lock                         empty; held with core::file_lock while the manager lives
//       <module name>/<n>/<binary>[.pdb|.dSYM]
//
// Each manager numbers its copies inside its own folder, so two managers (two editors on one project, or two
// managers in one process) never write to each other's copies. Construction cleans the root: it removes the
// instance folders whose lock it can take (their manager has gone) and the entries an older build left
// (<module>/<n>/), and keeps everything whose liveness it cannot establish. The lock shows a live folder only where
// the file system enforces it across the processes involved; on the mounts conjure/core/file_lock.h names, a
// cleanup on another machine or operating system can remove a live folder. An older build running at the same
// time still empties the whole root at its construction (on Windows it cannot delete a held lock file or a loaded
// library).
//
// The code is std::filesystem throughout; on Windows each path it hands to a file call takes the extended-length
// form from 248 characters on (conjure/core/native_path.h), so a root or binary past MAX_PATH works, and elsewhere
// paths are used as given.

namespace conjure::modules::detail {

    /// <summary>
    /// The lock file inside every instance folder.
    /// </summary>
    inline constexpr std::string_view SHADOW_INSTANCE_LOCK_FILE_NAME = "instance.lock";

    /// <summary>
    /// The cleanup at construction stops deleting after this many root entries (dead instance folders and
    /// entries an older build left); the rest wait for a later construction. Empty instance folders without a
    /// lock file are still removed, and every folder's liveness is still checked.
    /// </summary>
    inline constexpr u32 SHADOW_CLEANUP_MAX_REMOVALS = 8;

    /// <summary>
    /// The cleanup at construction stops deleting once its deletions have taken this many seconds together. The
    /// liveness checks are not counted, so every cleanup with something to delete deletes at least one entry.
    /// Checked between entries, so one large folder can run past it by its own cost.
    /// </summary>
    inline constexpr f64 SHADOW_CLEANUP_MAX_SECONDS = 0.050;

    /// <summary>
    /// How many instance-folder names shadow_cache_instance::create() tries before it gives up.
    /// </summary>
    inline constexpr u32 SHADOW_INSTANCE_CREATE_ATTEMPTS = 8;

    /// <summary>
    /// The process id in a root entry named like an instance folder: 'p', 1 to 10 decimal digits that fit a u32,
    /// '-', then 8 lowercase hexadecimal digits. nullopt for any other name, a module name included (module names
    /// never contain '-').
    /// </summary>
    [[nodiscard]] std::optional<u32> shadow_instance_pid(std::string_view name) noexcept;

    /// <summary>
    /// One manager's private folder below the shadow-copy root and the lock it holds on the folder's
    /// instance.lock. Neither copyable nor movable: it lives behind module_manager's unique_ptr, so no
    /// moved-from object ever runs the teardown.
    /// </summary>
    class shadow_cache_instance {
        private:
            std::filesystem::path mDirectory = {};     // as built from the root, the form messages name
            core::file_lock mLock = {};                // not held on a file system without locks

        public:
            /// <summary>
            /// Takes over a folder create() made and the lock on its instance.lock (a lock that is not held
            /// stands for a file system without locks).
            /// </summary>
            shadow_cache_instance(std::filesystem::path directory, core::file_lock lock);

            /// <summary>
            /// Removes everything in the folder except instance.lock; when all of it went, removes the lock
            /// file while still holding it and then the folder. When an entry stays (a library some code still
            /// has mapped, a debug file a debugger holds) it logs one WARN, releases the lock and leaves the
            /// folder with its lock file. A construction in a later process removes the rest; one in this
            /// process skips the folder, which carries this process's id. Without a held lock (a file system
            /// without locks) the leftover folder keeps its empty lock file, so every cleanup keeps it until it
            /// is deleted by hand.
            /// </summary>
            ~shadow_cache_instance();

            shadow_cache_instance(const shadow_cache_instance &) = delete;
            shadow_cache_instance &operator=(const shadow_cache_instance &) = delete;
            shadow_cache_instance(shadow_cache_instance &&) = delete;
            shadow_cache_instance &operator=(shadow_cache_instance &&) = delete;

        public:
            /// <summary>
            /// Creates 'root' when missing, then a folder p&lt;pid&gt;-&lt;8 hex&gt;/ inside it with a fresh
            /// random suffix, and locks the folder's instance.lock (created empty). A name that exists already, a
            /// lock file another handle holds and a folder a concurrent cleanup removed each make it try a new
            /// name, SHADOW_INSTANCE_CREATE_ATTEMPTS times at most. On a file system without locks (POSIX) the
            /// folder is used without a held lock and one WARN says that other instances cannot see it is alive.
            /// BINARY_COPY_FAILED when 'root' is empty ("module_manager_desc::shadowCopyDirectory is empty"),
            /// when the root or the folder cannot be created or the lock fails otherwise (naming the path and
            /// the operating system's text), and when every attempt was spent.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<shadow_cache_instance>> create(
              const std::filesystem::path &root
            );

            /// <summary>
            /// The instance folder, below the root as it was given to create().
            /// </summary>
            [[nodiscard]] const std::filesystem::path &directory() const noexcept;
    };

    /// <summary>
    /// Copies 'binaryPath' and its debug companions to
    /// &lt;instanceDirectory&gt;/&lt;moduleName&gt;/&lt;copyIndex&gt;/ and returns the copied binary's path.
    /// 'instanceDirectory' is a manager's instance folder (shadow_cache_instance::directory()) and must not be
    /// empty (asserted). BINARY_COPY_FAILED with the OS message otherwise.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> shadow_copy_binary(
      const std::filesystem::path &binaryPath,
      const std::filesystem::path &instanceDirectory,
      std::string_view moduleName,
      u32 copyIndex
    );

    /// <summary>
    /// Cleans the shadow-copy root when a manager is constructed. Removes the instance folders whose lock it can
    /// take (deleting their contents, then the lock file while holding it, then the folder), empty instance
    /// folders without a lock file, and every entry that is not a real folder named like an instance folder
    /// (what a build before per-instance folders left, or anything foreign; a link or junction is removed
    /// itself and never followed). Keeps the folders of this process (another manager here, or a dead folder
    /// whose pid this process reuses), folders whose lock another holder has (one WARN: another running instance
    /// appears to use the root), non-empty folders without a lock file (one WARN naming the first) and folders
    /// whose liveness cannot be read, a lock file that is a link among them (one WARN with the count and the
    /// first reason); a folder a concurrent cleanup removed meanwhile is passed over. Stops deleting dead
    /// instance folders and foreign entries after SHADOW_CLEANUP_MAX_REMOVALS of them or once its deletions took
    /// SHADOW_CLEANUP_MAX_SECONDS, whichever comes first (empty lockless folders are still removed and every
    /// liveness check still runs), and reports how many it left for later in one INFO line. A dead folder
    /// whose contents cannot all be removed keeps its lock file, released, for a later cleanup, with one WARN;
    /// a foreign entry that cannot be removed is skipped with a WARN. An empty path and a missing directory are
    /// fine.
    /// </summary>
    void clean_shadow_copy_cache(const std::filesystem::path &cacheDirectory);

    /// <summary>
    /// Best-effort removal of one shadow copy directory after its library was closed.
    /// </summary>
    void remove_shadow_copy(const std::filesystem::path &copiedBinaryPath) noexcept;
}
