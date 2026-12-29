#include "conjure/core/vfs/native_file_system.h"

#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/path_utils.h"
#include "core/vfs/native_platform.h"
#include "core/vfs/vfs_internal.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <fstream>
#include <ostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::core::vfs;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {
    using internal::not_found;

    error is_a_directory(std::string_view path) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' is a directory", path));
    }

    error read_only_error() {
        return make_error(error_code::PERMISSION_DENIED, "the file system is read-only");
    }

    std::filesystem::path strip_trailing_separator(std::filesystem::path path) {
        std::filesystem::path normalized = path.lexically_normal();
        if (normalized.has_filename() || normalized == normalized.root_path()) {
            return normalized;
        }
        // "a/b/" normalises to "a/b/" (an empty filename); drop that so operator/ never doubles up.
        return normalized.parent_path();
    }

    result<file_stat> stat_native(const std::filesystem::path &nativePath, std::string_view displayPath) {
        // status() reports the not-found family through the file type (whether or not it also
        // leaves a code behind, which differs between standard libraries); any other code means the
        // operating system refused to look (permissions, I/O error) or, on Windows, that the entry
        // was in the middle of being deleted (see internal::classify_refused_lookup).
        std::error_code code = {};
        std::filesystem::file_status status = {};
        for (int attempt = 1;; ++attempt) {
            code.clear();
            status = std::filesystem::status(nativePath, code);
            if (status.type() == std::filesystem::file_type::not_found) {
                return not_found(displayPath);
            }
            if (!code) {
                break;
            }
            const internal::refused_lookup refusal = internal::classify_refused_lookup(nativePath, code);
            if (refusal == internal::refused_lookup::DELETING) {
                return not_found(displayPath);
            }
            if (refusal == internal::refused_lookup::REFUSED || attempt == internal::REFUSED_LOOKUP_ATTEMPTS) {
                return internal::io_error("stat", displayPath, code);
            }
        }
        if (!std::filesystem::exists(status)) {
            return not_found(displayPath);
        }

        file_stat info = {};
        info.isDirectory = std::filesystem::is_directory(status);
        info.isRegular = std::filesystem::is_regular_file(status);
        if (info.isRegular) {
            const std::uintmax_t size = std::filesystem::file_size(nativePath, code);
            if (!code) {
                info.size = static_cast<u64>(size);
            }
        }
        code.clear();
        const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(nativePath, code);
        if (!code) {
            info.writeTimeNanoseconds = internal::file_time_to_nanoseconds(writeTime);
        }
        return info;
    }

    file_stat stat_entry(const std::filesystem::directory_entry &entry) {
        file_stat info = {};
        std::error_code code = {};
        info.isDirectory = entry.is_directory(code);
        code.clear();
        info.isRegular = entry.is_regular_file(code);
        if (info.isRegular) {
            code.clear();
            const std::uintmax_t size = entry.file_size(code);
            if (!code) {
                info.size = static_cast<u64>(size);
            }
        }
        code.clear();
        const std::filesystem::file_time_type writeTime = entry.last_write_time(code);
        if (!code) {
            info.writeTimeNanoseconds = internal::file_time_to_nanoseconds(writeTime);
        }
        return info;
    }

    // Makes sure the directory that will hold 'nativePath' exists, creating every missing level.
    result<void> ensure_parent_directory(const std::filesystem::path &nativePath, std::string_view displayPath) {
        std::error_code code = {};
        const std::filesystem::path parent = nativePath.parent_path();
        const std::filesystem::file_status parentStatus = std::filesystem::status(parent, code);
        if (std::filesystem::is_directory(parentStatus)) {
            return result<void>::success();
        }
        if (std::filesystem::exists(parentStatus)) {
            return make_error(
              error_code::IO_FAILURE,
              std::format("write '{}': a parent is not a directory", displayPath)
            );
        }

        code.clear();
        std::filesystem::create_directories(parent, code);
        if (code) {
            return internal::io_error("create the parent directories of", displayPath, code);
        }
        return result<void>::success();
    }

    bool directory_is_empty(const std::filesystem::path &nativePath) {
        std::error_code code = {};
        const std::filesystem::directory_iterator iterator(nativePath, code);
        return !code && iterator == std::filesystem::directory_iterator();
    }

    /// <summary>
    /// A regular file opened for reading through the platform layer. Reads are positional, so
    /// several threads may call read_at at once, and the handle shares deletion: the file can be
    /// replaced or removed while it is open.
    /// </summary>
    class native_file final : public file {
        private:
            internal::read_handle mHandle = {};
            u64 mSize = 0;
            std::string mDisplayPath = {};

        public:
            native_file(internal::read_handle handle, u64 size, std::string displayPath) :
                mHandle(std::move(handle)),
                mSize(size),
                mDisplayPath(std::move(displayPath)) {}

            ~native_file() override {}

        public:
            [[nodiscard]] result<usize> read_at(u64 offset, std::span<std::byte> out) override {
                if (offset > mSize) {
                    return make_error(
                      error_code::OUT_OF_RANGE,
                      std::format("offset {} is past the end of '{}' ({} bytes)", offset, mDisplayPath, mSize)
                    );
                }

                const u64 available = mSize - offset;
                const usize toRead = static_cast<usize>(std::min<u64>(available, out.size()));
                if (toRead == 0) {
                    return usize{0};
                }
                return internal::read_at(mHandle, offset, out.first(toRead), mDisplayPath);
            }

            [[nodiscard]] u64 size() const noexcept override {
                return mSize;
            }
    };
}

result<void> internal::replace_native_file_durably(
  const std::filesystem::path &nativePath,
  std::span<const std::byte> data,
  std::string_view displayPath
) {
    const std::string temporaryName = std::format(
      "{}.tmp-{}",
      internal::path_to_utf8(nativePath.filename()),
      uuid::generate().to_string()
    );
    // The destination came in the form its own length needs, but the temporary is 41 characters longer: a
    // target just under the classic Windows limit has a temporary beyond it, which the standard library cannot
    // open without the extended-length form (performance round: the integration tests' scratch path in a build
    // directory four characters longer failed every meta write with "open for writing failed" while the shorter
    // tree passed).
    const std::filesystem::path temporary =
      native_path(nativePath.parent_path() / internal::path_from_utf8(temporaryName));

    // Validate the destination before the temporary is created so a rejected call leaves
    // nothing behind.
    std::error_code ignored = {};
    const std::filesystem::file_status targetStatus = std::filesystem::status(nativePath, ignored);
    if (std::filesystem::is_directory(targetStatus)) {
        return is_a_directory(displayPath);
    }

    CONJURE_TRY(ensure_parent_directory(nativePath, displayPath));

    // The temporary is on its device before it takes the target's place: after a crash or a power cut
    // the path holds the old contents or the new ones, never a file the rename made visible while its
    // data was still in a cache (code sweep F243). The directory entry itself is not flushed: losing the
    // rename leaves the old file, which is one of the two allowed outcomes.
    const result<void> written = internal::write_file_flushed(temporary, data, displayPath);
    if (!written.has_value()) {
        std::filesystem::remove(temporary, ignored);
        return written.get_error();
    }

    const result<void> replaced = internal::replace_file(temporary, nativePath);
    if (!replaced.has_value()) {
        ignored.clear();
        std::filesystem::remove(temporary, ignored);
        if (ignored) {
            CONJURE_LOG_WARN(
              LOG_CORE,
              "vfs: could not remove temporary file '{}'",
              internal::path_to_utf8(display_path(temporary))
            );
        }
    }
    return replaced;
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

native_file_system::native_file_system(std::filesystem::path rootPath, bool readOnly) :
    mRoot(strip_trailing_separator(std::move(rootPath))),
    mReadOnly(readOnly) {}

native_file_system::~native_file_system() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

result<std::filesystem::path> native_file_system::to_native(std::string_view path) const {
    return resolve(path);
}

result<std::vector<std::byte>> native_file_system::read_file(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve(path));
    CONJURE_TRY_ASSIGN(const file_stat info, stat_native(nativePath, path));
    if (info.isDirectory) {
        return is_a_directory(path);
    }

    CONJURE_TRY_ASSIGN(const internal::read_handle handle, internal::open_read_handle(nativePath, path));

    // Size whatever the file holds now rather than trusting the stat: it may have changed since.
    CONJURE_TRY_ASSIGN(const u64 size, internal::read_handle_size(handle, path));
    std::vector<std::byte> bytes(static_cast<usize>(size));
    if (bytes.empty()) {
        return bytes;
    }

    // A file truncated between the two calls yields fewer bytes; the vector shrinks to match.
    CONJURE_TRY_ASSIGN(const usize read, internal::read_at(handle, 0, bytes, path));
    bytes.resize(read);
    return bytes;
}

result<void> native_file_system::write_file(std::string_view path, std::span<const std::byte> data) {
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve_writable(path));
    return write_bytes(nativePath, path, data, data.size(), {});
}

result<void> native_file_system::write_file_in_pieces(
  std::string_view path,
  std::span<const std::byte> data,
  usize limit,
  const std::function<bool(usize)> &progress
) {
    if (limit == 0) {
        return make_error(error_code::INVALID_ARGUMENT, "a write needs a positive piece size");
    }
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve_writable(path));
    return write_bytes(nativePath, path, data, limit, progress);
}

result<void> native_file_system::write_file_atomic(std::string_view path, std::span<const std::byte> data) {
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve_writable(path));
    // resolve_writable returned the path in the form its own length needs; the temporary gets its own.
    return internal::replace_native_file_durably(nativePath, data, path);
}

result<file_stat> native_file_system::stat(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve(path));
    return stat_native(nativePath, path);
}

result<void> native_file_system::enumerate(
  std::string_view directory,
  enumerate_flags flags,
  const enumerate_callback &callback
) {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(directory));
    const std::filesystem::path nativePath = native_path_of(relative);
    CONJURE_TRY_ASSIGN(const file_stat info, stat_native(nativePath, directory));
    if (!info.isDirectory) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' is not a directory", directory));
    }

    // The walk appends components below a root that may be short enough for the classic form while an
    // entry deep down is not: rooted in the extended form, one deeply nested asset cannot abort the scan.
    const std::filesystem::path walkRoot = native_walk_root(nativePath);

    // Directory iteration order is unspecified, so entries are collected and sorted: every
    // caller sees the same order on every platform.
    std::vector<std::pair<std::string, file_stat>> entries = {};
    const auto collect = [&entries, &relative, &walkRoot, flags](const std::filesystem::directory_entry &entry) {
        const file_stat entryStat = stat_entry(entry);
        if (!internal::passes_kind_filter(flags, entryStat.isDirectory)) {
            return;
        }
        const std::string tail = internal::path_to_utf8(entry.path().lexically_relative(walkRoot));
        entries.emplace_back(path_utils::join(relative, tail), entryStat);
    };

    std::error_code code = {};
    constexpr std::filesystem::directory_options OPTIONS = std::filesystem::directory_options::skip_permission_denied;
    if (has_flag(flags, enumerate_flags::RECURSIVE)) {
        std::filesystem::recursive_directory_iterator iterator(walkRoot, OPTIONS, code);
        for (; !code && iterator != std::filesystem::recursive_directory_iterator(); iterator.increment(code)) {
            collect(*iterator);
        }
    } else {
        std::filesystem::directory_iterator iterator(walkRoot, OPTIONS, code);
        for (; !code && iterator != std::filesystem::directory_iterator(); iterator.increment(code)) {
            collect(*iterator);
        }
    }
    if (code) {
        return internal::io_error("enumerate", directory, code);
    }

    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
        return left.first < right.first;
    });
    for (const auto &[entryPath, entryStat] : entries) {
        callback(entryPath, entryStat);
    }
    return result<void>::success();
}

result<void> native_file_system::rename(std::string_view from, std::string_view to) {
    CONJURE_TRY_ASSIGN(const std::string fromRelative, internal::resolve_backend_path(from));
    CONJURE_TRY_ASSIGN(const std::string toRelative, internal::resolve_backend_path(to));
    if (mReadOnly) {
        return read_only_error();
    }
    if (fromRelative.empty() || toRelative.empty()) {
        return make_error(error_code::INVALID_ARGUMENT, "the root of a file system cannot be renamed");
    }
    // Only the destination is a name this call creates; the source may be any name that exists.
    CONJURE_TRY(internal::validate_new_path(toRelative, to));

    const std::filesystem::path source = native_path_of(fromRelative);
    const std::filesystem::path destination = native_path_of(toRelative);
    CONJURE_TRY_ASSIGN(const file_stat sourceStat, stat_native(source, from));
    if (fromRelative == toRelative) {
        return result<void>::success();
    }
    if (sourceStat.isDirectory && internal::is_same_or_below(toRelative, fromRelative)) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("cannot move '{}' into itself", from));
    }

    std::error_code code = {};
    const std::filesystem::file_status destinationStatus = std::filesystem::status(destination, code);
    code.clear();
    if (std::filesystem::exists(destinationStatus) && std::filesystem::equivalent(source, destination, code)) {
        // The same entry under another spelling, which on a case-insensitive volume is a rename that
        // changes only the case: the plain rename does exactly that for files and directories alike.
        code.clear();
        std::filesystem::rename(source, destination, code);
        if (code) {
            return internal::io_error("rename", from, code);
        }
        return result<void>::success();
    }
    if (std::filesystem::is_directory(destinationStatus)) {
        return make_error(error_code::ALREADY_EXISTS, std::format("a directory exists at '{}'", to));
    }
    code.clear();
    if (!std::filesystem::is_directory(std::filesystem::status(destination.parent_path(), code))) {
        return make_error(error_code::NOT_FOUND, std::format("the parent of '{}' does not exist", to));
    }

    if (std::filesystem::exists(destinationStatus)) {
        // std::filesystem::rename replaces files on POSIX but not reliably on every Windows
        // configuration; the platform helper does on both.
        if (sourceStat.isDirectory) {
            return make_error(error_code::ALREADY_EXISTS, std::format("a file exists at '{}'", to));
        }
        return internal::replace_file(source, destination);
    }

    code.clear();
    std::filesystem::rename(source, destination, code);
    if (code) {
        return internal::io_error("rename", from, code);
    }
    return result<void>::success();
}

result<void> native_file_system::remove(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(path));
    if (mReadOnly) {
        return read_only_error();
    }
    if (relative.empty()) {
        return make_error(error_code::INVALID_ARGUMENT, "the root of a file system cannot be removed");
    }

    const std::filesystem::path nativePath = native_path_of(relative);
    CONJURE_TRY_ASSIGN(const file_stat info, stat_native(nativePath, path));
    if (info.isDirectory && !directory_is_empty(nativePath)) {
        return make_error(error_code::INVALID_STATE, std::format("directory '{}' is not empty", path));
    }

    std::error_code code = {};
    std::filesystem::remove(nativePath, code);
    if (code) {
        return internal::io_error("remove", path, code);
    }
    return result<void>::success();
}

result<void> native_file_system::remove_all(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(path));
    if (mReadOnly) {
        return read_only_error();
    }
    if (relative.empty()) {
        return make_error(error_code::INVALID_ARGUMENT, "the root of a file system cannot be removed");
    }

    const std::filesystem::path nativePath = native_path_of(relative);
    CONJURE_TRY(stat_native(nativePath, path));

    // remove_all walks the tree like enumerate does, so it starts from the extended form for the same reason.
    std::error_code code = {};
    std::filesystem::remove_all(native_walk_root(nativePath), code);
    if (code) {
        return internal::io_error("remove_all", path, code);
    }
    return result<void>::success();
}

result<void> native_file_system::create_directories(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(path));
    if (mReadOnly) {
        return read_only_error();
    }
    CONJURE_TRY(internal::validate_new_path(relative, path));

    const std::filesystem::path nativePath = native_path_of(relative);
    std::error_code code = {};
    const std::filesystem::file_status status = std::filesystem::status(nativePath, code);
    if (std::filesystem::is_directory(status)) {
        return result<void>::success();
    }
    if (std::filesystem::exists(status)) {
        return make_error(error_code::ALREADY_EXISTS, std::format("a file exists at '{}'", path));
    }

    code.clear();
    std::filesystem::create_directories(nativePath, code);
    if (code) {
        return internal::io_error("create directories", path, code);
    }
    return result<void>::success();
}

result<std::unique_ptr<file>> native_file_system::open_read(std::string_view path) {
    CONJURE_TRY_ASSIGN(const std::filesystem::path nativePath, resolve(path));
    CONJURE_TRY_ASSIGN(const file_stat info, stat_native(nativePath, path));
    if (info.isDirectory) {
        return is_a_directory(path);
    }

    CONJURE_TRY_ASSIGN(internal::read_handle handle, internal::open_read_handle(nativePath, path));
    CONJURE_TRY_ASSIGN(const u64 size, internal::read_handle_size(handle, path));
    std::unique_ptr<file> opened = std::make_unique<native_file>(std::move(handle), size, std::string(path));
    return opened;
}

bool native_file_system::is_read_only() const noexcept {
    return mReadOnly;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

std::filesystem::path native_file_system::native_path_of(std::string_view relative) const {
    if (relative.empty()) {
        return native_path(mRoot);
    }
    if (!internal::validate_new_path(relative, relative).has_value()) {
        // An entry that carries a name no call here may create (made on another platform or by another
        // program) is still read, moved and removed (decision C12). In the classic form Win32 drops a
        // trailing dot or space, so "report." would address its neighbour "report", and before Windows 11
        // it takes a device name in any directory for the device; only the extended-length form is taken
        // literally. The root is extended on its own and the relative part appended afterwards, because
        // making the whole path absolute goes through that same rewriting. Elsewhere both steps return
        // what they are given.
        std::filesystem::path literal =
          native_walk_root(mRoot) / internal::path_from_utf8(relative);
        literal.make_preferred();
        return literal;
    }
    // A project in a deep directory (or a cache under a test's temporary root) can pass the classic
    // Windows path limit; the extended form keeps every call below working (wave 4 integration).
    return native_path(mRoot / internal::path_from_utf8(relative));
}

result<std::filesystem::path> native_file_system::resolve(std::string_view path) const {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(path));
    return native_path_of(relative);
}

result<std::filesystem::path> native_file_system::resolve_writable(std::string_view path) const {
    CONJURE_TRY_ASSIGN(const std::string relative, internal::resolve_backend_path(path));
    if (mReadOnly) {
        return read_only_error();
    }
    if (relative.empty()) {
        return is_a_directory(path);
    }
    // Both callers are about to create the entry (write_file, write_file_atomic).
    CONJURE_TRY(internal::validate_new_path(relative, path));
    return native_path_of(relative);
}

result<void> native_file_system::write_bytes(
  const std::filesystem::path &nativePath,
  std::string_view displayPath,
  std::span<const std::byte> data,
  usize limit,
  const std::function<bool(usize)> &progress
) const {
    // The display path is the caller's VFS path: the native one may carry the extended-length prefix on
    // Windows, whose root name differs from mRoot's, so lexically_relative would yield nothing (review 4).
    std::error_code code = {};
    const std::filesystem::file_status status = std::filesystem::status(nativePath, code);
    if (std::filesystem::is_directory(status)) {
        return is_a_directory(displayPath);
    }

    CONJURE_TRY(ensure_parent_directory(nativePath, displayPath));

    std::ofstream stream(nativePath, std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        return make_error(error_code::IO_FAILURE, std::format("open '{}' for writing failed", displayPath));
    }
    for (usize offset = 0; offset < data.size();) {
        const usize count = std::min(limit, data.size() - offset);
        stream.write(reinterpret_cast<const char *>(data.data() + offset), static_cast<std::streamsize>(count));
        if (!stream) {
            break;
        }
        offset += count;
        if (progress && !progress(offset)) {
            return make_error(error_code::CANCELLED, std::format("stopped writing '{}'", displayPath));
        }
    }
    stream.close();
    if (stream.fail()) {
        return make_error(error_code::IO_FAILURE, std::format("write '{}' failed", displayPath));
    }
    return result<void>::success();
}


/*===========================================================================*/
/*===========================================================================*/
// On-disk files

namespace {
    // The CRT may collapse a device or network failure to EACCES. Prefer the original system code.
    // An operation can fail without setting either number, so neither may come from an earlier call.
    void clear_copy_error() {
#if CONJURE_PLATFORM_WINDOWS
        (void) _set_doserrno(0);
#endif
        errno = 0;
    }

    [[nodiscard]] std::error_code copy_error() {
        const int reason = errno;
#if CONJURE_PLATFORM_WINDOWS
        unsigned long deviceError = 0;
        if (_get_doserrno(&deviceError) == 0 && deviceError != 0) {
            return std::error_code(static_cast<int>(deviceError), std::system_category());
        }
#endif
        return reason ? std::error_code(reason, std::generic_category()) : std::make_error_code(std::errc::io_error);
    }
}

status internal::write_copy_piece(
  std::ostream &output, std::span<const std::byte> data, std::string_view destination, bool last
) {
    clear_copy_error();
    output.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (last && output) {
        clear_copy_error();
        output.flush();
    }
    if (!output) {
        return io_error("cannot write", destination, copy_error());
    }
    return status::success();
}

status internal::close_copy(std::ofstream &stream, std::string_view destination) {
    clear_copy_error();
    stream.close();
    if (stream.fail()) {
        return io_error("cannot finish writing", destination, copy_error());
    }
    return status::success();
}

result<void> conjure::core::vfs::copy_native_file_in_pieces(
  const std::filesystem::path &source,
  const std::filesystem::path &destination,
  const std::function<bool(u64, u64)> &progress
) {
    constexpr u64 PIECE = 1024 * 1024;
    const auto from = native_path(source);
    const auto to = native_path(destination);
    const auto name = internal::path_to_utf8(source);
    std::error_code code = {};
    const auto info = std::filesystem::status(from, code);
    if (code) {
        return internal::io_error("read", name, code);
    }
    if (!std::filesystem::is_regular_file(info)) {
        return make_error(error_code::IO_FAILURE, std::format("'{}' is not a regular file", name));
    }
    const u64 total = std::filesystem::file_size(from, code);
    if (code) {
        return internal::io_error("measure", name, code);
    }
    const auto tell = [&](u64 done) -> status {
        if (progress && !progress(done, total)) {
            return make_error(error_code::CANCELLED, std::format("stopped copying '{}'", name));
        }
        return status::success();
    };
    CONJURE_TRY(tell(0));
    if (total <= PIECE) {
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, code);
        if (code) {
            return internal::io_error("copy", name, code);
        }
        return tell(total);
    }
    const auto target = internal::path_to_utf8(destination);
    const auto existing = std::filesystem::symlink_status(to, code);
    if (existing.type() != std::filesystem::file_type::not_found &&
      (!std::filesystem::is_regular_file(existing) || std::filesystem::equivalent(from, to, code) || code)) {
        return make_error(error_code::IO_FAILURE, std::format("cannot copy '{}' to '{}'", name, target));
    }
    CONJURE_TRY_ASSIGN(auto input, internal::open_read_handle(from, name));
    std::ofstream stream = {};
    clear_copy_error();
    stream.open(to, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return internal::io_error("cannot open", target, copy_error());
    }
    std::vector<std::byte> buffer(PIECE);
    for (u64 done = 0; done < total;) {
        const auto count = static_cast<usize>(std::min(PIECE, total - done));
        CONJURE_TRY_ASSIGN(const auto read, internal::read_at(input, done, std::span(buffer).first(count), name));
        if (read != count) {
            return make_error(error_code::IO_FAILURE, std::format("short read from '{}'", name));
        }
        CONJURE_TRY(internal::write_copy_piece(stream, std::span(buffer).first(count), target, count == total - done));
        done += count;
        CONJURE_TRY(tell(done));
    }
    CONJURE_TRY(internal::close_copy(stream, target));
    std::filesystem::permissions(to, info.permissions(), code);
    if (code) {
        return internal::io_error("set permissions on", target, code);
    }
    return status::success();
}

result<void> conjure::core::vfs::write_native_file_atomic(
  const std::filesystem::path &path,
  std::span<const std::byte> data
) {
    const std::string displayPath = internal::path_to_utf8(path);
    if (!path.has_filename()) {
        // An empty path, or one that ends in a separator: there is no name to give the file, and the
        // temporary would be created in whatever directory the remainder happens to mean.
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' does not name a file", displayPath));
    }

    // A bare file name ("save.json") is written in the working directory. Its parent would be empty, which
    // the parent check below hands to status() and create_directories(); libstdc++ answers both with EINVAL.
    const std::filesystem::path located = path.has_parent_path() ? path : std::filesystem::path(".") / path;
    // No std::filesystem::absolute here: a path already in the extended-length form (\\?\) must reach
    // native_path as it is, which keeps that literal form and only normalises it.
    return internal::replace_native_file_durably(native_path(located), data, displayPath);
}

namespace {
    // What list_native_directory reports for an entry whose own status (symlink_status) is 'status'.
    native_entry_kind native_entry_kind_of(const std::filesystem::file_status &status) noexcept {
        const std::filesystem::file_type type = status.type();
        if (type == std::filesystem::file_type::regular) {
            return native_entry_kind::REGULAR_FILE;
        }
        if (type == std::filesystem::file_type::directory) {
            return native_entry_kind::DIRECTORY;
        }
        if (type == std::filesystem::file_type::symlink) {
            return native_entry_kind::LINK;
        }
#if CONJURE_STDLIB_MSVC
        // Microsoft's library gives a junction, the folder link any Windows account can make, a type of its own.
        if (type == std::filesystem::file_type::junction) {
            return native_entry_kind::LINK;
        }
#endif
        return native_entry_kind::OTHER;
    }

    // True when looking an entry up failed with 'code' because nothing is there. The library also says "not found" for
    // a share that does not answer (ERROR_BAD_NETPATH), which says nothing about the entry.
    bool says_nothing_there(const std::error_code &code) noexcept {
#if CONJURE_PLATFORM_WINDOWS
        constexpr int NO_FILE = 2;      // ERROR_FILE_NOT_FOUND
        constexpr int NO_FOLDER = 3;    // ERROR_PATH_NOT_FOUND
#else
        constexpr int NO_FILE = ENOENT;
        constexpr int NO_FOLDER = ENOTDIR;
#endif
        return !code || code.value() == NO_FILE || code.value() == NO_FOLDER;
    }
}

result<native_entry_kind> conjure::core::vfs::native_kind_of(const std::filesystem::path &path) {
    std::error_code code = {};
    const std::filesystem::file_status status =
      std::filesystem::symlink_status(native_path(path), code);
    if (status.type() == std::filesystem::file_type::not_found && says_nothing_there(code)) {
        return not_found(internal::path_to_utf8(path));
    }
    if (status.type() == std::filesystem::file_type::not_found || status.type() == std::filesystem::file_type::none) {
        return internal::io_error("inspect", internal::path_to_utf8(path), code);
    }
    return native_entry_kind_of(status);
}

result<void> conjure::core::vfs::create_native_directory(const std::filesystem::path &path) {
    std::error_code code = {};
    if (std::filesystem::create_directory(native_path(path), code)) {
        return result<void>::success();
    }
    const std::string displayPath = internal::path_to_utf8(path);
    // A folder that is there already is no error to the library, any other entry is one.
    if (!code || native_kind_of(path).has_value()) {
        return make_error(error_code::ALREADY_EXISTS, std::format("'{}' is already there", displayPath));
    }
    return internal::io_error("create the directory", displayPath, code);
}

result<std::vector<native_entry>> conjure::core::vfs::list_native_directory(const std::filesystem::path &directory) {
    const std::string displayPath = internal::path_to_utf8(directory);
    std::vector<native_entry> entries = {};
    std::error_code code = {};
    // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
    std::filesystem::directory_iterator walker(native_path(directory), code);
    const std::filesystem::directory_iterator end = {};
    while (!code && walker != end) {
        // An entry whose own status cannot be read stays OTHER; removing it reports why.
        std::error_code ignored = {};
        const std::filesystem::file_status status = walker->symlink_status(ignored);
        entries.push_back({.path = directory / walker->path().filename(), .kind = native_entry_kind_of(status)});
        walker.increment(code);
    }
    if (code == std::errc::no_such_file_or_directory) {
        return not_found(displayPath);
    }
    if (code) {
        return internal::io_error("list", displayPath, code);
    }
    return entries;
}

result<void> conjure::core::vfs::remove_native_entry(const std::filesystem::path &path, read_only_files readOnly) {
    const std::string displayPath = internal::path_to_utf8(path);
    const std::filesystem::path name = path.filename();
    if (name.empty() || name == std::filesystem::path(".") || name == std::filesystem::path("..")) {
        // No entry is named: an empty path, one that ends in a separator ("folder/" would mean the folder), or a
        // last "." or ".." (which Windows resolves by the spelling and POSIX through the folders on disk).
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' does not name an entry", displayPath));
    }
    const std::filesystem::path nativePath = native_path(path);
    std::error_code code = {};
    // The entry's own status: a link is never followed, so only a real folder is walked into.
    const std::filesystem::file_status status = std::filesystem::symlink_status(nativePath, code);
    if (status.type() == std::filesystem::file_type::not_found) {
        return result<void>::success();
    }
    if (code) {
        return internal::io_error("remove", displayPath, code);
    }
    if (status.type() == std::filesystem::file_type::directory) {
        // POSIX removes a name from a folder only with every right of its owner on the folder.
        const std::filesystem::perms owner = std::filesystem::perms::owner_all;
        const bool isLocked = CONJURE_PLATFORM_WINDOWS == 0 && (status.permissions() & owner) != owner;
        if (isLocked && readOnly == read_only_files::REMOVE) {
            // A refusal shows below, with the entry that could not be removed.
            std::error_code ignored = {};
            std::filesystem::permissions(nativePath, owner, std::filesystem::perm_options::add, ignored);
        }
        CONJURE_TRY_ASSIGN(const std::vector<native_entry> children, list_native_directory(path));
        for (const native_entry &child : children) {
            CONJURE_TRY(remove_native_entry(child.path, readOnly));
        }
    }
    // std::filesystem::remove deletes a link itself (a junction on Windows included), never what it names.
    code.clear();
    std::filesystem::remove(nativePath, code);
    // Links and junctions are left out: permissions() would change what they name.
    const bool isPlain = status.type() == std::filesystem::file_type::regular
      || status.type() == std::filesystem::file_type::directory;
    if (code && CONJURE_PLATFORM_WINDOWS != 0 && readOnly == read_only_files::REMOVE && isPlain) {
        std::error_code cleared = {};
        std::filesystem::permissions(
          nativePath,
          std::filesystem::perms::owner_write,
          std::filesystem::perm_options::add,
          cleared
        );
        if (!cleared) {
            code.clear();
            std::filesystem::remove(nativePath, code);
        }
    }
    if (code) {
        return internal::io_error("remove", displayPath, code);
    }
    return result<void>::success();
}

result<void> conjure::core::vfs::move_native_entry(
  const std::filesystem::path &from,
  const std::filesystem::path &to
) {
    const std::string targetText = internal::path_to_utf8(to);
    const result<native_entry_kind> present = native_kind_of(to);
    if (present.has_value()) {
        return make_error(error_code::ALREADY_EXISTS, std::format("'{}' is already there", targetText));
    }
    if (present.get_error().generic_code() != error_code::NOT_FOUND) {
        return present.get_error();
    }
    const std::filesystem::path target = native_path(to);
    if (target.has_parent_path()) {
        std::error_code code = {};
        std::filesystem::create_directories(target.parent_path(), code);
        if (code) {
            return internal::io_error("create the parent directories of", targetText, code);
        }
    }
    return internal::move_entry(native_path(from), target, internal::path_to_utf8(from));
}

namespace {
    // Walk only real folders below a trusted root. Check the entire spelling first, including
    // any tail whose folders do not exist yet. Leave the last component to the operation.
    result<std::filesystem::path> entry_parent_below(
      const std::filesystem::path &root,
      const std::filesystem::path &relative,
      bool allowMissing
    ) {
        const auto invalid = [](const std::filesystem::path &path) {
            return make_error(
              error_code::INVALID_ARGUMENT,
              std::format("'{}' must name an entry without going through a link", internal::path_to_utf8(path))
            );
        };
        if (root.empty() || relative.has_root_path() || !relative.has_filename()) {
            return invalid(relative);
        }
        for (const auto &part : relative) {
            if (part == "." || part == ".." || part.has_root_path()) {
                return invalid(relative);
            }
        }
        const auto inspect = [&](const auto &parent, const auto &next) -> result<bool> {
            const auto kind = native_kind_of(next);
            if (!kind.has_value()) {
                if (allowMissing && kind.get_error().generic_code() == error_code::NOT_FOUND) {
                    return false;
                }
                return kind.get_error();
            }
            if (kind.value() != native_entry_kind::DIRECTORY) {
                return invalid(next);
            }
            CONJURE_TRY(internal::move_entry(
              native_path(next), native_path(parent), internal::path_to_utf8(next), internal::move_policy::CHECK_VOLUME
            ));
            return true;
        };
        return internal::walk_entry_parents(root, relative, inspect);
    }
}

result<void> conjure::core::vfs::move_native_entry_below(
  const std::filesystem::path &root,
  const std::filesystem::path &from,
  const std::filesystem::path &to,
  native_move mode
) {
    CONJURE_TRY(entry_parent_below(root, from, false));
    const bool check = mode == native_move::CHECK;
    CONJURE_TRY_ASSIGN(const auto parent, entry_parent_below(root, to, check));
    const auto source = root / from;
    const auto target = root / to;
    CONJURE_TRY(native_kind_of(source));
    const auto present = native_kind_of(target);
    if (present.has_value()) {
        return make_error(
          error_code::ALREADY_EXISTS, std::format("'{}' is already there", internal::path_to_utf8(target))
        );
    }
    if (present.get_error().generic_code() != error_code::NOT_FOUND) {
        return present.get_error();
    }
    const auto policy = mode == native_move::STORE ? internal::move_policy::ALLOW_FALLBACK :
                                                     internal::move_policy::EXCLUSIVE;
    return internal::move_entry(
      native_path(source),
      native_path(check ? parent : target),
      internal::path_to_utf8(source),
      check ? internal::move_policy::CHECK_VOLUME : policy
    );
}

result<void> conjure::core::vfs::remove_native_entry_below(
  const std::filesystem::path &root,
  const std::filesystem::path &relative,
  native_cleanup how
) {
    const auto parent = entry_parent_below(root, relative, false);
    if (!parent.has_value()) {
        if (parent.get_error().generic_code() == error_code::NOT_FOUND) {
            return result<void>::success();
        }
        return parent.get_error();
    }
#if CONJURE_PLATFORM_WINDOWS
    const auto path = root / relative;
    const auto kind = native_kind_of(path);
    if (!kind.has_value()) {
        if (kind.get_error().generic_code() == error_code::NOT_FOUND) {
            return result<void>::success();
        }
        return kind.get_error();
    }
    const bool tree = how == native_cleanup::TREE;
    if (tree && kind.value() == native_entry_kind::DIRECTORY) {
        CONJURE_TRY_ASSIGN(const auto entries, list_native_directory(path));
        for (const auto &entry : entries) {
            CONJURE_TRY(remove_native_entry_below(root, relative / entry.path.filename(), how));
        }
    }
    // Win32 removes by name. Recheck after each descent and before changing a read-only file.
    std::error_code code = {};
    CONJURE_TRY(entry_parent_below(root, relative, false));
    std::filesystem::remove(native_path(root / relative), code);
    const bool plain = kind.value() == native_entry_kind::REGULAR_FILE || kind.value() == native_entry_kind::DIRECTORY;
    if (code && tree && plain) {
        CONJURE_TRY(entry_parent_below(root, relative, false));
        CONJURE_TRY_ASSIGN(const auto current, native_kind_of(path));
        if (current == kind.value()) {
            std::filesystem::permissions(
              native_path(path), std::filesystem::perms::owner_write, std::filesystem::perm_options::add, code
            );
            if (!code) {
                CONJURE_TRY(entry_parent_below(root, relative, false));
                std::filesystem::remove(native_path(root / relative), code);
            }
        }
    }
    if (code) {
        return internal::io_error("remove", internal::path_to_utf8(path), code);
    }
    return result<void>::success();
#else
    return internal::remove_kept_entry(root, relative, how == native_cleanup::TREE);
#endif
}

result<void> conjure::core::vfs::remove_native_entry_below(
  const std::filesystem::path &root,
  const std::filesystem::path &relative
) {
    const auto parent = entry_parent_below(root, relative, false);
    if (!parent.has_value()) {
        if (parent.get_error().generic_code() == error_code::NOT_FOUND) {
            return result<void>::success();
        }
        return parent.get_error();
    }
    const auto path = root / relative;
    const auto kind = native_kind_of(path);
    if (!kind.has_value()) {
        if (kind.get_error().generic_code() == error_code::NOT_FOUND) {
            return result<void>::success();
        }
        return kind.get_error();
    }
    if (kind.value() == native_entry_kind::DIRECTORY) {
        // Never descend into a different mounted file system during a purge.
        CONJURE_TRY(internal::move_entry(
          native_path(path), native_path(parent.value()), internal::path_to_utf8(path),
          internal::move_policy::CHECK_VOLUME
        ));
        CONJURE_TRY_ASSIGN(const auto entries, list_native_directory(path));
        for (const auto &entry : entries) {
            CONJURE_TRY(remove_native_entry_below(root, relative / entry.path.filename()));
        }
        CONJURE_TRY(entry_parent_below(root, relative, false));
    }
    std::error_code code = {};
    std::filesystem::remove(native_path(path), code);
    if (code) {
        return internal::io_error("remove", internal::path_to_utf8(path), code);
    }
    return result<void>::success();
}

result<void> conjure::core::vfs::flush_native_file(const std::filesystem::path &path) {
    return internal::flush_file(native_path(path), internal::path_to_utf8(path));
}


/*===========================================================================*/
/*===========================================================================*/
// Private files

result<void> conjure::core::vfs::write_private_file(
  const std::filesystem::path &path,
  std::span<const std::byte> data
) {
    const std::string displayPath = internal::path_to_utf8(path);
    if (!path.has_filename()) {
        // An empty path, or one that ends in a separator: there is no name to give the file, and the
        // temporary would be created in whatever directory the remainder happens to mean.
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' does not name a file", displayPath));
    }
    const std::filesystem::path target = native_path(path);
    std::error_code ignored = {};
    if (std::filesystem::is_directory(std::filesystem::symlink_status(target, ignored))) {
        return is_a_directory(displayPath);
    }

    // As in write_file_atomic: the temporary is longer than the target, so it gets its own extended form.
    const std::string temporaryName = std::format(
      "{}.tmp-{}",
      internal::path_to_utf8(target.filename()),
      uuid::generate().to_string()
    );
    const std::filesystem::path temporary =
      native_path(target.parent_path() / internal::path_from_utf8(temporaryName));
    CONJURE_TRY(internal::create_private_file(temporary, data, displayPath));

    // The rename replaces the entry at the target itself: an older file keeps none of its permissions and
    // a link there is not followed.
    const result<void> replaced = internal::replace_file(temporary, target);
    if (!replaced.has_value()) {
        ignored.clear();
        std::filesystem::remove(temporary, ignored);
        if (ignored) {
            CONJURE_LOG_WARN(
              LOG_CORE,
              "vfs: could not remove temporary file '{}'",
              internal::path_to_utf8(display_path(temporary))
            );
        }
    }
    return replaced;
}

result<native_file_identity> conjure::core::vfs::identify_native_file(const std::filesystem::path &path) {
    return internal::identify_file(native_path(path), internal::path_to_utf8(path));
}

result<native_file_identity> conjure::core::vfs::identify_native_directory(const std::filesystem::path &path) {
    return internal::identify_file(native_path(path), internal::path_to_utf8(path), true);
}

result<bool> conjure::core::vfs::is_file_in_use(const std::filesystem::path &path) {
    return internal::is_file_in_use(native_path(path), internal::path_to_utf8(path));
}

result<bool> conjure::core::vfs::is_private_file(const std::filesystem::path &path) {
    return internal::is_private_file(native_path(path), internal::path_to_utf8(path));
}
