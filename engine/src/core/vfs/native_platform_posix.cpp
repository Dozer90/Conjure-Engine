#include "core/vfs/native_platform.h"

#include "core/vfs/vfs_internal.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <format>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::core::vfs;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {
    int to_descriptor(const internal::read_handle &handle) noexcept {
        return static_cast<int>(handle.value());
    }

    error io_failure(std::string_view operation, std::string_view displayPath, int errorNumber) {
        const std::error_code code(errorNumber, std::generic_category());
        return make_error(error_code::IO_FAILURE, std::format("{} '{}': {}", operation, displayPath, code.message()));
    }

    struct mount_site {
        int directory = AT_FDCWD;
        const char *name = ".";
        dev_t device = 0;
    };

    // Use a pair of mount ids when available. Device numbers alone can distinguish subvolumes of a single mount.
    result<void> check_mount(mount_site source, mount_site target, std::string_view display) {
        internal::mount_info entry = {.device = static_cast<u64>(source.device)};
        internal::mount_info owner = {.device = static_cast<u64>(target.device)};
#if CONJURE_PLATFORM_LINUX && (defined(STATX_MNT_ID) || defined(STATX_ATTR_MOUNT_ROOT))
        const auto inspect = [&](mount_site site, int flags, internal::mount_info &info) -> result<void> {
            struct statx status = {};
            unsigned int mask = STATX_BASIC_STATS;
    #if defined(STATX_MNT_ID)
            mask |= STATX_MNT_ID;
    #endif
            if (::statx(site.directory, site.name, flags, mask, &status) != 0) {
                const int code = errno;
                if (code == ENOSYS || code == EINVAL || code == ENOTSUP) {
                    return result<void>::success();
                }
                return io_failure("inspect mount of", display, code);
            }
    #if defined(STATX_MNT_ID)
            info.known = (status.stx_mask & STATX_MNT_ID) != 0;
            info.id = status.stx_mnt_id;
    #endif
    #if defined(STATX_ATTR_MOUNT_ROOT)
            info.root = (status.stx_attributes_mask & status.stx_attributes & STATX_ATTR_MOUNT_ROOT) != 0;
    #endif
            return result<void>::success();
        };
        CONJURE_TRY(inspect(source, AT_SYMLINK_NOFOLLOW, entry));
        CONJURE_TRY(inspect(target, 0, owner));
#endif
        if (internal::mount_boundary(entry, owner)) {
            return make_error(
              error_code::IO_FAILURE,
              std::format("A drive is mounted at '{}'. This step can't cross it.", display)
            );
        }
        return result<void>::success();
    }

    // rename(2) that fails with EEXIST instead of replacing 'target'. ENOSYS where the system has none.
    int rename_to_free(const std::filesystem::path &source, const std::filesystem::path &target) noexcept {
#if defined(RENAME_NOREPLACE)
        return ::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE);
#elif defined(RENAME_EXCL)
        return ::renamex_np(source.c_str(), target.c_str(), RENAME_EXCL);
#else
        static_cast<void>(source);
        static_cast<void>(target);
        errno = ENOSYS;
        return -1;
#endif
    }

    // Writes all of 'data' at the descriptor's file position. Returns the errno value, 0 when every
    // byte was taken.
    int write_all(int descriptor, std::span<const std::byte> data) noexcept {
        // write takes a size_t but may legally transfer less than asked; the loop also keeps every
        // call within the range SSIZE_MAX so the return value stays representable.
        constexpr usize MAX_CHUNK = static_cast<usize>(std::numeric_limits<ssize_t>::max());
        usize total = 0;
        while (total < data.size()) {
            const usize chunk = std::min(data.size() - total, MAX_CHUNK);
            const ssize_t written = ::write(descriptor, data.data() + total, chunk);
            if (written < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return errno;
            }
            if (written == 0) {
                // A regular file takes at least one byte or fails; a call that claims success without
                // progress would otherwise spin here for ever.
                return EIO;
            }
            total += static_cast<usize>(written);
        }
        return 0;
    }

    // Pushes the file behind the descriptor to its storage device with fsync, on every POSIX platform
    // (decision C11 of 10_core.md). Returns the errno value, 0 on success.
    int flush_to_device(int descriptor) noexcept {
        int outcome = -1;
        do {
            outcome = ::fsync(descriptor);
        } while (outcome != 0 && errno == EINTR);
        return outcome == 0 ? 0 : errno;
    }

    // What a flush that ended with 'platformError' (0: it succeeded) is to the caller.
    result<void> flush_result(int platformError, std::string_view displayPath) {
        if (platformError == 0) {
            internal::note_flushed_file();
            return result<void>::success();
        }
        if (internal::flush_is_unsupported(static_cast<u32>(platformError))) {
            internal::note_unflushable_volume(displayPath);
            return result<void>::success();
        }
        return io_failure("flush", displayPath, platformError);
    }

    // Read and write for the owner, nothing for the group or for others.
    constexpr mode_t OWNER_ONLY_MODE = S_IRUSR | S_IWUSR;

    // Every permission bit of the group and of others.
    constexpr mode_t GROUP_AND_OTHERS_MODE = S_IRWXG | S_IRWXO;
    // A file whose mode has none of these is read-only to everyone, root included (replace_file, #214).
    constexpr mode_t ANY_WRITE_MODE = S_IWUSR | S_IWGRP | S_IWOTH;

    // True for a regular file of the effective user that carries no permission bit for its group or for
    // others.
    bool is_owner_only(const struct stat &info) noexcept {
        const bool regular = S_ISREG(info.st_mode);
        const bool closedToOthers = (info.st_mode & GROUP_AND_OTHERS_MODE) == 0;
        return regular && closedToOthers && info.st_uid == ::geteuid();
    }

    // Closes and removes a file create_private_file made and cannot keep.
    void discard_new_file(int descriptor, const std::filesystem::path &path) noexcept {
        ::close(descriptor);
        ::unlink(path.c_str());
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Reading

result<internal::read_handle> internal::open_read_handle(
  const std::filesystem::path &path,
  std::string_view displayPath
) {
    int descriptor = -1;
    do {
        descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    } while (descriptor < 0 && errno == EINTR);
    if (descriptor < 0) {
        // The file may have been removed between the caller's stat and this open; that is still
        // "missing", not an operating system refusal.
        const int errorNumber = errno;
        if (errorNumber == ENOENT || errorNumber == ENOTDIR) {
            return not_found(displayPath);
        }
        return io_failure("open", displayPath, errorNumber);
    }
    return read_handle(static_cast<std::intptr_t>(descriptor));
}

result<u64> internal::read_handle_size(const read_handle &handle, std::string_view displayPath) {
    struct stat info = {};
    if (::fstat(to_descriptor(handle), &info) != 0) {
        return io_failure("determine the size of", displayPath, errno);
    }
    if (info.st_size < 0) {
        return u64{0};
    }
    return static_cast<u64>(info.st_size);
}

result<usize> internal::read_at(
  const read_handle &handle,
  u64 offset,
  std::span<std::byte> out,
  std::string_view displayPath
) {
    // pread takes a size_t but may legally transfer less than asked; the loop also keeps every
    // call within the range SSIZE_MAX so the return value stays representable.
    constexpr usize MAX_CHUNK = static_cast<usize>(std::numeric_limits<ssize_t>::max());
    usize total = 0;
    while (total < out.size()) {
        const usize chunk = std::min(out.size() - total, MAX_CHUNK);
        const off_t position = static_cast<off_t>(offset + total);
        const ssize_t read = ::pread(to_descriptor(handle), out.data() + total, chunk, position);
        if (read < 0) {
            if (errno == EINTR) {
                continue;
            }
            return io_failure("read", displayPath, errno);
        }
        if (read == 0) {
            break;
        }
        total += static_cast<usize>(read);
    }
    return total;
}

internal::refused_lookup internal::classify_refused_lookup(
  const std::filesystem::path &,
  const std::error_code &
) noexcept {
    return refused_lookup::REFUSED;
}

void internal::close_read_handle(std::intptr_t value) noexcept {
    ::close(static_cast<int>(value));
}


/*===========================================================================*/
/*===========================================================================*/
// Writing

result<void> internal::write_file_flushed(
  const std::filesystem::path &path,
  std::span<const std::byte> data,
  std::string_view displayPath
) {
    // 0666 less the process umask: the permissions std::ofstream gives a new file.
    constexpr mode_t NEW_FILE_MODE = 0666;
    int descriptor = -1;
    do {
        descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, NEW_FILE_MODE);
    } while (descriptor < 0 && errno == EINTR);
    if (descriptor < 0) {
        return io_failure("open for writing", displayPath, errno);
    }

    const int writeError = write_all(descriptor, data);
    if (writeError != 0) {
        ::close(descriptor);
        return io_failure("write", displayPath, writeError);
    }

    // The write above only reached the page cache; the flush returns once the device holds the file.
    const int flushError = flush_to_device(descriptor);
    ::close(descriptor);
    return flush_result(flushError, displayPath);
}

result<void> internal::flush_file(const std::filesystem::path &path, std::string_view displayPath) {
    int descriptor = -1;
    do {
        descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    } while (descriptor < 0 && errno == EINTR);
    if (descriptor < 0) {
        return errno == ENOENT ? not_found(displayPath) : io_failure("flush", displayPath, errno);
    }
    const int flushError = flush_to_device(descriptor);
    ::close(descriptor);
    return flush_result(flushError, displayPath);
}

bool internal::flush_is_unsupported(u32 platformError) noexcept {
    // What fsync answers for a file system that has no synchronisation at all. Everything else, EIO
    // and ENOSPC included, is a flush that was attempted and failed.
    return platformError == static_cast<u32>(EINVAL) || platformError == static_cast<u32>(ENOTSUP);
}


/*===========================================================================*/
/*===========================================================================*/
// Private files

result<void> internal::create_private_file(
  const std::filesystem::path &path,
  std::span<const std::byte> data,
  std::string_view displayPath
) {
    // O_EXCL refuses an entry that already exists, a symbolic link included, so the file is always a new
    // one that was never readable by anyone else.
    int descriptor = -1;
    do {
        descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, OWNER_ONLY_MODE);
    } while (descriptor < 0 && errno == EINTR);
    if (descriptor < 0) {
        return io_failure("create", displayPath, errno);
    }

    // The mode given to open already left out everyone but the owner, and a umask can only take more away;
    // fchmod gives the owner back what a strict umask removed. A file system that ignores both (FAT, a
    // mount with fixed permissions) is caught by the check that follows.
    const int modeError = ::fchmod(descriptor, OWNER_ONLY_MODE) == 0 ? 0 : errno;
    struct stat info = {};
    if (::fstat(descriptor, &info) != 0) {
        const int statError = errno;
        discard_new_file(descriptor, path);
        return io_failure("inspect", displayPath, statError);
    }
    if (!is_owner_only(info)) {
        discard_new_file(descriptor, path);
        const std::string reason = modeError != 0
          ? std::error_code(modeError, std::generic_category()).message()
          : std::string("the file system does not keep owner-only permissions");
        return make_error(
          error_code::UNSUPPORTED,
          std::format("'{}' cannot be restricted to its owner: {}", displayPath, reason)
        );
    }

    const int writeError = write_all(descriptor, data);
    if (writeError != 0) {
        discard_new_file(descriptor, path);
        return io_failure("write", displayPath, writeError);
    }
    if (::close(descriptor) != 0) {
        // The descriptor is gone either way; a deferred write error (a full disk, a lost network mount)
        // surfaces here, and the file may be short.
        const int closeError = errno;
        ::unlink(path.c_str());
        return io_failure("write", displayPath, closeError);
    }
    return result<void>::success();
}

result<bool> internal::is_private_file(const std::filesystem::path &path, std::string_view displayPath) {
    struct stat info = {};
    if (::lstat(path.c_str(), &info) != 0) {
        const int errorNumber = errno;
        if (errorNumber == ENOENT || errorNumber == ENOTDIR) {
            return not_found(displayPath);
        }
        return io_failure("inspect", displayPath, errorNumber);
    }
    return is_owner_only(info);
}

result<native_file_identity> internal::identify_file(
  const std::filesystem::path &path,
  std::string_view displayPath,
  bool directory
) {
    struct stat info = {};
    if (::stat(path.c_str(), &info) != 0) {
        const int errorNumber = errno;
        if (errorNumber == ENOENT || errorNumber == ENOTDIR) {
            return not_found(displayPath);
        }
        return io_failure("inspect", displayPath, errorNumber);
    }
    if (directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode)) {
        const auto kind = directory ? "directory" : "regular file";
        return make_error(error_code::IO_FAILURE, std::format("'{}' is no {}", displayPath, kind));
    }
#if CONJURE_PLATFORM_MACOS
    const struct timespec written = info.st_mtimespec;
    const struct timespec changed = info.st_ctimespec;
#else
    const struct timespec written = info.st_mtim;
    const struct timespec changed = info.st_ctim;
#endif
    const auto nanoseconds = [](const struct timespec &time) {
        constexpr u64 NANOSECONDS_PER_SECOND = 1'000'000'000;
        return static_cast<u64>(time.tv_sec) * NANOSECONDS_PER_SECOND + static_cast<u64>(time.tv_nsec);
    };
    native_file_identity identity = {};
    identity.volume = static_cast<u64>(info.st_dev);
    identity.file[0] = static_cast<u64>(info.st_ino);
    identity.size = static_cast<u64>(info.st_size);
    identity.writeTime = nanoseconds(written);
    identity.changeTime = nanoseconds(changed);
    return identity;
}

result<bool> internal::is_file_in_use(const std::filesystem::path &path, std::string_view displayPath) {
    // rename(2) and unlink(2) work on names: a file that is open or running keeps its contents without one.
    struct stat info = {};
    if (::lstat(path.c_str(), &info) != 0) {
        const int errorNumber = errno;
        if (errorNumber == ENOENT || errorNumber == ENOTDIR) {
            return not_found(displayPath);
        }
        return io_failure("inspect", displayPath, errorNumber);
    }
    return false;
}

result<void> internal::move_entry(
  const std::filesystem::path &source,
  const std::filesystem::path &target,
  std::string_view displayPath,
  move_policy policy
) {
    if (policy == move_policy::CHECK_VOLUME) {
        struct stat entry = {};
        struct stat parent = {};
        if (::lstat(source.c_str(), &entry) != 0) {
            return io_failure("inspect", displayPath, errno);
        }
        if (::stat(target.c_str(), &parent) != 0) {
            const int errorNumber = errno;
            return io_failure("inspect", path_to_utf8(target), errorNumber);
        }
        return check_mount(
          {AT_FDCWD, source.c_str(), entry.st_dev}, {AT_FDCWD, target.c_str(), parent.st_dev}, displayPath
        );
    }
    int moved = rename_to_free(source, target);
    if (moved != 0 && (errno == EINVAL || errno == ENOSYS || errno == ENOTSUP)) {
        const int unsupported = errno;
        struct stat entry = {};
        const bool known = ::lstat(source.c_str(), &entry) == 0;
        const bool directory = known && S_ISDIR(entry.st_mode);
        if (known && S_ISLNK(entry.st_mode) && policy == move_policy::EXCLUSIVE) {
            return make_error(error_code::UNSUPPORTED, "This drive cannot move links safely");
        }
        if (may_rename_after_check(policy, directory)) {
            // NFS and older kernels: check again just before rename. A real directory cannot replace a
            // file or nonempty directory. A private store target may still race an outside writer.
            if (::lstat(target.c_str(), &entry) == 0) {
                errno = EEXIST;
            } else if (errno == ENOENT) {
                moved = ::rename(source.c_str(), target.c_str());
            }
        } else {
            errno = unsupported;
        }
    }
    if (moved != 0) {
        const int errorNumber = errno;
        if (errorNumber == EEXIST) {
            return make_error(
              error_code::ALREADY_EXISTS,
              std::format("'{}' is already there", path_to_utf8(target))
            );
        }
        if (errorNumber == ENOENT || errorNumber == ENOTDIR) {
            return not_found(displayPath);
        }
        return io_failure("move", displayPath, errorNumber);
    }
    return result<void>::success();
}


namespace {
    constexpr int DIRECTORY_FLAGS = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;

    // Check the directory we actually opened, not a second lookup of the name used to open it.
    result<void> check_open_directory(int parent, int child, const std::filesystem::path &path) {
        struct stat owner = {};
        struct stat entry = {};
        if (::fstat(parent, &owner) != 0 || ::fstat(child, &entry) != 0) {
            const int code = errno;
            return io_failure("inspect", internal::path_to_utf8(path), code);
        }
        return check_mount({child, ".", entry.st_dev}, {parent, ".", owner.st_dev}, internal::path_to_utf8(path));
    }

    result<void> remove_at(int parent, const std::filesystem::path &path, bool tree) {
        const auto name = path.filename();
        const auto failed = [&path](int code) {
            return io_failure("remove", internal::path_to_utf8(path), code);
        };
        struct stat entry = {};
        if (::fstatat(parent, name.c_str(), &entry, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) {
                return result<void>::success();
            }
            return failed(errno);
        }
        const bool folder = S_ISDIR(entry.st_mode);
        if (tree && folder) {
            struct stat owner = {};
            if (::fstat(parent, &owner) != 0) {
                return failed(errno);
            }
            CONJURE_TRY(check_mount(
              {parent, name.c_str(), entry.st_dev}, {parent, ".", owner.st_dev}, internal::path_to_utf8(path)
            ));
            // Undo may have kept a read-only directory. Never change the mode through a link.
            if ((entry.st_mode & S_IRWXU) != S_IRWXU) {
                const auto mode = static_cast<mode_t>(entry.st_mode | S_IRWXU);
                // A refusal shows in the open below.
                [[maybe_unused]] const int changed = ::fchmodat(parent, name.c_str(), mode, AT_SYMLINK_NOFOLLOW);
            }
            const int child = ::openat(parent, name.c_str(), DIRECTORY_FLAGS);
            if (child < 0) {
                return failed(errno);
            }
            const auto checked = check_open_directory(parent, child, path);
            if (!checked.has_value()) {
                ::close(child);
                return checked.get_error();
            }
            DIR *const stream = ::fdopendir(child);
            if (stream == nullptr) {
                const int code = errno;
                ::close(child);
                return failed(code);
            }
            // Enumerate first. Removing names as readdir advances can skip a later entry.
            std::vector<std::filesystem::path> names = {};
            errno = 0;
            while (const auto *next = ::readdir(stream)) {
                const std::string_view leaf(next->d_name);
                if (leaf != "." && leaf != "..") {
                    names.emplace_back(leaf);
                }
                errno = 0;
            }
            const int readError = errno;
            if (readError != 0) {
                ::closedir(stream);
                return failed(readError);
            }
            for (const auto &leaf : names) {
                const auto removed = remove_at(dirfd(stream), path / leaf, true);
                if (!removed.has_value()) {
                    ::closedir(stream);
                    return removed.get_error();
                }
            }
            ::closedir(stream);
        }
        if (::unlinkat(parent, name.c_str(), folder ? AT_REMOVEDIR : 0) != 0 && errno != ENOENT) {
            return failed(errno);
        }
        return result<void>::success();
    }
}

result<void> internal::remove_kept_entry(
  const std::filesystem::path &root,
  const std::filesystem::path &relative,
  bool tree
) {
    // Only the caller's trusted root may itself be a link.
    int parent = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent < 0) {
        const int code = errno;
        return io_failure("open", path_to_utf8(root), code);
    }
    bool missing = false;
    const auto descend = [&](const auto &, const auto &path) -> result<bool> {
        const int next = ::openat(parent, path.filename().c_str(), DIRECTORY_FLAGS);
        if (next < 0) {
            const int code = errno;
            if (code == ENOENT) {
                missing = true;
                return false;
            }
            return io_failure("open", path_to_utf8(path), code);
        }
        const auto checked = check_open_directory(parent, next, path);
        if (!checked.has_value()) {
            ::close(next);
            return checked.get_error();
        }
        ::close(parent);
        parent = next;
        return true;
    };
    const auto walked = walk_entry_parents(root, relative, descend);
    if (!walked.has_value() || missing) {
        ::close(parent);
        if (!walked.has_value()) {
            return walked.get_error();
        }
        return result<void>::success();
    }
    auto removed = remove_at(parent, root / relative, tree);
    ::close(parent);
    return removed;
}


/*===========================================================================*/
/*===========================================================================*/
// Replacing

result<void> internal::replace_file(const std::filesystem::path &source, const std::filesystem::path &target) {
    // rename(2) asks only for a writable folder, so a read-only file would be replaced silently; it is refused
    // here as Windows refuses it (#214). The mode bits decide, not access(2): root passes every access check.
    struct stat info = {};
    if (::lstat(target.c_str(), &info) == 0 && S_ISREG(info.st_mode)
        && (info.st_mode & ANY_WRITE_MODE) == 0) {
        return make_error(
          error_code::IO_FAILURE,
          std::format("replace '{}' with '{}': the file is read-only", path_to_utf8(target), path_to_utf8(source))
        );
    }
    // POSIX rename(2) replaces an existing destination file atomically.
    std::error_code code = {};
    std::filesystem::rename(source, target, code);
    if (code) {
        return make_error(
          error_code::IO_FAILURE,
          std::format("replace '{}' with '{}': {}", path_to_utf8(target), path_to_utf8(source), code.message())
        );
    }
    return result<void>::success();
}

bool internal::rename_falls_back_to_move(u32) noexcept {
    // rename(2) is the only route here; there is nothing to fall back to.
    return false;
}
