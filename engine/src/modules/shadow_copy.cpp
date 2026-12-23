#include "modules/shadow_copy.h"

#include "conjure/modules/module_error.h"
#include "modules/log_category.h"
#include "modules/long_path.h"

#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/process.h"
#include "conjure/core/uuid.h"

#include <charconv>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;

namespace {
    /// <summary>
    /// Copies a file or a directory tree if the source exists; a missing source is not an error.
    /// </summary>
    result<void> copy_companion(const std::filesystem::path &source, const std::filesystem::path &destination) {
        std::error_code failure = {};
        if (!std::filesystem::exists(modules::detail::extend_path(source), failure)) {
            return {};
        }
        // A .dSYM bundle is a tree: the copy builds paths below both ends, so both take the long form.
        const std::filesystem::copy_options options =
          std::filesystem::copy_options::overwrite_existing | std::filesystem::copy_options::recursive;
        std::filesystem::copy(
          modules::detail::always_extended_path(source),
          modules::detail::always_extended_path(destination),
          options,
          failure
        );
        if (failure) {
            return core::make_error(
              module_error::BINARY_COPY_FAILED,
              "cannot copy '{}' to '{}': {}",
              source.generic_string(),
              destination.generic_string(),
              core::system_error_message(failure)
            );
        }
        return {};
    }

    // A root entry's name as UTF-8. The narrow string() would fail on Windows for a name the code page cannot
    // spell, and such a name is simply not an instance name.
    std::string utf8_name(const std::filesystem::path &path) {
        const std::u8string text = path.filename().u8string();
        return std::string(reinterpret_cast<const char *>(text.data()), text.size());
    }

    bool is_decimal_digit(char character) noexcept {
        return character >= '0' && character <= '9';
    }

    bool is_lowercase_hex_digit(char character) noexcept {
        return is_decimal_digit(character) || (character >= 'a' && character <= 'f');
    }

    // What removing an instance folder's contents left behind.
    struct content_removal {
        bool complete = true;
        std::filesystem::path firstKept = {};       // below the folder as the caller names it
        std::string firstError = {};
    };

    // Removes every entry of 'directory' except its lock file. 'directory' is opened in the long form; the
    // entry that stays is reported below 'classicDirectory'. A listing that fails counts as an entry that stays.
    content_removal remove_contents_except_lock(
      const std::filesystem::path &directory,
      const std::filesystem::path &classicDirectory
    ) {
        content_removal removal = {};
        std::error_code failure = {};
        const std::filesystem::path lockName = modules::detail::SHADOW_INSTANCE_LOCK_FILE_NAME;
        std::filesystem::directory_iterator iterator(modules::detail::always_extended_path(directory), failure);
        for (const std::filesystem::directory_iterator end = {}; !failure && iterator != end;
             iterator.increment(failure)) {
            const std::filesystem::directory_entry &entry = *iterator;
            if (entry.path().filename() == lockName) {
                continue;
            }
            std::error_code removeFailure = {};
            std::filesystem::remove_all(entry.path(), removeFailure);
            if (removeFailure && removal.complete) {
                removal.complete = false;
                removal.firstKept = classicDirectory / entry.path().filename();
                removal.firstError = core::system_error_message(removeFailure);
            }
        }
        if (failure && removal.complete) {
            removal.complete = false;
            removal.firstKept = classicDirectory;
            removal.firstError = std::format("cannot list the folder: {}", core::system_error_message(failure));
        }
        return removal;
    }

    // Ends the removal of an instance folder whose contents remove_contents_except_lock() handled. When all of it
    // went, the lock file goes while still held (or, without a held lock, as a plain file), then the folder. When
    // an entry stayed, the lock is released and the lock file stays, so the next cleanup takes the folder for dead
    // and retries.
    void finish_instance_removal(
      const std::filesystem::path &directory,
      const std::filesystem::path &classicDirectory,
      file_lock &lock,
      const content_removal &removal
    ) {
        if (!removal.complete) {
            CONJURE_LOG_WARN(
              LOG_MODULES,
              "module cache: cannot remove '{}' ({}); the folder '{}' stays for a later start",
              removal.firstKept.generic_string(),
              removal.firstError,
              classicDirectory.generic_string()
            );
            lock.release();
            return;
        }

        std::error_code ignored = {};
        if (lock.held()) {
            // A failure leaves the lock file, released; the folder then reads as dead to the next cleanup.
            static_cast<void>(lock.release_and_remove());
        } else {
            std::filesystem::remove(
              modules::detail::extend_path(directory / modules::detail::SHADOW_INSTANCE_LOCK_FILE_NAME),
              ignored
            );
        }
        // Not recursive: whatever appeared since the listing stays. Windows may still show a lock file whose
        // deletion is pending for a moment, which keeps the folder until a later cleanup.
        std::filesystem::remove(modules::detail::extend_path(directory), ignored);
    }

    // The tallies of one cleanup scan, reported once at its end.
    struct cleanup_scan {
        u32 removed = 0;                            // dead instance folders and older-build entries deleted
        u32 leftover = 0;                           // deletable entries kept because of the cap
        bool anyInUse = false;
        std::filesystem::path firstLockless = {};
        u32 unknownCount = 0;
        std::filesystem::path firstUnknown = {};
        std::string firstUnknownError = {};
    };

    // Records a folder whose liveness the scan cannot read; the folder is kept.
    void note_unknown(cleanup_scan &scan, const std::filesystem::path &classicPath, std::string reason) {
        if (scan.unknownCount == 0) {
            scan.firstUnknown = classicPath;
            scan.firstUnknownError = std::move(reason);
        }
        ++scan.unknownCount;
    }

    void report_scan(const std::filesystem::path &cacheDirectory, const cleanup_scan &scan) {
        if (scan.anyInUse) {
            CONJURE_LOG_WARN(
              LOG_MODULES,
              "module cache: another running instance appears to use '{}'",
              cacheDirectory.generic_string()
            );
        }
        if (!scan.firstLockless.empty()) {
            CONJURE_LOG_WARN(
              LOG_MODULES,
              "module cache: '{}' has no lock file; delete it once no editor runs on this project",
              scan.firstLockless.generic_string()
            );
        }
        if (scan.unknownCount > 0) {
            CONJURE_LOG_WARN(
              LOG_MODULES,
              "module cache: kept {} folder(s) whose instance may still run, first '{}': {}",
              scan.unknownCount,
              scan.firstUnknown.generic_string(),
              scan.firstUnknownError
            );
        }
        if (scan.leftover > 0) {
            CONJURE_LOG_INFO(
              LOG_MODULES,
              "module cache: {} leftover folder(s) kept for a later start in '{}'",
              scan.leftover,
              cacheDirectory.generic_string()
            );
        }
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Instance folders

std::optional<u32> conjure::modules::detail::shadow_instance_pid(std::string_view name) noexcept {
    constexpr usize SUFFIX_LENGTH = 8;
    constexpr usize MAX_PID_DIGITS = 10;
    if (name.empty() || name.front() != 'p') {
        return std::nullopt;
    }
    const usize dash = name.find('-');
    if (dash == std::string_view::npos) {
        return std::nullopt;
    }

    const std::string_view digits = name.substr(1, dash - 1);
    const std::string_view suffix = name.substr(dash + 1);
    if (digits.empty() || digits.size() > MAX_PID_DIGITS || suffix.size() != SUFFIX_LENGTH) {
        return std::nullopt;
    }
    for (const char character : digits) {
        if (!is_decimal_digit(character)) {
            return std::nullopt;
        }
    }
    for (const char character : suffix) {
        if (!is_lowercase_hex_digit(character)) {
            return std::nullopt;
        }
    }

    // Ten digits may exceed a u32: such a name is not one this code makes.
    u32 pid = 0;
    const char *digitsEnd = digits.data() + digits.size();
    const std::from_chars_result parsed = std::from_chars(digits.data(), digitsEnd, pid);
    if (parsed.ec != std::errc() || parsed.ptr != digitsEnd) {
        return std::nullopt;
    }
    return pid;
}

modules::detail::shadow_cache_instance::shadow_cache_instance(std::filesystem::path directory, file_lock lock) :
    mDirectory(std::move(directory)),
    mLock(std::move(lock)) {}

modules::detail::shadow_cache_instance::~shadow_cache_instance() {
    const content_removal removal = remove_contents_except_lock(mDirectory, mDirectory);
    finish_instance_removal(mDirectory, mDirectory, mLock, removal);
}

result<std::unique_ptr<modules::detail::shadow_cache_instance>> modules::detail::shadow_cache_instance::create(
  const std::filesystem::path &root
) {
    if (root.empty()) {
        return core::make_error(
          module_error::BINARY_COPY_FAILED,
          "module_manager_desc::shadowCopyDirectory is empty"
        );
    }

    std::error_code failure = {};
    std::filesystem::create_directories(extend_path(root), failure);
    if (failure) {
        return core::make_error(
          module_error::BINARY_COPY_FAILED,
          "cannot create the shadow copy directory '{}': {}",
          root.generic_string(),
          core::system_error_message(failure)
        );
    }

    const u32 processId = current_process_id();
    for (u32 attempt = 0; attempt < SHADOW_INSTANCE_CREATE_ATTEMPTS; ++attempt) {
        // The first 8 hexadecimal digits of a version 4 uuid are all random bits.
        const u32 suffix = static_cast<u32>(uuid::generate().high() >> 32);
        const std::filesystem::path directory = root / std::format("p{}-{:08x}", processId, suffix);
        const bool created = std::filesystem::create_directory(extend_path(directory), failure);
        if (failure) {
            return core::make_error(
              module_error::BINARY_COPY_FAILED,
              "cannot create the shadow copy instance folder '{}': {}",
              directory.generic_string(),
              core::system_error_message(failure)
            );
        }
        if (!created) {
            continue;
        }

        const std::filesystem::path lockPath = directory / SHADOW_INSTANCE_LOCK_FILE_NAME;
        result<file_lock> lock = file_lock::try_acquire(extend_path(lockPath), file_lock_open::CREATE);
        if (lock.has_value()) {
            if (lock->held()) {
                return std::make_unique<shadow_cache_instance>(directory, std::move(lock).value());
            }

            // Only a foreign handle holds a lock file nobody has used yet (a scanner, on Windows). The folder
            // stays with its lock file, which a later cleanup removes as dead.
            continue;
        }

        const error_code reason = lock.get_error().generic_code();
        if (reason == error_code::NOT_FOUND) {
            // A cleanup removed the folder while it was still empty.
            continue;
        }
        if (reason == error_code::UNSUPPORTED) {
            // The folder is still private, so copies never collide; only liveness cannot be shown. The empty lock
            // file stays (try_acquire never removes one), so cleanups read the folder as unknown and keep it.
            CONJURE_LOG_WARN(
              LOG_MODULES,
              "module cache on a file system without file locks ('{}'): other editors cannot tell this instance is "
              "alive, and leftover folders are kept",
              directory.generic_string()
            );
            return std::make_unique<shadow_cache_instance>(directory, file_lock());
        }
        return core::make_error(
          module_error::BINARY_COPY_FAILED,
          "cannot lock the shadow copy instance folder '{}': {}",
          directory.generic_string(),
          lock.get_error().message()
        );
    }

    return core::make_error(
      module_error::BINARY_COPY_FAILED,
      "cannot create a shadow copy instance folder below '{}' after {} attempts",
      root.generic_string(),
      SHADOW_INSTANCE_CREATE_ATTEMPTS
    );
}

const std::filesystem::path &modules::detail::shadow_cache_instance::directory() const noexcept {
    return mDirectory;
}

/*===========================================================================*/
/*===========================================================================*/
// Copies and cleanup

result<std::filesystem::path> conjure::modules::detail::shadow_copy_binary(
  const std::filesystem::path &binaryPath,
  const std::filesystem::path &instanceDirectory,
  std::string_view moduleName,
  u32 copyIndex
) {
    // shadow_cache_instance::create() reports an empty root; an instance folder is never empty.
    CONJURE_ASSERT(!instanceDirectory.empty(), "shadow_copy_binary: no instance folder");

    const std::filesystem::path targetDirectory =
      instanceDirectory / std::string(moduleName) / std::to_string(copyIndex);
    std::error_code failure = {};
    std::filesystem::create_directories(modules::detail::extend_path(targetDirectory), failure);
    if (failure) {
        return core::make_error(
          module_error::BINARY_COPY_FAILED,
          "cannot create shadow copy directory '{}': {}",
          targetDirectory.generic_string(),
          core::system_error_message(failure)
        );
    }

    const std::filesystem::path target = targetDirectory / binaryPath.filename();
    std::filesystem::copy_file(
      modules::detail::extend_path(binaryPath),
      modules::detail::extend_path(target),
      std::filesystem::copy_options::overwrite_existing,
      failure
    );
    if (failure) {
        return core::make_error(
          module_error::BINARY_COPY_FAILED,
          "cannot copy '{}' to '{}': {}",
          binaryPath.generic_string(),
          target.generic_string(),
          core::system_error_message(failure)
        );
    }

    // Debug companions: <stem>.pdb next to a DLL, <name>.dSYM next to a dylib.
    std::filesystem::path pdb = binaryPath;
    pdb.replace_extension(".pdb");
    CONJURE_TRY(copy_companion(pdb, targetDirectory / pdb.filename()));

    const std::filesystem::path dsym = binaryPath.string() + ".dSYM";
    CONJURE_TRY(copy_companion(dsym, targetDirectory / dsym.filename()));

    return target;
}

void conjure::modules::detail::clean_shadow_copy_cache(const std::filesystem::path &cacheDirectory) {
    if (cacheDirectory.empty()) {
        return;
    }
    std::error_code failure = {};
    if (!std::filesystem::is_directory(modules::detail::extend_path(cacheDirectory), failure)) {
        return;
    }

    const u32 ownProcessId = current_process_id();
    cleanup_scan scan = {};

    // Only the deletions count toward the time cap: the liveness checks are not capped (skipping them would only
    // defer the work), and so they cannot use up the budget before the first deletion, which every scan with
    // something to delete therefore makes.
    u64 deletionTicks = 0;

    // The non-throwing increment: engine code never throws, and a listing that fails halfway ends in the warning
    // below. The entries come in the long form and are handled as they come; messages name them below the cache
    // directory as it was given.
    std::filesystem::directory_iterator iterator(modules::detail::always_extended_path(cacheDirectory), failure);
    for (const std::filesystem::directory_iterator end = {}; !failure && iterator != end; iterator.increment(failure)) {
        const std::filesystem::directory_entry &entry = *iterator;
        const std::filesystem::path classicPath = cacheDirectory / entry.path().filename();
        const bool capReached = scan.removed >= SHADOW_CLEANUP_MAX_REMOVALS ||
          ticks_to_seconds(deletionTicks) >= SHADOW_CLEANUP_MAX_SECONDS;

        // Only a real folder can be an instance, judged by the entry itself and never by what it points to: a
        // symbolic link, or on Windows a junction (which is_directory() follows and is_symlink() does not
        // report), named like one is removed as a link, and its target is never entered.
        std::error_code typeFailure = {};
        const bool isFolder = entry.symlink_status(typeFailure).type() == std::filesystem::file_type::directory;
        const std::optional<u32> pid = isFolder ? shadow_instance_pid(utf8_name(entry.path())) : std::nullopt;

        if (!pid.has_value()) {
            // What a build before per-instance folders left (<module>/<n>/), or anything else foreign.
            if (capReached) {
                ++scan.leftover;
                continue;
            }
            ++scan.removed;
            const u64 deletionStart = ticks_now();
            std::error_code removeFailure = {};
            std::filesystem::remove_all(entry.path(), removeFailure);
            deletionTicks += ticks_now() - deletionStart;
            if (removeFailure) {
                CONJURE_LOG_WARN(
                  LOG_MODULES,
                  "shadow copy cache: cannot remove '{}' ({}); a loaded module may still hold it",
                  classicPath.generic_string(),
                  core::system_error_message(removeFailure)
                );
            }
            continue;
        }

        // Another manager of this process, or a dead folder whose pid this process reuses (a later process cleans
        // it). This also keeps NFS, which emulates flock with process-scoped locks, from handing this process
        // the lock of its own live folder.
        if (*pid == ownProcessId) {
            continue;
        }

        // A lock file that is a link (or a junction, a device...) is never opened: the Windows open would follow
        // it, and removing a dead folder's lock file would then delete the link's target. A folder of that name
        // goes to try_acquire, which refuses it without entering it. A missing file or one whose type cannot be
        // read is left to try_acquire's own answer.
        const std::filesystem::path lockPath = entry.path() / SHADOW_INSTANCE_LOCK_FILE_NAME;
        std::error_code lockTypeFailure = {};
        const std::filesystem::file_type lockType = std::filesystem::symlink_status(lockPath, lockTypeFailure).type();
        const bool lockIsForeignType = lockType != std::filesystem::file_type::regular &&
          lockType != std::filesystem::file_type::directory && lockType != std::filesystem::file_type::not_found &&
          lockType != std::filesystem::file_type::none;
        if (lockIsForeignType) {
            note_unknown(
              scan,
              classicPath,
              std::format("its {} is not a regular file", SHADOW_INSTANCE_LOCK_FILE_NAME)
            );
            continue;
        }

        result<file_lock> lock = file_lock::try_acquire(lockPath, file_lock_open::EXISTING);
        if (!lock.has_value()) {
            if (lock.get_error().generic_code() != error_code::NOT_FOUND) {
                // Liveness unknown (a file system without locks, refused access, a lock file pending deletion).
                note_unknown(scan, classicPath, lock.get_error().message());
                continue;
            }

            std::error_code emptyFailure = {};
            const bool empty = std::filesystem::is_empty(entry.path(), emptyFailure);
            if (emptyFailure) {
                // A concurrent cleanup removed the whole folder after it was listed: nothing is left to judge.
                std::error_code existsFailure = {};
                if (!std::filesystem::exists(entry.path(), existsFailure) && !existsFailure) {
                    continue;
                }
                note_unknown(
                  scan,
                  classicPath,
                  std::format("cannot list the folder: {}", core::system_error_message(emptyFailure))
                );
                continue;
            }
            if (empty) {
                // An owner between making its folder and locking it, or the remains of a finished removal.
                std::error_code ignored = {};
                std::filesystem::remove(entry.path(), ignored);
                continue;
            }

            // This code never leaves a folder with contents and no lock file; only an external deletion or an
            // older build does, so the copies in it may be live.
            if (scan.firstLockless.empty()) {
                scan.firstLockless = classicPath;
            }
            continue;
        }

        if (!lock->held()) {
            scan.anyInUse = true;
            continue;
        }

        // Dead: its manager has gone. The lock is released when 'lock' goes out of scope.
        if (capReached) {
            ++scan.leftover;
            continue;
        }
        ++scan.removed;
        const u64 deletionStart = ticks_now();
        const content_removal removal = remove_contents_except_lock(entry.path(), classicPath);
        finish_instance_removal(entry.path(), classicPath, *lock, removal);
        deletionTicks += ticks_now() - deletionStart;
    }

    report_scan(cacheDirectory, scan);
    if (failure) {
        CONJURE_LOG_WARN(
          LOG_MODULES,
          "shadow copy cache: cannot list '{}': {}",
          cacheDirectory.generic_string(),
          core::system_error_message(failure)
        );
    }
}

void conjure::modules::detail::remove_shadow_copy(const std::filesystem::path &copiedBinaryPath) noexcept {
    if (copiedBinaryPath.empty()) {
        return;
    }
    std::error_code ignored = {};
    std::filesystem::remove_all(modules::detail::always_extended_path(copiedBinaryPath.parent_path()), ignored);
}
