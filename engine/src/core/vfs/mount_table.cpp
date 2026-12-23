#include "conjure/core/vfs/mount_table.h"

#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "core/vfs/vfs_internal.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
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
    constexpr std::string_view SCHEME_SEPARATOR = "://";

    bool is_scheme_character(char character) noexcept {
        const bool alpha = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        const bool digit = character >= '0' && character <= '9';
        return alpha || digit || character == '-' || character == '_' || character == '.' || character == '+';
    }

    bool is_valid_scheme(std::string_view scheme) noexcept {
        if (scheme.empty()) {
            return false;
        }
        return std::all_of(scheme.begin(), scheme.end(), &is_scheme_character);
    }

    // Accepts "assets" and "assets://" alike.
    std::string_view strip_scheme_separator(std::string_view scheme) noexcept {
        if (scheme.ends_with(SCHEME_SEPARATOR)) {
            scheme.remove_suffix(SCHEME_SEPARATOR.size());
        }
        return scheme;
    }

    error invalid_scheme(std::string_view scheme) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' is not a valid scheme", scheme));
    }

    std::string make_uri(std::string_view scheme, std::string_view path) {
        std::string uri(scheme);
        uri.append(SCHEME_SEPARATOR);
        uri.append(path);
        return uri;
    }

    bool failed_other_than_not_found(const result<file_stat> &outcome) noexcept {
        return !outcome.has_value() && outcome.get_error().generic_code() != error_code::NOT_FOUND;
    }

    // Every backend's own rename() refuses its root at either end with this code.
    error root_of_file_system(std::string_view uri) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("'{}' is the root of a file system", uri));
    }

    error read_only_backend(std::string_view uri) {
        return make_error(error_code::PERMISSION_DENIED, std::format("the file system behind '{}' is read-only", uri));
    }

    // The lookups a copy between backends needs at its destination, so that it fails where a real
    // rename would: write_file_atomic reports a directory at the destination as INVALID_ARGUMENT and
    // creates missing parents, so both are checked before anything is written. 'normalized' is the
    // destination as internal::resolve_backend_path returned it, not the root, relative to 'backend',
    // which must not be a mount table. Returns whether a file already exists at the destination.
    result<bool> look_up_copy_destination(file_system &backend, std::string_view normalized, std::string_view uri) {
        const result<file_stat> existing = backend.stat(normalized);
        if (existing.has_value() && existing->isDirectory) {
            return make_error(error_code::ALREADY_EXISTS, std::format("a directory exists at '{}'", uri));
        }
        if (failed_other_than_not_found(existing)) {
            return existing.get_error();
        }

        const std::string_view parentPath = path_utils::parent(normalized);
        if (parentPath.empty()) {
            return existing.has_value();
        }

        const result<file_stat> parentStat = backend.stat(parentPath);
        if (failed_other_than_not_found(parentStat)) {
            return parentStat.get_error();
        }
        if (!parentStat.has_value() || !parentStat->isDirectory) {
            return make_error(error_code::NOT_FOUND, std::format("the parent of '{}' does not exist", uri));
        }
        return existing.has_value();
    }

    // The path from the root of 'outer' down to the root of 'inner' ("" when both are one directory),
    // or nothing when the root of 'inner' does not lie inside the root of 'outer'. Each ancestor of
    // the inner root is compared lexically, which places a root that does not exist yet, and then by
    // std::filesystem::equivalent, which recognises another spelling of a directory that exists
    // (another case on a case-insensitive volume, a link).
    std::optional<std::string> root_offset_below(const native_file_system &outer, const native_file_system &inner) {
        std::error_code code = {};
        const std::filesystem::path outerRoot = std::filesystem::absolute(outer.root(), code).lexically_normal();
        if (code) {
            return std::nullopt;
        }
        const std::filesystem::path innerRoot = std::filesystem::absolute(inner.root(), code).lexically_normal();
        if (code) {
            return std::nullopt;
        }

        std::filesystem::path ancestor = innerRoot;
        while (true) {
            code.clear();
            if (ancestor == outerRoot
              || std::filesystem::equivalent(native_path(ancestor), native_path(outerRoot), code)) {
                const std::string offset = internal::path_to_utf8(innerRoot.lexically_relative(ancestor));
                if (offset == ".") {
                    return std::string();
                }
                return offset;
            }
            std::filesystem::path parent = ancestor.parent_path();
            if (!ancestor.has_relative_path() || parent == ancestor) {
                return std::nullopt;
            }
            ancestor = std::move(parent);
        }
    }

    // A rename between two backends handed to the one backend that stores both sides.
    struct shared_rename {
        file_system *backend = nullptr;
        std::string from = {};
        std::string to = {};
    };

    // Two directories on disk whose roots nest (project:// at the project and assets:// at its assets
    // folder, as the engine mounts them) share every file of the inner one: copying a file onto its
    // own other name and removing the source would delete it. When one root lies inside the other,
    // the move is one rename on the outer backend, with both paths given relative to its root.
    // 'sourcePath' and 'destinationPath' are the normalised, non-root paths of the two sides.
    std::optional<shared_rename> find_shared_rename(
      file_system &origin,
      std::string_view sourcePath,
      file_system &storage,
      std::string_view destinationPath
    ) {
        native_file_system *const nativeOrigin = dynamic_cast<native_file_system *>(&origin);
        native_file_system *const nativeStorage = dynamic_cast<native_file_system *>(&storage);
        if (nativeOrigin == nullptr || nativeStorage == nullptr) {
            return std::nullopt;
        }

        const std::optional<std::string> storageOffset = root_offset_below(*nativeOrigin, *nativeStorage);
        if (storageOffset.has_value()) {
            return shared_rename{
              .backend = nativeOrigin,
              .from = std::string(sourcePath),
              .to = path_utils::join(*storageOffset, destinationPath),
            };
        }
        const std::optional<std::string> originOffset = root_offset_below(*nativeStorage, *nativeOrigin);
        if (originOffset.has_value()) {
            return shared_rename{
              .backend = nativeStorage,
              .from = path_utils::join(*originOffset, sourcePath),
              .to = std::string(destinationPath),
            };
        }
        return std::nullopt;
    }

    // Whether one directory lists both names as entries of its own. Any doubt (the listing fails) is
    // a no, which the caller reads as one entry and refuses.
    bool lists_both_names(
      const std::filesystem::path &directory,
      const std::filesystem::path &first,
      const std::filesystem::path &second
    ) {
        std::error_code code = {};
        bool foundFirst = false;
        bool foundSecond = false;
        for (std::filesystem::directory_iterator entry(native_path(directory), code), end = {}; !code && entry != end;
             entry.increment(code)) {
            const std::filesystem::path name = entry->path().filename();
            foundFirst = foundFirst || name == first;
            foundSecond = foundSecond || name == second;
        }
        return !code && foundFirst && foundSecond;
    }

    // Whether the destination of a copy between backends is the source's own directory entry,
    // reached through native roots that do not nest (a directory link inside one root that leads into
    // the other). Copying onto it and removing the source would delete the file, so the copy is
    // refused. Another entry of the same file is not refused: over a hard link or a file link the
    // atomic write replaces the destination's entry with a new file, and removing the source leaves
    // that copy. Two names in one directory are one entry unless the directory lists both (another
    // case of one name on a case-insensitive volume is listed once).
    bool is_same_native_entry(
      file_system &origin,
      std::string_view sourcePath,
      file_system &storage,
      std::string_view destinationPath
    ) {
        const native_file_system *const nativeOrigin = dynamic_cast<const native_file_system *>(&origin);
        const native_file_system *const nativeStorage = dynamic_cast<const native_file_system *>(&storage);
        if (nativeOrigin == nullptr || nativeStorage == nullptr) {
            return false;
        }
        const result<std::filesystem::path> source = nativeOrigin->to_native(sourcePath);
        const result<std::filesystem::path> destination = nativeStorage->to_native(destinationPath);
        if (!source.has_value() || !destination.has_value()) {
            return false;
        }
        std::error_code code = {};
        if (!std::filesystem::equivalent(*source, *destination, code)) {
            return false;
        }
        code.clear();
        const std::filesystem::path sourceFolder = native_path(source->parent_path());
        const std::filesystem::path destinationFolder = native_path(destination->parent_path());
        if (!std::filesystem::equivalent(sourceFolder, destinationFolder, code)) {
            return false;
        }
        if (source->filename() == destination->filename()) {
            return true;
        }
        return !lists_both_names(source->parent_path(), source->filename(), destination->filename());
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

mount_table::mount_table() {}

mount_table::~mount_table() {}


/*===========================================================================*/
/*===========================================================================*/
// Mount management

result<void> mount_table::mount(std::string_view scheme, std::shared_ptr<file_system> backend) {
    const std::string_view name = strip_scheme_separator(scheme);
    if (!is_valid_scheme(name)) {
        return invalid_scheme(scheme);
    }
    if (backend == nullptr) {
        return make_error(error_code::INVALID_ARGUMENT, std::format("no backend given for scheme '{}'", name));
    }
    if (backend.get() == this || contains(*backend)) {
        return make_error(error_code::INVALID_ARGUMENT, "a mount table cannot mount itself, directly or indirectly");
    }

    const std::scoped_lock lock(mMutex);
    const bool inserted = mMounts.try_emplace(std::string(name), std::move(backend)).second;
    if (!inserted) {
        return make_error(error_code::ALREADY_EXISTS, std::format("scheme '{}' is already mounted", name));
    }
    return result<void>::success();
}

result<void> mount_table::unmount(std::string_view scheme) {
    const std::string_view name = strip_scheme_separator(scheme);

    // The backend is released outside the lock: its destructor may be arbitrarily expensive.
    std::shared_ptr<file_system> released = nullptr;
    {
        const std::scoped_lock lock(mMutex);
        const auto found = mMounts.find(name);
        if (found == mMounts.end()) {
            return make_error(error_code::NOT_FOUND, std::format("scheme '{}' is not mounted", name));
        }
        released = std::move(found->second);
        mMounts.erase(found);
    }
    return result<void>::success();
}

file_system *mount_table::find_mount(std::string_view scheme) const noexcept {
    const std::scoped_lock lock(mMutex);
    const auto found = mMounts.find(strip_scheme_separator(scheme));
    if (found == mMounts.end()) {
        return nullptr;
    }
    return found->second.get();
}

std::vector<std::string> mount_table::schemes() const {
    const std::scoped_lock lock(mMutex);
    std::vector<std::string> names = {};
    names.reserve(mMounts.size());
    for (const auto &[name, backend] : mMounts) {
        names.push_back(name);
    }
    return names;
}

result<std::pair<std::string_view, std::string_view>> mount_table::split(std::string_view uri) {
    const usize separator = uri.find(SCHEME_SEPARATOR);
    if (separator == std::string_view::npos) {
        return make_error(
          error_code::INVALID_ARGUMENT,
          std::format("'{}' has no scheme (expected scheme://path)", uri)
        );
    }

    const std::string_view scheme = uri.substr(0, separator);
    if (!is_valid_scheme(scheme)) {
        return invalid_scheme(scheme);
    }
    return std::pair<std::string_view, std::string_view>(scheme, uri.substr(separator + SCHEME_SEPARATOR.size()));
}


/*===========================================================================*/
/*===========================================================================*/
// Routed file_system methods

result<std::vector<std::byte>> mount_table::read_file(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->read_file(target.path);
}

result<std::string> mount_table::read_text_file(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->read_text_file(target.path);
}

result<void> mount_table::write_file(std::string_view uri, std::span<const std::byte> data) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->write_file(target.path, data);
}

result<void> mount_table::write_file_atomic(std::string_view uri, std::span<const std::byte> data) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->write_file_atomic(target.path, data);
}

result<file_stat> mount_table::stat(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->stat(target.path);
}

bool mount_table::exists(std::string_view uri) {
    const result<route_target> target = route(uri);
    if (!target.has_value()) {
        return false;
    }
    return target->backend->exists(target->path);
}

result<void> mount_table::enumerate(
  std::string_view directory,
  enumerate_flags flags,
  const enumerate_callback &callback
) {
    CONJURE_TRY_ASSIGN(const route_target target, route(directory));

    const std::string_view scheme = target.scheme;
    const enumerate_callback prefixed = [&callback, scheme](std::string_view path, const file_stat &info) {
        callback(make_uri(scheme, path), info);
    };
    return target.backend->enumerate(target.path, flags, prefixed);
}

result<void> mount_table::rename(std::string_view from, std::string_view to) {
    CONJURE_TRY_ASSIGN(const route_target source, route(from));
    CONJURE_TRY_ASSIGN(const route_target destination, route(to));

    // Both sides are followed down to the backends that store them, so every check below asks the
    // backend that holds the file rather than a nested mount table in front of it.
    CONJURE_TRY_ASSIGN(const route_target origin, route_to_storage(source));
    CONJURE_TRY_ASSIGN(const route_target storage, route_to_storage(destination));

    // One backend may sit behind several schemes, directly or through nested mount tables, so the
    // decision is by backend, not by scheme: copy-and-remove on the same backend would delete a file
    // renamed onto itself.
    if (origin.backend == storage.backend) {
        return origin.backend->rename(origin.path, storage.path);
    }

    // Across backends there is nothing to rename, so a file is copied and the original removed. The
    // checks come in the order of a backend's own rename, so the same call gives the same code on
    // either route: an escape and a read-only backend at either end, the root at either end, the name
    // of the destination, and only then the lookups. A read-only source is refused here because the
    // copy would otherwise land and only the removal fail; the backend's own write would refuse a
    // read-only destination or a name that is not portable too, but only after the source was read.
    CONJURE_TRY_ASSIGN(const std::string sourcePath, internal::resolve_backend_path(origin.path));
    CONJURE_TRY_ASSIGN(const std::string destinationPath, internal::resolve_backend_path(storage.path));
    if (origin.backend->is_read_only()) {
        return read_only_backend(from);
    }
    if (storage.backend->is_read_only()) {
        return read_only_backend(to);
    }
    if (sourcePath.empty()) {
        return root_of_file_system(from);
    }
    if (destinationPath.empty()) {
        return root_of_file_system(to);
    }
    CONJURE_TRY(internal::validate_new_path(destinationPath, to));

    // Two native roots that nest are one storage, so the move is a real rename there: it keeps a
    // file renamed onto itself, changes only the case of a respelling and moves directories too.
    // The rename can still fail where a copy would not, when a link inside the outer root takes
    // the inner one onto another volume (EXDEV on POSIX; ERROR_NOT_SAME_DEVICE when Windows replaces
    // a file or moves a directory). Such an IO_FAILURE leaves both sides as they were, so the move
    // falls back to the copy below, whose same-entry check still refuses a copy onto the source.
    const std::optional<shared_rename> shared =
      find_shared_rename(*origin.backend, sourcePath, *storage.backend, destinationPath);
    if (shared.has_value()) {
        const result<void> renamed = shared->backend->rename(shared->from, shared->to);
        if (renamed.has_value() || renamed.get_error().generic_code() != error_code::IO_FAILURE) {
            return renamed;
        }
    }

    CONJURE_TRY_ASSIGN(const file_stat sourceStat, origin.backend->stat(origin.path));
    if (sourceStat.isDirectory) {
        return make_error(
          error_code::UNSUPPORTED,
          std::format("'{}' is a directory; directories cannot be moved between mounts", from)
        );
    }

    CONJURE_TRY_ASSIGN(const bool replacesFile, look_up_copy_destination(*storage.backend, destinationPath, to));
    if (replacesFile && is_same_native_entry(*origin.backend, sourcePath, *storage.backend, destinationPath)) {
        return make_error(
          error_code::UNSUPPORTED,
          std::format(
            "'{}' and '{}' are one entry on disk, which cannot be moved onto itself between these mounts",
            from,
            to
          )
        );
    }
    CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, origin.backend->read_file(origin.path));
    CONJURE_TRY(storage.backend->write_file_atomic(storage.path, bytes));

    const result<void> removed = origin.backend->remove(origin.path);
    if (removed.has_value()) {
        return removed;
    }

    // A copy this call created is taken back so the failure leaves only the source. A file it
    // replaced cannot be restored; the copy stays in its place.
    if (!replacesFile) {
        const result<void> undone = storage.backend->remove(storage.path);
        if (!undone.has_value()) {
            CONJURE_LOG_WARN(
              LOG_CORE,
              "vfs: could not remove the copy at '{}' after '{}' could not be removed: {}",
              to,
              from,
              undone.get_error().message()
            );
        }
    }
    return removed;
}

result<void> mount_table::remove(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->remove(target.path);
}

result<void> mount_table::remove_all(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->remove_all(target.path);
}

result<void> mount_table::create_directories(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->create_directories(target.path);
}

result<std::unique_ptr<file>> mount_table::open_read(std::string_view uri) {
    CONJURE_TRY_ASSIGN(const route_target target, route(uri));
    return target.backend->open_read(target.path);
}

bool mount_table::is_read_only() const noexcept {
    // The backends are asked after the lock is released so no table -> backend lock order exists.
    // Taking the mutex or growing the snapshot cannot fail in practice; if it does, terminating is
    // the intended outcome of this noexcept method.
    const std::vector<std::shared_ptr<file_system>> backends = snapshot_backends();
    if (backends.empty()) {
        return false;
    }
    return std::all_of(backends.begin(), backends.end(), [](const std::shared_ptr<file_system> &backend) {
        return backend->is_read_only();
    });
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

result<mount_table::route_target> mount_table::route(std::string_view uri) const {
    using split_result = std::pair<std::string_view, std::string_view>;
    CONJURE_TRY_ASSIGN(const split_result parts, split(uri));

    route_target target = {};
    target.backend = find_shared(parts.first);
    if (target.backend == nullptr) {
        return make_error(error_code::NOT_FOUND, std::format("scheme '{}' is not mounted", parts.first));
    }
    target.scheme = parts.first;
    target.path = parts.second;
    return target;
}

result<mount_table::route_target> mount_table::route_to_storage(route_target target) {
    // A mount table mounted in this one takes URIs, which path_utils cannot take apart and which
    // hide the backend behind them, so the target is followed down to the backend that stores it.
    const mount_table *nested = dynamic_cast<const mount_table *>(target.backend.get());
    while (nested != nullptr) {
        CONJURE_TRY_ASSIGN(target, nested->route(target.path));
        nested = dynamic_cast<const mount_table *>(target.backend.get());
    }
    return target;
}

std::shared_ptr<file_system> mount_table::find_shared(std::string_view scheme) const {
    const std::scoped_lock lock(mMutex);
    const auto found = mMounts.find(scheme);
    if (found == mMounts.end()) {
        return nullptr;
    }
    return found->second;
}

std::vector<std::shared_ptr<file_system>> mount_table::snapshot_backends() const {
    const std::scoped_lock lock(mMutex);
    std::vector<std::shared_ptr<file_system>> backends = {};
    backends.reserve(mMounts.size());
    for (const auto &[name, backend] : mMounts) {
        backends.push_back(backend);
    }
    return backends;
}

bool mount_table::contains(const file_system &backend) const {
    // Only another mount table can lead back here; its own snapshot is walked the same way.
    const mount_table *const nested = dynamic_cast<const mount_table *>(&backend);
    if (nested == nullptr) {
        return false;
    }
    const std::vector<std::shared_ptr<file_system>> inner = nested->snapshot_backends();
    for (const std::shared_ptr<file_system> &candidate : inner) {
        if (candidate.get() == this || contains(*candidate)) {
            return true;
        }
    }
    return false;
}
