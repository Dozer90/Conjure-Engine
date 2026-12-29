#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/log_category.h"
#include "assets/binary_io.h"
#include "assets/database_snapshot.h"
#include "assets/dependency_loop.h"
#include "assets/fnv1a.h"
#include "assets/path_filters.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/jobs/parallel_for.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

namespace path_utils = conjure::core::vfs::path_utils;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {
    constexpr std::string_view SNAPSHOT_FILE = "db.bin";
    constexpr std::string_view DELETE_MARKER = ".tmp-delete-";
    constexpr usize MAX_TAKEN_PATHS = 8;   // of one uuid (asset_database::remember_taken_uuid)
    constexpr std::string_view IMPORT_LOG_FILE = "import_log.txt";
    constexpr u32 DEFERRED_SAVE_INTERVAL = 25;   // sources imported between two saves of the snapshot
    constexpr u64 BYTES_PER_MEGABYTE = u64{1024} * 1024;
    constexpr u64 LARGE_SOURCE_BYTES = 16 * BYTES_PER_MEGABYTE;   // worth a line in the log before a wait

    // A main thread helping the pool must never pick up a long export import or a file read while
    // it waits for a frame job. LOW keeps these on workers and the export thread that waits for them.
    bool run_cook_jobs(
      const cook_control &control,
      cook_part part,
      core::jobs::job_system *jobs,
      usize count,
      const std::function<void(usize)> &operation
    ) {
        constexpr usize BATCH = 64;
        std::vector<std::function<void()>> group = {};
        for (usize start = 0; start < count; start += BATCH) {
            if (!control.next(part, start, count)) {
                return false;
            }
            const usize end = start + std::min(BATCH, count - start);
            group.clear();
            for (usize index = start; index < end; ++index) {
                if (jobs == nullptr || jobs->worker_count() == 0) {
                    operation(index);
                } else {
                    group.emplace_back([&operation, index] { operation(index); });
                }
            }
            if (!group.empty()) {
                jobs->wait(jobs->schedule(group, core::jobs::job_priority::LOW));
            }
        }
        return true;
    }

    std::vector<std::byte> to_bytes(std::string_view text) {
        std::vector<std::byte> bytes(text.size());
        for (usize index = 0; index < text.size(); ++index) {
            bytes[index] = static_cast<std::byte>(text[index]);
        }
        return bytes;
    }

    core::error not_open() {
        return core::error(core::error_code::INVALID_STATE, "asset_database::open() has not been called");
    }

    core::error io_error(std::string_view what, std::string_view path, const core::error &cause) {
        return core::make_error(
          assets_error::IO_ERROR,
          std::format("cannot {} '{}': {}", what, path, cause.message())
        );
    }

    /// <summary>
    /// A uuid that no file of the project carries: records without a usable uuid (invalid or duplicate
    /// metas) need an index key for the lifetime of the database. The snapshot stores the record of a copy
    /// that was left out, and load_snapshot() gives that record a new one.
    /// </summary>
    asset_id transient_id() {
        return asset_id::generate();
    }

    /// <summary>
    /// Records that can never import until a scan() finds them in another state. NO_IMPORTER is
    /// not among them: the importer is taken from the .meta at import time, so a meta edit that
    /// names a registered importer brings the record back without a scan.
    /// </summary>
    bool status_blocks_import(asset_record_status status) noexcept {
        return status == asset_record_status::META_INVALID || status == asset_record_status::DUPLICATE_UUID ||
          status == asset_record_status::MISSING_SOURCE;
    }

    /// <summary>
    /// Adds the counts, failures and warnings of one import to those of several; not the changed ids.
    /// </summary>
    void add_to_report(import_report &total, const import_report &part) {
        total.sourcesImported += part.sourcesImported;
        total.assetsProduced += part.assetsProduced;
        total.sourcesFailed += part.sourcesFailed;
        total.sourcesSkipped += part.sourcesSkipped;
        total.failures.insert(total.failures.end(), part.failures.begin(), part.failures.end());
        total.warnings.insert(total.warnings.end(), part.warnings.begin(), part.warnings.end());
    }

    // A sidecar can have come from another version of an importer. Keep its bytes and let the importer use
    // what it knows. With no descriptions there is no closed list of keys to check.
    void warn_unknown_import_settings(
      core::json::value settings,
      core::json::value descriptions,
      import_diagnostics &diagnostics
    ) {
        if (!descriptions.is_array() || descriptions.size() == 0) {
            return;
        }
        for (const core::json::member setting : settings.members()) {
            const auto matches = [key = setting.key](core::json::value description) {
                return description["key"].as_string() == key;
            };
            if (std::none_of(descriptions.begin(), descriptions.end(), matches)) {
                diagnostics.warnings.push_back(std::format("Unknown import setting '{}' in the .meta", setting.key));
            }
        }
    }

    bool status_from_previous_import(asset_record_status status) noexcept {
        return status == asset_record_status::IMPORT_FAILED || status == asset_record_status::CYCLIC_DEPENDENCY;
    }

    /// <summary>
    /// Records whose uuid is a transient one (never the same in two runs).
    /// </summary>
    bool is_transient(asset_record_status status) noexcept {
        return status == asset_record_status::META_INVALID || status == asset_record_status::DUPLICATE_UUID;
    }

    /// <summary>
    /// The source may have taken time to hash. Never pin an importer over a different repair or
    /// recreate a sidecar that disappeared meanwhile. Publish the family only after the write.
    /// </summary>
    core::result<void> pin_repaired_meta(
      core::vfs::file_system &files,
      const std::string &path,
      std::string_view beforePin,
      const asset_meta &pinned
    ) {
        CONJURE_TRY_ASSIGN(const asset_meta current, read_asset_meta(files, path));
        if (serialize_asset_meta(current) != beforePin) {
            return core::make_error(assets_error::IO_ERROR, std::format("'{}' changed during registration", path));
        }
        return write_asset_meta(files, path, pinned);
    }

    /// <summary>
    /// A normalised path relative to a mount root that names a file inside it. path_utils::join
    /// returns an absolute right-hand side unchanged and normalize keeps a leading "..", so either
    /// would reach outside the mount.
    /// </summary>
    bool stays_in_mount(std::string_view relative) noexcept {
        return !relative.empty() && relative != "." && relative != ".." && !core::str::starts_with(relative, "../") &&
          !path_utils::is_absolute(relative);
    }

    core::error leaves_mount(std::string_view assetPath) {
        return core::error(core::error_code::INVALID_ARGUMENT, std::format("'{}' leaves its mount", assetPath));
    }

    /// <summary>
    /// The first segment of a normalised path relative to a mount root that the file system would refuse
    /// to create (path_utils::is_portable_name), or an empty view when every segment is a portable name.
    /// </summary>
    std::string_view first_unportable_name(std::string_view relative) noexcept {
        usize start = 0;
        while (start < relative.size()) {
            usize end = relative.find('/', start);
            if (end == std::string_view::npos) {
                end = relative.size();
            }
            const std::string_view name = relative.substr(start, end - start);
            if (!name.empty() && !path_utils::is_portable_name(name)) {
                return name;
            }
            start = end + 1;
        }
        return {};
    }

    /// <summary>
    /// The clause a refusal adds when more entries of the meta than the one it names repeat a uuid.
    /// </summary>
    std::string others_with_the_same_problem(u32 count) {
        if (count == 0) {
            return std::string();
        }
        return count == 1
          ? std::string(" (so does 1 other entry of its meta)")
          : std::format(" (so do {} other entries of its meta)", count);
    }

    core::error inside_editor_folder(std::string_view assetPath) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is in a folder of the editor's own files, which holds no sources", assetPath)
        );
    }

    /// <summary>
    /// True when 'path' is 'root' or lies below it; both normalized. An empty root (the whole file system)
    /// holds nothing, so a cache opened there hides no source.
    /// </summary>
    bool is_at_or_below(std::string_view path, std::string_view root) noexcept {
        if (root.empty() || !core::str::starts_with(path, root)) {
            return false;
        }
        return path.size() == root.size() || path[root.size()] == '/';
    }

    core::error not_portable(std::string_view assetPath, std::string_view name) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' has a name that is not portable: '{}'", assetPath, name)
        );
    }

    core::error unportable_delete_name(std::string_view path, std::string_view name) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "{}. Rename the file or folder in the file manager and keep its .meta name in sync",
          not_portable(path, name).message()
        );
    }

    /// <summary>
    /// A VFS read handle survives a rename and a removal on every backend. Keep large files open
    /// for rollback unless a keeper moves the source away. Save small files directly so the sidecars
    /// and small sources in a large selection do not each tie up a descriptor.
    /// </summary>
    struct asset_delete_file {
        core::vfs::file_system *files = nullptr;
        std::string path = {};
        std::string temporary = {};
        core::vfs::file_stat before = {};
        std::unique_ptr<core::vfs::file> contents = {};
        std::vector<std::byte> saved = {};
        bool openBeforeRemoval = false;    // only needed if the keeper leaves the source in place
        bool removed = false;
        asset_id source = {};       // the asset whose source it is; null for a .meta
        bool kept = false;          // moved away by the caller's deleted_source_keeper
    };

    [[nodiscard]] core::result<bool> delete_file_present(
      core::vfs::file_system &files,
      std::string_view path,
      core::vfs::file_stat *before = nullptr
    ) {
        const auto stat = files.stat(path);
        if (!stat.has_value()) {
            if (stat.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return false;
            }
            return io_error("check", path, stat.get_error());
        }
        if (!stat.value().isRegular) {
            return core::make_error(assets_error::IO_ERROR, "cannot delete '{}': not a regular file", path);
        }
        if (before != nullptr) {
            *before = stat.value();
        }
        return true;
    }

    [[nodiscard]] core::result<std::vector<std::byte>> read_delete_contents(core::vfs::file &contents) {
        std::vector<std::byte> bytes(static_cast<usize>(contents.size()));
        CONJURE_TRY_ASSIGN(const usize read, contents.read_at(0, bytes));
        if (read != bytes.size()) {
            return core::make_error(assets_error::IO_ERROR, "short read of the file to be restored");
        }
        return bytes;
    }

    // Recognize both named siblings and the short form used for long names and by older editors.
    [[nodiscard]] bool is_asset_delete_sibling(std::string_view path) noexcept {
        const std::string_view name = path_utils::filename(path);
        const usize marker = name.rfind(DELETE_MARKER);
        return marker != std::string_view::npos &&
          asset_id::parse(name.substr(marker + DELETE_MARKER.size())).has_value();
    }

    [[nodiscard]] core::result<std::string> asset_delete_sibling(
      core::vfs::file_system &files,
      std::string_view path,
      usize reservedBytes = 0
    ) {
        // Keep the original name for recovery when the whole component fits the portable byte limit.
        constexpr usize MAX_NAME_BYTES = 255;
        const std::string_view original = path_utils::filename(path);
        std::string name = std::format("{}{}", DELETE_MARKER, asset_id::generate());
        if (original.size() + name.size() + reservedBytes <= MAX_NAME_BYTES) {
            name.insert(0, original);
        }
        const std::string temporary = path_utils::join(path_utils::parent(path), name);
        CONJURE_TRY_ASSIGN(const bool occupied, delete_file_present(files, temporary));
        if (occupied) {
            return core::make_error(assets_error::IO_ERROR, "a file already exists at '{}'", temporary);
        }
        return temporary;
    }

    [[nodiscard]] core::result<void> prepare_asset_delete(
      core::vfs::file_system &files,
      const asset_record &record,
      const std::string &path,
      bool deferSource,
      std::vector<asset_delete_file> &pending
    ) {
        const std::string metaPath = meta_path_of(path);
        core::vfs::file_stat sourceInfo = {};
        core::vfs::file_stat metaInfo = {};
        CONJURE_TRY_ASSIGN(const bool hasSource, delete_file_present(files, path, &sourceInfo));
        CONJURE_TRY_ASSIGN(const bool hasMeta, delete_file_present(files, metaPath, &metaInfo));
        if (!hasSource && !hasMeta) {
            return core::status::success();
        }
        // A rollback has to be able to create the old name (F753). A missing record cannot vouch
        // for the file now at its path, even if the watcher has yet to report its return.
        const std::string_view badName = first_unportable_name(record.relativePath);
        if (!badName.empty()) {
            return unportable_delete_name(path, badName);
        }
        const bool changed = sourceInfo.size != record.sourceSize ||
          static_cast<i64>(sourceInfo.writeTimeNanoseconds) != record.sourceWriteTime;
        const bool unverified = !hasMeta || is_transient(record.status);
        if (hasSource && (record.status == asset_record_status::MISSING_SOURCE || (unverified && changed))) {
            return core::make_error(assets_error::IO_ERROR, "'{}' has changed. Refresh it before deleting", path);
        }
        // An excluded copy has its original's uuid in the sidecar. An invalid sidecar, on the
        // other hand, may since have been repaired and given the source a real identity.
        if (hasMeta && record.status != asset_record_status::DUPLICATE_UUID) {
            const auto meta = read_asset_meta(files, metaPath);
            if (!meta.has_value()) {
                if (record.status != asset_record_status::META_INVALID ||
                    !meta.get_error().is(assets_error::META_INVALID)) {
                    return meta.get_error();
                }
            } else if (meta.value().id != record.id) {
                return core::make_error(assets_error::IO_ERROR, "'{}' now belongs to another asset", metaPath);
            }
        }
        const auto prepare = [&](
          const std::string &original,
          const core::vfs::file_stat &before,
          const asset_id &source
        ) -> core::result<void> {
            CONJURE_TRY_ASSIGN(std::string temporary, asset_delete_sibling(files, original));
            auto opened = files.open_read(original);
            if (!opened.has_value()) {
                return io_error("open for rollback", original, opened.get_error());
            }
            if (opened.value()->size() > std::vector<std::byte>().max_size()) {
                return core::make_error(assets_error::IO_ERROR, "'{}' is too large to restore", original);
            }
            asset_delete_file file = {
              .files = &files,
              .path = original,
              .temporary = std::move(temporary),
              .before = before,
              .contents = std::move(opened).value(),
              .source = source
            };
            constexpr usize BUFFERED_SIZE = 4096;
            if (file.contents->size() <= BUFFERED_SIZE) {
                auto bytes = read_delete_contents(*file.contents);
                if (!bytes.has_value()) {
                    return io_error("read for rollback", original, bytes.get_error());
                }
                file.saved = std::move(bytes).value();
                file.contents.reset();
            } else if (deferSource && !source.is_null()) {
                // Check readability as usual, but a move to the project's undo folder needs no open
                // handle. The staged name itself protects the file until keep() takes it.
                file.contents.reset();
                file.openBeforeRemoval = true;
            }
            pending.push_back(std::move(file));
            return core::status::success();
        };
        // When the source cannot be removed only the small sidecar needs to be rewritten.
        if (hasMeta) {
            CONJURE_TRY(prepare(metaPath, metaInfo, {}));
        }
        if (hasSource) {
            CONJURE_TRY(prepare(path, sourceInfo, record.id));
        }
        return core::status::success();
    }

    [[nodiscard]] core::result<void> put_back_deleted_file(
      asset_delete_file &file,
      deleted_source_keeper *keeper,
      std::string &message
    ) {
        if (file.kept) {
            CONJURE_TRY(keeper->give_back(file.source, *file.files, file.temporary));
            file.kept = false;
        } else if (file.removed) {
            // Keep buffered bytes in the deletion record through both recovery writes. Read a
            // large file only while restoring it, so a long rollback needs one large buffer.
            std::span<const std::byte> bytes = file.saved;
            std::vector<std::byte> large = {};
            if (file.contents != nullptr) {
                CONJURE_TRY_ASSIGN(large, read_delete_contents(*file.contents));
                bytes = large;
                file.contents.reset();   // release disk space before writing
            }
            // The old temporary can still be pending deletion while another reader has it open.
            // Keep a recoverable copy even if another program has taken the original name.
            const auto save = [&]() -> core::result<void> {
                constexpr usize ATOMIC_SUFFIX_BYTES = 41;   // write_file_atomic appends ".tmp-<uuid>"
                CONJURE_TRY_ASSIGN(file.temporary, asset_delete_sibling(*file.files, file.path, ATOMIC_SUFFIX_BYTES));
                return file.files->write_file_atomic(file.temporary, bytes);
            };
            const auto saved = save();
            if (!saved.has_value()) {
                message += std::format(
                  ". First recovery write for '{}' failed: {}. Retried with a fresh name",
                  file.path,
                  saved.get_error().message()
                );
                CONJURE_TRY(save());
            }
            file.removed = false;
        }
        CONJURE_TRY_ASSIGN(const bool occupied, delete_file_present(*file.files, file.path));
        if (occupied) {
            return core::make_error(assets_error::IO_ERROR, "a new file occupies its path");
        }
        return file.files->rename(file.temporary, file.path);
    }

    [[nodiscard]] core::error roll_back_asset_delete(
      std::span<asset_delete_file> staged,
      deleted_source_keeper *keeper,
      const core::error &failure,
      bool &unchanged
    ) {
        std::string message = failure.message();
        for (auto it = staged.rbegin(); it != staged.rend(); ++it) {
            const auto restored = put_back_deleted_file(*it, keeper, message);
            if (!restored.has_value()) {
                unchanged = false;
                message += std::format(". Cannot restore '{}': {}", it->path, restored.get_error().message());
                if (!it->removed && it->files->exists(it->temporary)) {
                    message += std::format(". Saved file at '{}'", it->temporary);
                }
            }
        }
        return core::make_error(assets_error::IO_ERROR, message);
    }

    [[nodiscard]] core::result<void> remove_asset_files(
      std::vector<asset_delete_file> pending,
      deleted_source_keeper *keeper,
      bool &unchanged
    ) {
        usize staged = 0;
        const auto roll_back = [&](const core::error &failure) {
            // A failed open can leave no handles for recovery. Release every still-named file first.
            for (auto &file : pending) {
                if (!file.removed) {
                    file.contents.reset();
                }
            }
            return roll_back_asset_delete(std::span(pending).first(staged), keeper, failure, unchanged);
        };
        for (asset_delete_file &file : pending) {
            const auto renamed = file.files->rename(file.path, file.temporary);
            if (!renamed.has_value()) {
                return roll_back(io_error("stage for deletion", file.path, renamed.get_error()));
            }
            ++staged;
        }
        // A long selection gives other programs time to replace a file between preflight and staging.
        // Check the files under their new names before removing any of them.
        for (const asset_delete_file &file : pending) {
            const auto now = file.files->stat(file.temporary);
            if (!now.has_value()) {
                return roll_back(io_error("check", file.path, now.get_error()));
            }
            if (!now.value().isRegular || now.value().size != file.before.size ||
                now.value().writeTimeNanoseconds != file.before.writeTimeNanoseconds) {
                const auto changed = core::make_error(
                  assets_error::IO_ERROR,
                  "'{}' changed during deletion",
                  file.path
                );
                return roll_back(changed);
            }
        }
        for (asset_delete_file &file : pending) {
            if (keeper != nullptr && !file.source.is_null()) {
                const auto kept = keeper->keep(file.source, *file.files, file.temporary);
                if (!kept.has_value()) {
                    return roll_back(io_error("keep", file.path, kept.get_error()));
                }
                if (kept.value()) {
                    file.kept = true;
                    file.contents.reset();
                    continue;
                }
            }
            if (file.openBeforeRemoval) {
                // No move. Preserve the old rollback guarantee before unlinking this staged source.
                auto opened = file.files->open_read(file.temporary);
                if (!opened.has_value()) {
                    const auto failure = io_error("open for rollback", file.path, opened.get_error());
                    return roll_back(failure);
                }
                if (opened.value()->size() != file.before.size) {
                    const auto failure = core::make_error(
                      assets_error::IO_ERROR, "'{}' changed during deletion", file.path
                    );
                    return roll_back(failure);
                }
                file.contents = std::move(opened).value();
            }
        }
        // Only now can removals begin. A refused move or open needs renames alone, even for sidecars.
        for (asset_delete_file &file : pending) {
            if (file.kept) {
                continue;
            }
            const auto removed = file.files->remove(file.temporary);
            if (!removed.has_value()) {
                return roll_back(io_error("remove", file.path, removed.get_error()));
            }
            file.removed = true;
        }
        return core::status::success();
    }
}

std::string_view conjure::assets::to_string(asset_record_status status) noexcept {
    switch (status) {
        case asset_record_status::OK:
            return "OK";
        case asset_record_status::MISSING_SOURCE:
            return "MISSING_SOURCE";
        case asset_record_status::META_INVALID:
            return "META_INVALID";
        case asset_record_status::DUPLICATE_UUID:
            return "DUPLICATE_UUID";
        case asset_record_status::IMPORT_FAILED:
            return "IMPORT_FAILED";
        case asset_record_status::NO_IMPORTER:
            return "NO_IMPORTER";
        case asset_record_status::CYCLIC_DEPENDENCY:
            return "CYCLIC_DEPENDENCY";
    }
    return "UNKNOWN";
}

namespace {
    std::filesystem::path folder_name_on_disk(std::string_view name) {
        return std::filesystem::path(std::u8string(name.begin(), name.end()));
    }

    // Never recursively remove the envelope itself. Another file in it is not part of the deletion.
    core::result<void> finish_folder_removal(core::vfs::native_file_system &files, std::string_view path) {
        const auto folder = folder_name_on_disk(path);
        const auto &root = files.root();
        CONJURE_TRY(core::vfs::remove_native_entry_below(root, folder / "entry", core::vfs::native_cleanup::TREE));
        CONJURE_TRY(core::vfs::remove_native_entry_below(root, folder / "remove.tmp"));
        return core::vfs::remove_native_entry_below(root, folder, core::vfs::native_cleanup::ENTRY);
    }

    void resume_folder_removal(core::vfs::native_file_system &files, const std::string &path) {
        const auto marker = path_utils::join(path, "remove.tmp");
        const auto relative = folder_name_on_disk(marker);
        // Check every parent before reading a marker. A lookalike or a link grants no permission.
        const auto route = core::vfs::move_native_entry_below(
          files.root(), relative, relative.parent_path() / "probe.tmp", core::vfs::native_move::CHECK
        );
        if (!route.has_value()) {
            return;
        }
        const auto kind = core::vfs::native_kind_of(files.root() / relative);
        if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return;
        }
        const auto size = files.stat(marker);
        if (!size.has_value() || size.value().size != path_utils::filename(path).size()) {
            return;
        }
        const auto text = files.read_text_file(marker);
        if (!text.has_value() || text.value() != path_utils::filename(path)) {
            return;
        }
        const auto finished = finish_folder_removal(files, path);
        if (!finished.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "Cannot finish deleting '{}': {}", path, finished.get_error().message());
        }
    }
}

core::result<std::string> conjure::assets::set_aside_name(core::vfs::file_system &files, std::string_view path) {
    return asset_delete_sibling(files, path);
}

std::optional<asset_path_parts> conjure::assets::split_asset_path(std::string_view assetPath) noexcept {
    const usize scheme = assetPath.find("://");
    if (scheme == std::string_view::npos || scheme == 0) {
        return std::nullopt;
    }
    asset_path_parts parts = {};
    parts.mount = assetPath.substr(0, scheme);
    std::string_view rest = assetPath.substr(scheme + 3);
    const usize hash = rest.find('#');
    if (hash != std::string_view::npos) {
        parts.subPath = rest.substr(hash + 1);
        rest = rest.substr(0, hash);
    }
    if (rest.empty()) {
        return std::nullopt;
    }
    parts.relativePath = rest;
    return parts;
}

bool conjure::assets::is_left_out_of_scan(std::string_view relativePath) noexcept {
    return detail::is_in_state_folder(relativePath) || detail::is_temporary_path(relativePath);
}

std::string conjure::assets::make_asset_path(
  std::string_view mount,
  std::string_view relativePath,
  std::string_view subPath
) {
    std::string path = {};
    path.reserve(mount.size() + 3 + relativePath.size() + 1 + subPath.size());
    path.append(mount);
    path.append("://");
    path.append(relativePath);
    if (!subPath.empty()) {
        path.push_back('#');
        path.append(subPath);
    }
    return path;
}

/*===========================================================================*/
/*===========================================================================*/
// Per-source import job

struct asset_database::source_job {
    struct produced {
        asset_id id = {};
        std::string subPath = {};
        std::string displayName = {};
        asset_type_id type = asset_type_id::INVALID;
        std::vector<asset_id> dependencies = {};
        u64 payloadHash = 0;
    };

    usize entryIndex = 0;
    asset_id id = {};
    std::string assetPath = {};
    std::string filePath = {};
    u32 mountIndex = 0;
    std::string relativePath = {};
    meta_access access = meta_access::WRITABLE;
    asset_meta meta = {};
    const asset_importer *importer = nullptr;
    std::unique_ptr<sub_asset_table> subAssets = nullptr;   // not movable itself (mutex)
    core::flat_hash_map<std::string, std::string> takenSubAssets = {};   // sub path -> who has its meta's uuid
    std::vector<produced> outputs = {};
    std::vector<std::string> sideFiles = {};
    import_diagnostics diagnostics = {};
    std::optional<core::error> failure = std::nullopt;
    std::optional<core::vfs::file_stat> sourceStat = std::nullopt;   // the file before its bytes were read
    u64 sourceHash = 0;                // 0 until the importer has finished
    u32 importerVersion = 0;
    bool partlyCommitted = false;      // some cached files were replaced before the failure

    /// <summary>
    /// Gives 'record' the size and write time that go with sourceHash. A scan and hot reload take a record whose
    /// size and write time are the file's at its word, so the three have to describe the same bytes.
    /// </summary>
    void give_source_stat(asset_record &record) const {
        if (sourceStat.has_value()) {
            record.sourceSize = sourceStat->size;
            record.sourceWriteTime = static_cast<i64>(sourceStat->writeTimeNanoseconds);
        }
    }
};

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

deleted_source_keeper::deleted_source_keeper() = default;
deleted_source_keeper::~deleted_source_keeper() = default;

asset_database::asset_database(
  core::vfs::file_system &fileSystem,
  importer_registry &importers,
  const asset_type_registry &types,
  core::jobs::job_system *jobs
) :
    mFileSystem(&fileSystem),
    mImporters(&importers),
    mTypes(&types),
    mJobs(jobs) {}

asset_database::~asset_database() {}

/*===========================================================================*/
/*===========================================================================*/
// Setup

core::result<void> asset_database::add_mount(std::string_view mountName, std::string_view rootPath) {
    return add_mount(mountName, rootPath, *mFileSystem, false);
}

core::result<void> asset_database::add_mount(
  std::string_view mountName,
  std::string_view rootPath,
  core::vfs::file_system &fileSystem,
  bool readOnly,
  std::function<meta_access(std::string_view)> pathAccess
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::add_mount is main-thread only");
    if (
      mountName.empty() || mountName.find("://") != std::string_view::npos || mountName.find(
        '/'
      ) != std::string_view::npos
    ) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is not a valid mount name", mountName)
        );
    }
    if (mount_index(mountName).has_value()) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("mount '{}' already exists", mountName));
    }
    const std::unique_lock lock(mMutex);
    mMounts.push_back(asset_mount{
      std::string(mountName), path_utils::normalize(rootPath), &fileSystem, readOnly, std::move(pathAccess)
    });
    return core::status::success();
}

core::result<void> asset_database::open(std::string_view cacheRoot, std::string_view platform) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::open is main-thread only");
    if (platform.empty()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "platform must not be empty");
    }
    mCacheRoot = path_utils::normalize(cacheRoot);
    mPlatform = std::string(platform);
    mCache = std::make_unique<asset_cache>(*mFileSystem, mCacheRoot, mPlatform);

    core::result<void> created = mFileSystem->create_directories(mCacheRoot);
    if (!created.has_value()) {
        mCache.reset();
        return io_error("create cache root", mCacheRoot, created.get_error());
    }

    core::result<void> loaded = load_snapshot();
    if (!loaded.has_value()) {
        CONJURE_LOG_INFO(LOG_ASSETS, "asset database snapshot not used: {}", loaded.get_error().message());
    }
    return core::status::success();
}

/*===========================================================================*/
/*===========================================================================*/
// Scan

core::result<scan_report> asset_database::scan() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::scan is main-thread only");
    return scan_sources();
}

core::result<scan_report> asset_database::scan_sources() {
    CONJURE_TRY(ensure_open());

    scan_report report = {};

    // The previous entries (snapshot or last scan) are looked up by uuid and, for records
    // without a persisted uuid, by path, so hashes, types and graphs survive a rescan.
    std::vector<entry> previous = {};
    if (mCook != nullptr) {
        previous.swap(mEntries);   // a private database, read by this worker alone
    } else {
        const std::shared_lock lock(mMutex);
        previous = mEntries;
    }

    struct scanned_source {
        u32 mountIndex = 0;
        std::string relativePath = {};
        core::vfs::file_stat stat = {};
        meta_access access = meta_access::WRITABLE;
    };
    std::vector<scanned_source> sources = {};
    std::vector<std::string> removals = {};
    auto *local = dynamic_cast<core::vfs::native_file_system *>(mFileSystem);
    for (u32 mountIndex = 0; mountIndex < mMounts.size(); ++mountIndex) {
        const asset_mount &mount = mMounts[mountIndex];
        if (!mount.fileSystem->exists(mount.rootPath)) {
            continue;
        }
        const std::string prefix = mount.rootPath.empty() ? std::string() : mount.rootPath + "/";
        // A mount's root can hold the editor's own files (an assets folder that is the project folder), and the cache
        // (one outside the project is the whole file system): none of them is a source.
        const bool canHoldCache = mount.fileSystem == mFileSystem;
        core::result<void> enumerated = mount.fileSystem->enumerate(
          mount.rootPath,
          core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
          [&](std::string_view path, const core::vfs::file_stat &stat) {
              if (!stat.isRegular || is_meta_path(path)) {
                  return;
              }
              std::string_view relative = path;
              if (core::str::starts_with(relative, prefix)) {
                  relative.remove_prefix(prefix.size());
              }
              if (detail::is_in_state_folder(relative) || (canHoldCache && is_at_or_below(path, mCacheRoot))) {
                  return;
              }
              if (detail::is_temporary_path(path)) {
                  if (mCheckFolderRemovals && local != nullptr && mount.fileSystem == local &&
                    mount.name == "assets" && !mount.readOnly && !local->is_read_only() &&
                    path_utils::filename(path) == "remove.tmp") {
                      const auto parent = path_utils::parent(path);
                      if (detail::is_folder_stage(path_utils::filename(parent)) &&
                        !detail::in_folder_stage(path_utils::parent(parent))) {
                          removals.emplace_back(parent);
                      }
                  }
                  if (is_asset_delete_sibling(path)) {
                      CONJURE_LOG_WARN(
                        LOG_ASSETS,
                        "An interrupted deletion or replacement left '{}'. Check this file before removing it",
                        make_asset_path(mount.name, relative)
                      );
                  }
                  return;
              }
              sources.push_back(scanned_source{mountIndex, std::string(relative), stat, mount.access_for(relative)});
          }
        );
        if (!enumerated.has_value()) {
            return io_error("enumerate mount", mount.rootPath, enumerated.get_error());
        }
    }
    mCheckFolderRemovals = false;
    if (local != nullptr) {
        for (const auto &removal : removals) {
            resume_folder_removal(*local, removal);
        }
    }
    // The walk below gives a uuid to the first source that names it, so its order is the rule for a uuid that
    // no asset is known to have had. The records are put back in path order after the walk.
    std::sort(sources.begin(), sources.end(), [](const scanned_source &a, const scanned_source &b) {
        if (a.mountIndex != b.mountIndex) {
            return a.mountIndex < b.mountIndex;
        }
        return detail::claims_before(a.relativePath, b.relativePath);
    });
    report.filesScanned = static_cast<u32>(sources.size());
    core::flat_hash_set<std::string> scannedPaths = {};
    scannedPaths.reserve(sources.size());
    for (const scanned_source &source : sources) {
        scannedPaths.insert(make_asset_path(mMounts[source.mountIndex].name, source.relativePath));
    }

    std::vector<entry> next = {};
    core::flat_hash_map<asset_id, std::string> claimed = {};   // uuid -> first path that declared it
    std::vector<usize> toHash = {};                             // indices into 'next' (primaries)

    // A read-only mount's committed uuids are what other content references (the engine's default font), so they
    // are claimed before any writable mount's: a project copy of such a file with its meta is the one excluded.
    core::flat_hash_map<asset_id, std::string> readOnlyClaims = {};   // uuid -> asset path, sub path included
    for (const scanned_source &source : sources) {
        const asset_mount &mount = mMounts[source.mountIndex];
        if (source.access != meta_access::READ_ONLY) {
            continue;
        }
        const core::result<asset_meta> declared =
          read_asset_meta(*mount.fileSystem, meta_path_of(file_path_for(source.mountIndex, source.relativePath)));
        if (!declared.has_value()) {
            continue;   // the walk below logs it
        }
        readOnlyClaims.try_emplace(declared.value().id, make_asset_path(mount.name, source.relativePath));
        for (const sub_asset_entry &sub : declared.value().subAssets) {
            readOnlyClaims.try_emplace(sub.id, make_asset_path(mount.name, source.relativePath, sub.subPath));
        }
    }
    // An asset whose uuid a copy took over while the asset was away, and which is back at its path with its own
    // meta, was that asset all along: its record is put back there before the walk, which then leaves the copy
    // out like any copy. Its import is owed, since what is cached, and the side files the record lists, are the
    // copy's. Nothing is given back where the path holds another asset now, or where another asset had it at
    // the last scan and may be the one that is still meant.
    core::flat_hash_map<asset_id, std::string> takenHeldAt = {};   // where the copies had the uuids until now
    for (const taken_uuid &item : mTaken) {
        takenHeldAt.try_emplace(item.id, asset_path_of(item.id).value_or(std::string()));
    }
    for (const taken_uuid &item : std::vector<taken_uuid>(mTaken)) {
        if (!was_uuid_taken_from(item.id, item.originalPath)) {
            continue;   // forgotten in this loop: an asset that lost the uuid earlier has it back
        }
        const std::optional<asset_path_parts> parts = split_asset_path(item.originalPath);
        const std::optional<u32> mountIndex = parts.has_value() ? mount_index(parts->mount) : std::nullopt;
        if (!mountIndex.has_value() || mMounts[*mountIndex].access_for(parts->relativePath) != meta_access::WRITABLE ||
            readOnlyClaims.contains(item.id) ||
            !scannedPaths.contains(item.originalPath)) {
            continue;
        }
        const auto holder = std::find_if(previous.begin(), previous.end(), [&item](const entry &candidate) {
            return candidate.record.id == item.id;
        });
        if (holder == previous.end() || holder->record.is_sub_asset()) {
            continue;
        }
        const std::string relativePath = std::string(parts->relativePath);
        const bool another = std::any_of(previous.begin(), previous.end(), [&](const entry &candidate) {
            return !candidate.record.is_sub_asset() && candidate.record.mountIndex == *mountIndex &&
              candidate.record.relativePath == relativePath && candidate.record.id != item.id &&
              candidate.record.status != asset_record_status::MISSING_SOURCE &&
              !is_transient(candidate.record.status);
        });
        const core::result<asset_meta> meta =
          read_asset_meta(file_system_of(*mountIndex), meta_path_of(file_path_for(*mountIndex, relativePath)));
        if (another || !meta.has_value() || meta.value().id != item.id) {
            continue;
        }
        // The copy can have been renamed since: the first file that carries the uuid is named, if there is one.
        std::string copyPath = {};
        for (const scanned_source &source : sources) {
            std::string path = make_asset_path(mMounts[source.mountIndex].name, source.relativePath);
            if (path == item.originalPath) {
                continue;
            }
            const std::string filePath = file_path_for(source.mountIndex, source.relativePath);
            const core::result<asset_meta> other =
              read_asset_meta(file_system_of(source.mountIndex), meta_path_of(filePath));
            if (other.has_value() && other.value().id == item.id) {
                copyPath = std::move(path);
                break;
            }
        }
        if (copyPath.empty()) {
            CONJURE_LOG_INFO(LOG_ASSETS, "{} is back and is asset {} again", item.originalPath, item.id);
        } else {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", detail::given_back_message(item.originalPath, item.id, copyPath));
        }
        holder->lostSubAsset = true;
        holder->record.sourceHash = 0;   // the copy's
        for (entry &candidate : previous) {
            if (candidate.record.id == item.id || candidate.record.parentId == item.id) {
                candidate.record.mountIndex = *mountIndex;
                candidate.record.relativePath = relativePath;
            }
        }
        forget_taken_uuid(item.id, item.originalPath);   // and what copies of it took from each other later
    }

    core::flat_hash_map<asset_id, usize> previousById = {};
    core::flat_hash_map<std::string, usize> previousByPath = {};
    for (usize index = 0; index < previous.size(); ++index) {
        previousById.try_emplace(previous[index].record.id, index);
        const asset_record &record = previous[index].record;
        previousByPath.try_emplace(
          make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath),
          index
        );
    }

    // The path that owns 'id' when it is not 'assetPath': the first path that declared it in the walk, else a
    // read-only mount's path that declares it.
    auto owner_other_than = [&](const asset_id &id, const std::string &assetPath) -> const std::string * {
        const auto claim = claimed.find(id);
        if (claim != claimed.end()) {
            return &claim->second;
        }
        const auto reserved = readOnlyClaims.find(id);
        if (reserved != readOnlyClaims.end() && reserved->second != assetPath) {
            return &reserved->second;
        }
        return nullptr;
    };

    // A meta this scan created at a path whose asset had a persisted uuid. D1 makes the source a
    // new asset; a .meta lost through version control is the usual cause, so the identity that
    // broke is named after the walk unless its uuid turned up elsewhere (the source moved).
    struct replaced_identity {
        std::string assetPath = {};
        asset_id fresh = {};
        asset_id previous = {};
    };
    std::vector<replaced_identity> replaced = {};

    auto previous_for = [&](const asset_id &id, const std::string &assetPath) -> const entry * {
        const auto byId = previousById.find(id);
        if (byId != previousById.end()) {
            return &previous[byId->second];
        }
        const auto byPath = previousByPath.find(assetPath);
        if (byPath != previousByPath.end()) {
            return &previous[byPath->second];
        }
        return nullptr;
    };

    // True when 'id' belongs to a known primary that has left its old place: its record is
    // MISSING_SOURCE, its source is gone, or the meta there no longer declares the uuid. The meta
    // is read only in that last case, which needs a uuid change at a known path to get here.
    auto moved_here = [&](const asset_id &id, const std::string &assetPath) -> bool {
        const auto known = previousById.find(id);
        if (known == previousById.end()) {
            return false;
        }
        const asset_record &knownRecord = previous[known->second].record;
        const std::string knownPath = make_asset_path(mMounts[knownRecord.mountIndex].name, knownRecord.relativePath);
        if (knownRecord.is_sub_asset() || knownPath == assetPath) {
            return false;
        }
        if (knownRecord.status == asset_record_status::MISSING_SOURCE || !scannedPaths.contains(knownPath)) {
            return true;
        }
        const std::string knownMeta = meta_path_of(file_path_for(knownRecord.mountIndex, knownRecord.relativePath));
        const core::result<asset_meta> declared =
          read_asset_meta(file_system_of(knownRecord.mountIndex), knownMeta);
        return !declared.has_value() || declared.value().id != id;
    };

    // A uuid in a sub-asset entry stays with the asset that had it before this scan, while that asset's source
    // is still there and its meta still holds the uuid. The walk's order alone would give it to whichever meta
    // is read first, and a copy with a shorter name ("bot.ta" beside "robot.ta") is read before the original:
    // its import would then write the original's cached file (A9-4). The owner's meta is read here only when
    // another source names the uuid.
    struct declared_meta {
        u32 mountIndex = 0;
        std::string relativePath = {};
        std::vector<sub_asset_entry> subAssets = {};
        bool unreadable = false;   // the meta is there but cannot be read: what the records say still holds
        bool knownCopy = false;    // the last scan left this file out as a copy
    };
    auto declared_by = [&](u32 mountIndex, const std::string &relativePath) -> std::optional<asset_meta> {
        core::result<asset_meta> declared =
          read_asset_meta(file_system_of(mountIndex), meta_path_of(file_path_for(mountIndex, relativePath)));
        return declared.has_value() ? std::optional<asset_meta>(std::move(declared).value()) : std::nullopt;
    };
    // True for a file the scan before this one left out as a copy of 'uuid' (its record is saved in the snapshot),
    // or that add_file() has refused as one since. The asset can have been moved to the place of that copy, which
    // nobody has seen go: then the file there is not the one that was left out, but the one the asset's record
    // was imported from. (A copy that was saved, or written anew by a branch switch, is a copy still.)
    auto known_copy = [&](const scanned_source &source, const asset_id &uuid) -> bool {
        const std::string assetPath = make_asset_path(mMounts[source.mountIndex].name, source.relativePath);
        std::optional<left_out_file> leftOut = std::nullopt;
        if (const auto refused = mLeftOut.find(assetPath); refused != mLeftOut.end()) {
            leftOut = refused->second;
        } else if (const auto before = previousByPath.find(assetPath); before != previousByPath.end() &&
                   previous[before->second].record.status == asset_record_status::DUPLICATE_UUID) {
            const asset_record &record = previous[before->second].record;
            leftOut = left_out_file{record.sourceSize, record.sourceWriteTime};
        }
        if (!leftOut.has_value()) {
            return false;
        }
        const u64 size = source.stat.size;
        const i64 writeTime = static_cast<i64>(source.stat.writeTimeNanoseconds);
        const auto asset = previousById.find(uuid);
        const bool isAsset = asset != previousById.end() && previous[asset->second].record.sourceSize == size &&
          previous[asset->second].record.sourceWriteTime == writeTime;
        return !isAsset || (leftOut->size == size && leftOut->writeTime == writeTime);
    };
    // Where every primary uuid is declared now, for an owner that left its old path (moved with its meta while
    // the editor was closed). Of several files that declare one uuid, a file that was not known as a copy comes
    // before one that was, and the claim order decides among equals. Built on first use, because it reads every
    // meta once more.
    std::optional<core::flat_hash_map<asset_id, declared_meta>> declaredNow = std::nullopt;
    auto declared_now = [&]() -> const core::flat_hash_map<asset_id, declared_meta> & {
        if (declaredNow.has_value()) {
            return *declaredNow;
        }
        declaredNow.emplace();
        for (const scanned_source &source : sources) {
            std::optional<asset_meta> meta = declared_by(source.mountIndex, source.relativePath);
            if (!meta.has_value()) {
                continue;
            }
            declared_meta declared = declared_meta{source.mountIndex, source.relativePath, std::move(meta->subAssets)};
            declared.knownCopy = known_copy(source, meta->id);
            const auto first = declaredNow->find(meta->id);
            if (first == declaredNow->end()) {
                declaredNow->try_emplace(meta->id, std::move(declared));
            } else if (first->second.knownCopy && !declared.knownCopy) {
                first->second = std::move(declared);
            }
        }
        return *declaredNow;
    };
    // True when a file that was not known as a copy declares 'id' as its own now. Asked for a uuid whose path
    // holds a meta that declares another: the asset was moved with its meta, and something else is at its path.
    auto moved_elsewhere = [&](const asset_id &id) -> bool {
        const auto found = declared_now().find(id);
        return found != declared_now().end() && !found->second.knownCopy;
    };
    core::flat_hash_map<asset_id, std::optional<declared_meta>> ownersNow = {};   // by primary uuid, on demand
    auto owner_now = [&](const asset_record &owner) -> const declared_meta * {
        auto known = ownersNow.find(owner.id);
        if (known != ownersNow.end()) {
            return known->second.has_value() ? &*known->second : nullptr;
        }
        std::optional<declared_meta> now = std::nullopt;
        const std::string ownerPath = make_asset_path(mMounts[owner.mountIndex].name, owner.relativePath);
        if (scannedPaths.contains(ownerPath)) {
            core::result<asset_meta> meta = read_asset_meta(
              file_system_of(owner.mountIndex),
              meta_path_of(file_path_for(owner.mountIndex, owner.relativePath))
            );
            if (!meta.has_value()) {
                // A meta that is there but cannot be read (the markers of a merge conflict) gives nothing away:
                // one bad merge would otherwise hand the asset's sub-assets to a copy for good.
                if (!meta.get_error().is(assets_error::NOT_FOUND)) {
                    now = declared_meta{owner.mountIndex, owner.relativePath, {}, true};
                }
            } else if (meta.value().id == owner.id ||
                       (owner.status != asset_record_status::MISSING_SOURCE &&
                        !moved_here(meta.value().id, ownerPath) && !moved_elsewhere(owner.id))) {
                // (A top uuid edited by hand is refused by the walk, which keeps the asset's own, unless
                // another file declares that uuid: then the asset moved, and a new one is at its path.)
                now = declared_meta{owner.mountIndex, owner.relativePath, std::move(meta.value().subAssets)};
            }
        }
        if (!now.has_value()) {
            const auto moved = declared_now().find(owner.id);
            if (moved != declared_now().end()) {
                now = moved->second;
            }
        }
        known = ownersNow.try_emplace(owner.id, std::move(now)).first;
        return known->second.has_value() ? &*known->second : nullptr;
    };
    // The sub-asset (or asset) that had 'id' before this scan and keeps it, when that is not 'source' itself.
    auto previous_owner = [&](const asset_id &id, const asset_id &source, const std::string &sourcePath)
      -> std::optional<std::string> {
        const auto known = previousById.find(id);
        if (known == previousById.end()) {
            return std::nullopt;
        }
        const asset_record &knownRecord = previous[known->second].record;
        const asset_id ownerId = knownRecord.is_sub_asset() ? knownRecord.parentId : knownRecord.id;
        const auto ownerAt = previousById.find(ownerId);
        if (ownerId == source || ownerAt == previousById.end()) {
            return std::nullopt;
        }
        const asset_record &owner = previous[ownerAt->second].record;
        const declared_meta *now = is_transient(owner.status) ? nullptr : owner_now(owner);
        if (now == nullptr) {
            return std::nullopt;   // its source is gone, or its meta declares another asset now
        }
        const std::string &ownerMount = mMounts[now->mountIndex].name;
        if (make_asset_path(ownerMount, now->relativePath) == sourcePath) {
            return std::nullopt;   // this very file, which had another uuid before
        }
        if (now->unreadable) {
            return make_asset_path(ownerMount, now->relativePath, knownRecord.subPath);   // as its record says
        }
        if (!knownRecord.is_sub_asset()) {
            return make_asset_path(ownerMount, now->relativePath);
        }
        for (const sub_asset_entry &held : now->subAssets) {
            if (held.id == id) {
                return make_asset_path(ownerMount, now->relativePath, held.subPath);
            }
        }
        return std::nullopt;   // its meta gave the uuid up
    };
    core::flat_hash_map<asset_id, sub_asset_claim> subAssetClaims = {};   // becomes mSubAssetClaims
    core::flat_hash_map<std::string, left_out_file> leftOutCopies = {};
    core::flat_hash_set<asset_id> reclaimedSources = {};
    core::flat_hash_set<asset_id> reclaimedBlobs = {};

    usize processed = 0;
    for (const scanned_source &source : sources) {
        if (mCook != nullptr && !mCook->next(cook_part::SCANNING, processed++, sources.size())) {
            return core::error(core::error_code::CANCELLED, "stopped scanning assets");
        }
        const asset_mount &mount = mMounts[source.mountIndex];
        const std::string filePath = file_path_for(source.mountIndex, source.relativePath);
        const std::string metaPath = meta_path_of(filePath);
        const std::string assetPath = make_asset_path(mount.name, source.relativePath);

        entry primary = {};
        primary.record.mountIndex = source.mountIndex;
        primary.record.relativePath = source.relativePath;
        primary.record.displayName = std::string(path_utils::stem(source.relativePath));
        primary.record.sourceSize = source.stat.size;
        primary.record.sourceWriteTime = static_cast<i64>(source.stat.writeTimeNanoseconds);

        core::result<asset_meta> metaRead = read_asset_meta(*mount.fileSystem, metaPath);
        std::optional<asset_meta> meta = std::nullopt;
        bool metaCreated = false;
        if (metaRead.has_value()) {
            meta = std::move(metaRead).value();
        } else if (mount.readOnly) {
            // Every file of a read-only mount ships with its meta: one missing or unreadable is a build fault,
            // never a write.
            CONJURE_LOG_ERROR(
              LOG_ASSETS,
              "{}: the meta '{}' of the read-only mount '{}' cannot be used: {}",
              assetPath,
              metaPath,
              mount.name,
              metaRead.get_error().message()
            );
        } else if (source.access == meta_access::READ_ONLY) {
            // An external plugin may carry an unimportable file such as a README without a sidecar.
            CONJURE_LOG_WARN(LOG_ASSETS, "{}: {}", assetPath, metaRead.get_error().message());
        } else if (metaRead.get_error().is(assets_error::NOT_FOUND) &&
                   !first_unportable_name(source.relativePath).empty()) {
            // Put here outside the editor, on a platform that takes the name. It gets no meta: the project
            // would not open on a platform that cannot hold the name. The file system refuses most such metas
            // anyway, with a line about the meta's name; this one names the file and says what to do.
            const std::string_view name = first_unportable_name(source.relativePath);
            const bool isFolder = name.data() + name.size() != source.relativePath.data() + source.relativePath.size();
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "{}; rename the {} to make it an asset",
              not_portable(assetPath, name).message(),
              isFolder ? "folder" : "file"
            );
        } else if (metaRead.get_error().is(assets_error::NOT_FOUND)) {
            asset_meta fresh = {};
            fresh.id = asset_id::generate();
            const asset_importer *importer = mImporters->find_for_path(source.relativePath);
            if (importer != nullptr) {
                fresh.importerId = std::string(importer->id());
                fresh.importerVersion = importer->version();
                fresh.settings = importer->default_settings();
            }
            core::result<void> written = write_asset_meta(*mount.fileSystem, metaPath, fresh);
            if (written.has_value()) {
                ++report.metasCreated;
                metaCreated = true;
                if (source.access == meta_access::CREATE_MISSING && importer != nullptr) {
                    mNewLinkedMetas.insert_or_assign(assetPath, serialize_asset_meta(fresh));
                }
                const auto lost = previousByPath.find(assetPath);
                if (lost != previousByPath.end()) {
                    const asset_record &previousRecord = previous[lost->second].record;
                    if (!is_transient(previousRecord.status) &&
                        previousRecord.status != asset_record_status::MISSING_SOURCE) {
                        replaced.push_back(replaced_identity{assetPath, fresh.id, previousRecord.id});
                    }
                }
                meta = std::move(fresh);
            } else {
                // A read-only meta, folder or file system degrades this record only (design section
                // 6); its meta is still missing, so a later scan tries the write again.
                CONJURE_LOG_WARN(LOG_ASSETS, "{}: cannot write its meta: {}", assetPath, written.get_error().message());
            }
        } else {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}: {}", assetPath, metaRead.get_error().message());
        }
        if (!meta.has_value()) {
            const entry *old = previous_for(asset_id(), assetPath);
            const bool keepTransient = old != nullptr && old->record.status == asset_record_status::META_INVALID;
            primary.record.id = keepTransient ? old->record.id : transient_id();
            primary.record.status = asset_record_status::META_INVALID;
            ++report.invalidMetas;
            next.push_back(std::move(primary));
            continue;
        }

        // A uuid edited by hand in an existing meta would orphan every reference: the in-memory
        // uuid is kept and the file is left alone for the user to fix. Three cases are not edits
        // (D1, the meta is the identity): a meta this scan created is a new asset, the uuid of
        // a known asset whose source or meta left its old place is that asset moved here, and a
        // path whose asset is declared by another file now holds a new asset. The last is what
        // a pull leaves that moved an asset and put a different file, with its own meta, where
        // it was: the old asset keeps its uuid at its new place, and this one inherits nothing.
        const auto previousAtPath = previousByPath.find(assetPath);
        bool replacesMoved = false;
        if (previousAtPath != previousByPath.end() && !metaCreated) {
            const asset_record &oldRecord = previous[previousAtPath->second].record;
            const bool persistedId = !is_transient(oldRecord.status) &&
              oldRecord.status != asset_record_status::MISSING_SOURCE;
            if (persistedId && oldRecord.id != meta->id && !moved_here(meta->id, assetPath)) {
                replacesMoved = moved_elsewhere(oldRecord.id);
                if (!replacesMoved) {
                    CONJURE_LOG_ERROR(
                      LOG_ASSETS,
                      "{}: meta uuid changed from {} to {}; keeping {}",
                      assetPath,
                      oldRecord.id,
                      meta->id,
                      oldRecord.id
                    );
                    meta->id = oldRecord.id;
                }
            }
        }

        const std::string *owner = owner_other_than(meta->id, assetPath);
        // A source copied together with its meta, which is what a file manager does, declares the uuid of the
        // asset it was copied from. The asset that had the uuid before this scan keeps it while a source is at
        // its path and its meta still declares it, whichever of the two is asked first: what refers to the
        // original keeps resolving, and the copy is the one excluded. An asset whose source has left its path
        // keeps nothing: the file that carries its uuid now is that asset, moved. Of two such files, one that
        // the last scan left out as a copy loses against one it did not know (an old backup copy would
        // otherwise become the asset because its name is the shorter one), and the claim order decides between
        // equals. Nor does a path whose meta this scan had to write keep anything: what is there is a new
        // asset (D1). A read-only mount's source is not asked: its uuids come first whoever had them. The
        // owner's meta is read only for a uuid known at another path.
        std::optional<std::string> keptAt = std::nullopt;
        const bool asks = owner == nullptr && !readOnlyClaims.contains(meta->id);   // a reserved uuid is its own
        const auto prior = asks ? previousById.find(meta->id) : previousById.end();
        if (prior != previousById.end()) {
            const asset_record &priorRecord = previous[prior->second].record;
            const bool primaryRecord = !priorRecord.is_sub_asset();
            const bool sameFile = primaryRecord && priorRecord.mountIndex == source.mountIndex &&
              priorRecord.relativePath == source.relativePath;
            const std::string &priorMount = mMounts[priorRecord.mountIndex].name;
            const bool gone = primaryRecord && !sameFile &&
              !scannedPaths.contains(make_asset_path(priorMount, priorRecord.relativePath));
            const auto renewed = [&meta](const replaced_identity &lost) {
                return lost.previous == meta->id;
            };
            if (!sameFile && !gone && std::none_of(replaced.begin(), replaced.end(), renewed)) {
                keptAt = previous_owner(meta->id, asset_id(), assetPath);
                owner = keptAt.has_value() ? &*keptAt : nullptr;
            } else if (gone && known_copy(source, meta->id)) {
                const auto first = declared_now().find(meta->id);
                if (first != declared_now().end() && !first->second.knownCopy) {
                    keptAt = make_asset_path(mMounts[first->second.mountIndex].name, first->second.relativePath);
                    owner = &*keptAt;
                }
            }
        }
        if (owner != nullptr) {
            const entry *old = previous_for(asset_id(), assetPath);
            const bool keepTransient = old != nullptr && old->record.status == asset_record_status::DUPLICATE_UUID;
            primary.record.id = keepTransient ? old->record.id : transient_id();
            primary.record.status = asset_record_status::DUPLICATE_UUID;
            primary.record.importerId = meta->importerId;
            std::string warning =
              std::format("{} declares uuid {} already owned by {}; excluded", assetPath, meta->id, *owner);
            if (mount.name == "assets" && owner->starts_with("modules://") && readOnlyClaims.contains(meta->id)) {
                warning += std::format(
                  ". Scenes that use this id now show the plugin version. Delete {} to give the copy an id of its own."
                  " Then select the copy again in your scenes.",
                  metaPath
                );
                report.copyWarnings.emplace_back(primary.record.id, warning);
            }
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", warning);
            leftOutCopies.try_emplace(
              assetPath,
              left_out_file{primary.record.sourceSize, primary.record.sourceWriteTime, meta->id}
            );
            ++report.duplicateUuids;
            next.push_back(std::move(primary));
            continue;
        }
        claimed.try_emplace(meta->id, assetPath);
        if (prior != previousById.end() && known_copy(source, meta->id)) {
            // A known copy is the asset now, because the asset's own file is away. It is noted, as the hot reload
            // controller notes it, so that the asset takes its uuid back when it returns to its path.
            const asset_record &before = previous[prior->second].record;
            const std::string beforePath = make_asset_path(mMounts[before.mountIndex].name, before.relativePath);
            if (!before.is_sub_asset() && beforePath != assetPath && !scannedPaths.contains(beforePath)) {
                note_taken_uuid(meta->id, beforePath);
            }
        }

        // The importer named in the meta wins; a meta without one picks up an importer that was
        // registered since it was written.
        const asset_importer *importer = meta->importerId.empty() ? nullptr : mImporters->find(meta->importerId);
        if (importer == nullptr && mount.readOnly) {
            CONJURE_LOG_ERROR(
              LOG_ASSETS,
              "{}: the meta '{}' of the read-only mount '{}' {}",
              assetPath,
              metaPath,
              mount.name,
              meta->importerId.empty()
                ? std::string("names no importer")
                : std::format("names importer '{}', which is not registered", meta->importerId)
            );
        } else if (importer == nullptr && meta->importerId.empty() && source.access == meta_access::WRITABLE) {
            importer = mImporters->find_for_path(source.relativePath);
            if (importer != nullptr) {
                asset_meta pinned = *meta;
                pinned.importerId = std::string(importer->id());
                pinned.importerVersion = importer->version();
                pinned.settings = importer->default_settings();
                core::result<void> written = write_asset_meta(*mount.fileSystem, metaPath, pinned);
                if (written.has_value()) {
                    *meta = std::move(pinned);
                } else {
                    // import() takes the importer from the meta on disk, which still names none:
                    // the record says so (NO_IMPORTER) until a later scan records it.
                    CONJURE_LOG_WARN(
                      LOG_ASSETS,
                      "{}: cannot record importer {} in its meta: {}",
                      assetPath,
                      importer->id(),
                      written.get_error().message()
                    );
                    importer = nullptr;
                }
            }
        }

        primary.record.id = meta->id;
        primary.record.importerId = meta->importerId;
        primary.record.importerVersion = importer != nullptr ? importer->version() : meta->importerVersion;
        primary.record.settingsHash = canonical_settings_hash(meta->settings.root());
        primary.record.status = importer != nullptr ? asset_record_status::OK : asset_record_status::NO_IMPORTER;
        if (importer == nullptr) {
            ++report.missingImporters;
        }

        // A new asset at a reused path inherits nothing from the asset that used the path before.
        const entry *old = metaCreated || replacesMoved ? nullptr : previous_for(meta->id, assetPath);
        // A plugin reclaiming its id may have different bytes even if the copy has the same size and timestamp.
        // Never reuse the copy's import, dependencies or part records for the plugin.
        const bool reclaimed = !mount.readOnly && source.access == meta_access::READ_ONLY && old != nullptr &&
          (old->record.mountIndex != source.mountIndex || old->record.relativePath != source.relativePath);
        if (reclaimed) {
            reclaimedSources.insert(meta->id);
            reclaimedBlobs.insert(meta->id);
            old = nullptr;
        }
        const bool primaryImported = old != nullptr && old->record.type != asset_type_id::INVALID;
        bool needsHash = true;
        if (old != nullptr) {
            primary.record.type = old->record.type;
            primary.record.payloadHash = old->record.payloadHash;
            primary.record.sourceHash = old->record.sourceHash;
            primary.dependencies = old->dependencies;
            primary.sideFiles = old->sideFiles;
            if (old->record.id == meta->id) {
                primary.importAttempt = old->importAttempt;
                primary.lastImport = old->lastImport;
            }
            primary.forceReimport = old->forceReimport ||
              (primaryImported && old->record.importerId != primary.record.importerId);
            primary.lostSubAsset = old->lostSubAsset;
            if (primary.record.status == asset_record_status::OK && status_from_previous_import(old->record.status)) {
                primary.record.status = old->record.status;
            }
            // The (size, write time) fast path covers the source file only; a source with side
            // files is always re-hashed because their changes are invisible in its own stat.
            // A copy at another path can have the same size and time but different contents.
            const bool unchanged = old->record.mountIndex == source.mountIndex &&
              old->record.relativePath == source.relativePath && old->record.sourceSize == primary.record.sourceSize &&
              old->record.sourceWriteTime == primary.record.sourceWriteTime && old->record.sourceHash != 0 &&
              old->record.status != asset_record_status::MISSING_SOURCE && old->sideFiles.empty();
            needsHash = !unchanged;
        } else {
            ++report.recordsAdded;
        }

        const usize primaryIndex = next.size();
        next.push_back(std::move(primary));
        if (needsHash) {
            toHash.push_back(primaryIndex);
        }

        const auto add_sub_record = [&](const sub_asset_entry &sub, const entry *oldSub) {
            entry subEntry = {};
            subEntry.record.id = sub.id;
            subEntry.record.parentId = meta->id;
            subEntry.record.mountIndex = source.mountIndex;
            subEntry.record.relativePath = source.relativePath;
            subEntry.record.subPath = sub.subPath;
            subEntry.record.importerId = next[primaryIndex].record.importerId;
            subEntry.record.importerVersion = next[primaryIndex].record.importerVersion;
            subEntry.record.settingsHash = next[primaryIndex].record.settingsHash;
            subEntry.record.sourceSize = source.stat.size;
            subEntry.record.sourceWriteTime = next[primaryIndex].record.sourceWriteTime;
            subEntry.record.status = next[primaryIndex].record.status;
            subEntry.record.displayName = std::string(path_utils::filename(sub.subPath));
            if (oldSub != nullptr) {
                subEntry.record.type = oldSub->record.type;
                subEntry.record.payloadHash = oldSub->record.payloadHash;
                if (!oldSub->record.displayName.empty()) {
                    subEntry.record.displayName = oldSub->record.displayName;
                }
                subEntry.dependencies = oldSub->dependencies;
            }
            subEntry.record.sourceHash = next[primaryIndex].record.sourceHash;
            next.push_back(std::move(subEntry));
        };

        bool contested = false;   // another holder of a uuid kept an entry of this meta out
        std::vector<const sub_asset_entry *> claimedOnly = {};   // entries that got a claim and no record
        core::flat_hash_map<asset_id, std::string_view> ownEntries = {};   // uuid -> its first sub path in this meta
        for (const sub_asset_entry &sub : meta->subAssets) {
            const auto [own, firstOfItsUuid] = ownEntries.try_emplace(sub.id, sub.subPath);
            if (!firstOfItsUuid && own->second == sub.subPath) {
                continue;   // the same entry twice (a merge that kept both sides) is one entry
            }
            const std::string subAssetPath = make_asset_path(mount.name, source.relativePath, sub.subPath);
            std::optional<std::string> keptBy = std::nullopt;
            if (const std::string *claimedBy = owner_other_than(sub.id, subAssetPath); claimedBy != nullptr) {
                keptBy = *claimedBy;
            } else if (!readOnlyClaims.contains(sub.id)) {
                // (A uuid this read-only source reserved is its own whoever had it before: the asset that had
                // it is the one excluded when the walk reaches it.)
                keptBy = previous_owner(sub.id, meta->id, assetPath);
            }
            if (keptBy.has_value()) {
                CONJURE_LOG_WARN(LOG_ASSETS, "{} duplicates uuid {} of {}; excluded", subAssetPath, sub.id, *keptBy);
                ++report.duplicateUuids;
                contested = true;
                // A source whose record this was until now loses it without a word: its other cached files are
                // still good, so nothing would import it. The same holds for a source that was missing and is
                // back, whose sub-asset another asset took meanwhile. It is marked, and its next import says who
                // has the uuid. A source that was never imported is imported anyway. A uuid the meta itself
                // repeats is with this asset still: nothing was lost, and its import is refused when it is next
                // asked for.
                const auto had = previousById.find(sub.id);
                const bool hadRecord = had != previousById.end() && previous[had->second].record.parentId == meta->id;
                const bool cameBack = old != nullptr && old->record.status == asset_record_status::MISSING_SOURCE;
                const bool anothers = firstOfItsUuid && sub.id != meta->id;
                if (anothers && (hadRecord || cameBack)) {
                    next[primaryIndex].lostSubAsset = true;
                }
                continue;
            }
            claimed.try_emplace(sub.id, subAssetPath);
            if (reclaimed) {
                reclaimedBlobs.insert(sub.id);
            }

            // The meta is append-only, the record table is not: a sub-asset the importer dropped
            // at its last import has neither a record nor a blob, and gets neither back until an
            // import produces it again. A fresh clone (no previous primary) creates every one.
            // Its uuid is still this asset's: without a record to say so, the claim is kept for import().
            // (A new asset at the path of one that moved takes nothing from the sub-assets that were there.)
            const entry *oldSub = replacesMoved || reclaimed ? nullptr : previous_for(sub.id, subAssetPath);
            if (oldSub == nullptr && primaryImported && !mCache->contains(sub.id)) {
                if (subAssetClaims.try_emplace(sub.id, sub_asset_claim{meta->id}).second) {
                    claimedOnly.push_back(&sub);
                }
                continue;
            }
            add_sub_record(sub, oldSub);
        }
        // An import that was refused or failed, at a source imported before, with no uuid contested now. The
        // refusal cleared the mark above when it said who had the uuid. If the cause has gone since (the copy
        // was deleted, or its meta repaired), nothing else would ask for the import that brings the sub-asset
        // back: the source's own cached files are still good.
        if (!contested && primaryImported && old->record.status == asset_record_status::IMPORT_FAILED) {
            next[primaryIndex].lostSubAsset = true;
            // A sub-asset with a claim and no record is unknown to the dependency graph. An export whose scene
            // names it would never come from there to this source, and would leave it out of the pack without
            // a word. A record with no type yet leads it here: the import that follows gives the record its
            // type, or drops it when the importer no longer makes the sub-asset, and a failed one fails the
            // export.
            for (const sub_asset_entry *sub : claimedOnly) {
                subAssetClaims.erase(sub->id);
                add_sub_record(*sub, nullptr);
            }
        }
    }
    const usize walked = next.size();

    for (const replaced_identity &item : replaced) {
        if (!claimed.contains(item.previous)) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "{}: its .meta was missing, so it is a new asset {}; {} is now MISSING_SOURCE and references to "
              "it break",
              item.assetPath,
              item.fresh,
              item.previous
            );
        }
    }

    // Sources that disappeared keep their records as MISSING_SOURCE so loaded payloads and
    // references stay meaningful.
    u32 ownRecordsDropped = 0;
    for (const entry &old : previous) {
        if (!reclaimedSources.empty() && reclaimedSources.contains(old.record.parentId)) {
            reclaimedBlobs.insert(old.record.id);
        }
        if (claimed.contains(old.record.id)) {
            continue;
        }
        if (is_transient(old.record.status)) {
            continue;   // transient records are rebuilt from the files that exist
        }
        if (is_editor_source(old.record.mountIndex, old.record.relativePath)) {
            // A snapshot from before the editor's own files were skipped holds them as records. They never were
            // sources, so they go instead of staying as missing ones.
            ++ownRecordsDropped;
            continue;
        }
        entry missing = old;
        if (missing.record.status != asset_record_status::MISSING_SOURCE) {
            ++report.recordsRemoved;
        }
        missing.record.status = asset_record_status::MISSING_SOURCE;
        next.push_back(std::move(missing));
    }
    if (ownRecordsDropped != 0) {
        CONJURE_LOG_INFO(
          LOG_ASSETS,
          "dropped {} record(s) of the editor's own files (in the import cache or a folder {})",
          ownRecordsDropped,
          detail::STATE_FOLDER
        );
    }

    // Even a failed first import can serve a cached blob. A plugin taking its id back cannot use the
    // displaced copy's bytes. Include parts that only the old records or only the new meta know about.
    for (const asset_id &id : reclaimedBlobs) {
        const auto removed = mCache->remove(id);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", removed.get_error().message());
        }
    }

    // Hash changed sources (plus their side files); jobs when a job system is available.
    report.hashed = static_cast<u32>(toHash.size());
    const std::function<void(usize)> hashOne = [&](usize position) {
        entry &target = next[toHash[position]];
        target.record.sourceHash = hash_source(target.record.mountIndex, target.record.relativePath, target.sideFiles);
    };
    if (mCook != nullptr) {
        if (!run_cook_jobs(*mCook, cook_part::SCANNING, mJobs, toHash.size(), hashOne)) {
            return core::error(core::error_code::CANCELLED, "stopped hashing assets");
        }
    } else if (mJobs != nullptr && toHash.size() > 1) {
        mJobs->parallel_for(toHash.size(), hashOne);
    } else {
        for (usize position = 0; position < toHash.size(); ++position) {
            hashOne(position);
        }
    }
    // Path order again for what the walk made (a source's records are neighbours, the primary first), so the
    // order of the table does not depend on which source was asked first.
    const auto walkedEnd = next.begin() + static_cast<std::ptrdiff_t>(walked);
    std::stable_sort(next.begin(), walkedEnd, [](const entry &a, const entry &b) {
        if (a.record.mountIndex != b.record.mountIndex) {
            return a.record.mountIndex < b.record.mountIndex;
        }
        return a.record.relativePath < b.record.relativePath;
    });
    core::flat_hash_map<asset_id, usize> primaryIndex = {};
    for (usize index = 0; index < next.size(); ++index) {
        if (!next[index].record.is_sub_asset()) {
            primaryIndex.try_emplace(next[index].record.id, index);
        }
    }
    for (entry &item : next) {
        if (!item.record.is_sub_asset()) {
            continue;
        }
        const auto parent = primaryIndex.find(item.record.parentId);
        if (parent != primaryIndex.end()) {
            item.record.sourceHash = next[parent->second].record.sourceHash;
        }
    }

    {
        const std::unique_lock lock(mMutex);
        mEntries = std::move(next);
        rebuild_indexes_locked();
        rebuild_graphs_locked();
        detect_cycles_locked();
    }
    mSubAssetClaims = std::move(subAssetClaims);
    mLeftOut = std::move(leftOutCopies);
    // A taken uuid without a record was deleted, and one whose asset is at its old path is where it belongs.
    std::erase_if(mTaken, [this](const taken_uuid &item) { return !contains(item.id); });
    for (const taken_uuid &item : std::vector<taken_uuid>(mTaken)) {
        if (asset_path_of(item.id) == std::optional<std::string>(item.originalPath)) {
            forget_taken_uuid(item.id, item.originalPath);
        }
    }
    end_taken_uuids(takenHeldAt);
    recompute_stale();
    report.stale = stale_ids();

    core::result<u32> temporaries = mCache->remove_temporaries();
    if (!temporaries.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", temporaries.get_error().message());
    }
    // Let the import that reports a lost sub-asset save the new ownership. An intervening edit or cache
    // repair saves the outstanding import too, so the next start still reports the conflict.
    core::result<void> saved = owes_refusal() ? core::status::success() : persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    CONJURE_LOG_INFO(
      LOG_ASSETS,
      "scanned {} source(s): {} added, {} missing, {} meta(s) created, {} stale",
      report.filesScanned,
      report.recordsAdded,
      report.recordsRemoved,
      report.metasCreated,
      report.stale.size()
    );
    return report;
}

std::vector<asset_id> asset_database::stale_ids() const {
    const std::shared_lock lock(mMutex);
    std::vector<asset_id> stale = {};
    for (const entry &item : mEntries) {
        if (item.stale && !item.record.is_sub_asset()) {
            stale.push_back(item.record.id);
        }
    }
    return stale;
}

bool asset_database::is_stale(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found != nullptr && found->record.is_sub_asset()) {
        found = find_entry_locked(found->record.parentId);
    }
    return found != nullptr && found->stale;
}

core::result<void> asset_database::request_cache_repair(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::request_cache_repair is main-thread only");
    CONJURE_TRY(ensure_open());
    entry *primary = nullptr;
    bool wasStale = false;
    {
        const std::unique_lock lock(mMutex);
        primary = find_entry_locked(id);
        if (primary != nullptr && primary->record.is_sub_asset()) {
            primary = find_entry_locked(primary->record.parentId);
        }
        if (primary == nullptr || primary->forceReimport || primary->record.type == asset_type_id::INVALID ||
            is_transient(primary->record.status) || primary->record.status == asset_record_status::MISSING_SOURCE) {
            return core::status::success();
        }
        wasStale = primary->stale;
        primary->forceReimport = true;
        primary->stale = true;
    }
    // Closing before the deferred import skips the normal snapshot write. Save the repair now.
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        // Only the main thread can change the entries. Keep any independent reason for an import.
        const std::unique_lock lock(mMutex);
        primary->forceReimport = false;
        primary->stale = wasStale;
    }
    return saved;
}

/*===========================================================================*/
/*===========================================================================*/
// Import

core::result<import_report> asset_database::import_stale(core::jobs::job_system &jobs) {
    const std::vector<asset_id> stale = stale_ids();
    return import(stale, jobs);
}

core::result<import_report> asset_database::import(std::span<const asset_id> ids, core::jobs::job_system &jobs) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::import is main-thread only");
    return import_sources(ids, jobs, false);
}

core::result<import_report> asset_database::import_sources(
  std::span<const asset_id> ids,
  core::jobs::job_system &jobs,
  bool deferred
) {
    CONJURE_TRY(ensure_open());
    CONJURE_ASSERT(!mImporting, "an import was started from inside an import");
    mImporting = true;
    core::result<import_report> report = run_import(ids, jobs, deferred);
    mImporting = false;
    note_deferred(report.has_value() ? report.value() : import_report());   // an error took them off the list too
    return report;
}

core::result<import_report> asset_database::run_import(
  std::span<const asset_id> ids,
  core::jobs::job_system &jobs,
  bool deferred
) {
    import_report report = {};
    std::vector<source_job> sourceJobs = {};
    {
        const std::shared_lock lock(mMutex);
        core::flat_hash_set<asset_id> seen = {};
        for (const asset_id &requested : ids) {
            // Off the list whatever it is by now, a record or none, so that the list always ends.
            mDeferred.erase(requested);
            const entry *found = find_entry_locked(requested);
            if (found == nullptr) {
                ++report.sourcesSkipped;
                continue;
            }
            if (found->record.is_sub_asset()) {
                found = find_entry_locked(found->record.parentId);
                if (found == nullptr) {
                    ++report.sourcesSkipped;
                    continue;
                }
            }
            mDeferred.erase(found->record.id);   // tried now, whatever comes of it
            if (!seen.insert(found->record.id).second) {
                continue;
            }
            if (status_blocks_import(found->record.status)) {
                ++report.sourcesSkipped;
                continue;
            }

            source_job job = {};
            job.entryIndex = static_cast<usize>(found - mEntries.data());
            job.id = found->record.id;
            job.mountIndex = found->record.mountIndex;
            job.relativePath = found->record.relativePath;
            job.access = mMounts[job.mountIndex].access_for(job.relativePath);
            job.assetPath = make_asset_path(mMounts[found->record.mountIndex].name, found->record.relativePath);
            job.filePath = file_path_for(found->record.mountIndex, found->record.relativePath);
            sourceJobs.push_back(std::move(job));
        }
    }
    if (sourceJobs.empty()) {
        // Nothing to import (nothing was stale, or the ids are unknown or cannot import): the records, the
        // import log and the snapshot stay as they are.
        return report;
    }

    // Metas are read on the main thread: a write_meta() after the merge must see the same table.
    // The importer named in the meta is authoritative (design 3.7: an importer change in the meta
    // marks the owner dirty), so it is resolved here rather than taken from the record.
    core::flat_hash_map<std::string, core::json::document> schemas = {};
    for (source_job &job : sourceJobs) {
        core::result<asset_meta> meta =
          read_asset_meta(file_system_of(job.mountIndex), meta_path_of(job.filePath));
        if (!meta.has_value()) {
            job.failure = meta.get_error();
            continue;
        }
        job.meta = std::move(meta).value();
        job.subAssets = std::make_unique<sub_asset_table>(job.meta.subAssets);
        job.importer = job.meta.importerId.empty() ? nullptr : mImporters->find(job.meta.importerId);
        if (job.importer == nullptr) {
            job.failure = core::make_error(
              assets_error::NO_IMPORTER,
              std::format("importer '{}' named by the meta is not registered", job.meta.importerId)
            );
            continue;
        }
        job.importerVersion = job.importer->version();
        if (job.meta.settings.root().size() != 0) {
            // A whole folder can share one importer. Build the description once for the batch.
            const auto [schema, inserted] = schemas.try_emplace(job.meta.importerId);
            if (inserted) {
                schema->second = job.importer->describe_settings();
            }
            warn_unknown_import_settings(job.meta.settings.root(), schema->second.root(), job.diagnostics);
        }
    }

    // A uuid names one asset (D1). A meta can give a sub-asset a uuid another asset has: a copied .meta whose
    // top uuid alone was changed is the usual cause. Writing that sub-asset would replace the other asset's
    // cached file and re-point its record, so each such entry is noted here (takenSubAssets), and the source is
    // refused when its importer produces one. An entry the importer does not produce harms nothing: a meta is
    // append-only and keeps the uuids of sub-assets its importer dropped. The uuids are never rewritten for
    // the user. Whose a uuid is: a record's asset, else the asset whose meta the last scan read first, else,
    // between two sources of this import, the first in the order of the scan's walk, read-only mounts before
    // the others (then by mount, then the shorter path, then the path that sorts first).
    // A meta that repeats a uuid inside itself is refused before its importer runs.
    {
        std::vector<usize> scanOrder(sourceJobs.size());
        std::iota(scanOrder.begin(), scanOrder.end(), usize{0});
        std::sort(scanOrder.begin(), scanOrder.end(), [&](usize left, usize right) {
            const source_job &first = sourceJobs[left];
            const source_job &second = sourceJobs[right];
            const bool firstReadOnly = first.access == meta_access::READ_ONLY;
            if (firstReadOnly != (second.access == meta_access::READ_ONLY)) {
                return firstReadOnly;
            }
            if (first.mountIndex != second.mountIndex) {
                return first.mountIndex < second.mountIndex;
            }
            return detail::claims_before(first.relativePath, second.relativePath);
        });

        const std::shared_lock lock(mMutex);
        core::flat_hash_map<asset_id, std::string> claimed = {};   // uuid -> the sub-asset path that named it first
        for (const usize index : scanOrder) {
            source_job &job = sourceJobs[index];
            if (job.subAssets == nullptr) {
                continue;   // its meta could not be read, so it names no uuid
            }
            const std::string &mountName = mMounts[job.mountIndex].name;
            core::flat_hash_map<asset_id, std::string_view> ownEntries = {};   // uuid -> its first sub path here
            std::string refusal = {};
            u32 repeated = 0;
            for (const sub_asset_entry &sub : job.meta.subAssets) {
                std::string reason = {};
                const auto own = ownEntries.find(sub.id);
                if (own != ownEntries.end() && own->second == sub.subPath) {
                    continue;   // the same entry twice (a merge that kept both sides) is one entry
                }
                if (sub.id == job.id) {
                    reason = std::format("sub-asset '{}' the uuid {} of the asset itself", sub.subPath, sub.id);
                } else if (own != ownEntries.end()) {
                    reason = std::format("sub-assets '{}' and '{}' the same uuid {}", own->second, sub.subPath, sub.id);
                }
                if (!reason.empty()) {
                    ++repeated;
                    if (refusal.empty()) {
                        refusal = std::move(reason);
                    }
                    continue;
                }
                ownEntries.try_emplace(sub.id, sub.subPath);

                // Another asset's: a record or a meta the last scan read says so, or a source earlier in this
                // import.
                std::optional<sub_asset_owner> owner = sub_asset_owner_locked(job.id, sub.id);
                if (!owner.has_value()) {
                    const auto earlier = claimed.find(sub.id);
                    if (earlier != claimed.end()) {
                        owner = sub_asset_owner{earlier->second, false};
                    }
                }
                if (owner.has_value()) {
                    job.takenSubAssets.try_emplace(
                      sub.subPath,
                      std::format(
                        "sub-asset '{}' the uuid {}, which {}",
                        sub.subPath,
                        sub.id,
                        owner->recorded
                          ? std::format("belongs to {}", owner->assetPath)
                          : std::format("another meta keeps for {}", owner->assetPath)
                      )
                    );
                    continue;
                }
                claimed.try_emplace(sub.id, make_asset_path(mountName, job.relativePath, sub.subPath));
            }
            if (repeated == 0 || job.failure.has_value()) {
                continue;
            }
            job.failure = core::make_error(
              assets_error::DUPLICATE_UUID,
              std::format(
                "its meta gives {}{}; nothing was imported. Remove the repeated entry from '{}' and the next import "
                "gives that sub-asset a uuid of its own",
                refusal,
                others_with_the_same_problem(repeated - 1),
                meta_path_of(job.filePath)
              )
            );
        }
    }

    mImporters->begin_imports();
    const asset_path_resolver resolver = [this](std::string_view assetPath) {
        return find_by_path(assetPath);
    };
    // A side file may stand in another mount: a project's UI widget extends one of the engine's.
    const asset_source_reader sources = [this](std::string_view path) -> core::result<std::vector<std::byte>> {
        const std::optional<asset_path_parts> parts = split_asset_path(path);
        const std::optional<u32> mount = parts.has_value() ? mount_index(parts->mount) : std::nullopt;
        if (!mount.has_value()) {
            return core::make_error(assets_error::NOT_FOUND, std::format("'{}' names no mount of the project", path));
        }
        return file_system_of(*mount).read_file(file_path_for(*mount, parts->relativePath));
    };
    const std::function<void(usize)> importOne = [&](usize index) {
        source_job &job = sourceJobs[index];
        if (job.failure.has_value()) {
            return;
        }

        // The source and the side files it reads beside it come from its mount's file system; the blobs go to
        // the cache in the database's.
        core::vfs::file_system &sourceFileSystem = file_system_of(job.mountIndex);
        // The size and write time are taken before the bytes. A write in between then leaves a record that
        // disagrees with the file, which costs the next scan one hash. The other order could leave a record that
        // agrees with a file it was not made from.
        if (core::result<core::vfs::file_stat> stat = sourceFileSystem.stat(job.filePath); stat.has_value()) {
            job.sourceStat = stat.value();
        }
        core::result<std::vector<std::byte>> bytes = sourceFileSystem.read_file(job.filePath);
        if (!bytes.has_value()) {
            job.failure = io_error("read source", job.filePath, bytes.get_error());
            return;
        }

        import_context context(
          sourceFileSystem,
          job.assetPath,
          job.filePath,
          bytes.value(),
          job.meta.settings.root(),
          mPlatform,
          job.id,
          *job.subAssets,
          resolver,
          sources
        );
        core::result<import_output> output = job.importer->import(context);
        auto &warnings = job.diagnostics.warnings;
        warnings.insert(warnings.end(), context.warnings().begin(), context.warnings().end());
        job.sideFiles.assign(context.side_files().begin(), context.side_files().end());
        if (!output.has_value()) {
            job.diagnostics.failure = output.get_error().message();
            job.failure = core::make_error(
              assets_error::IMPORT_FAILED,
              std::format("importer '{}' failed: {}", job.importer->id(), output.get_error().to_string())
            );
            return;
        }

        usize primaries = 0;
        for (const imported_asset &asset : output.value().assets) {
            if (asset.subPath.empty()) {
                ++primaries;
            }
            if (mTypes->find(asset.type) == nullptr) {
                job.failure = core::make_error(
                  assets_error::TYPE_UNKNOWN,
                  std::format(
                    "importer '{}' produced unregistered type {:#x}",
                    job.importer->id(),
                    static_cast<u64>(asset.type)
                  )
                );
                return;
            }
        }
        if (primaries != 1) {
            job.failure = core::make_error(
              assets_error::IMPORT_FAILED,
              std::format("importer '{}' produced {} primary assets instead of one", job.importer->id(), primaries)
            );
            return;
        }

        // A produced sub-asset whose uuid is another asset's would be written over that asset's cached file.
        // Nothing is staged for this source; job.sourceHash stays 0, so the failure reads as "not imported".
        std::string_view taken = {};
        u32 takenCount = 0;
        for (const imported_asset &asset : output.value().assets) {
            const auto found = job.takenSubAssets.find(asset.subPath);
            if (asset.subPath.empty() || found == job.takenSubAssets.end()) {
                continue;
            }
            ++takenCount;
            if (taken.empty()) {
                taken = found->second;
            }
        }
        if (takenCount != 0) {
            job.failure = core::make_error(
              assets_error::DUPLICATE_UUID,
              std::format(
                "its meta gives {}{}; nothing was imported. One of the two metas is a copy of the other. Remove the "
                "entry from the copy's meta and reimport the copy, which gives its sub-asset a uuid of its own; "
                "then reimport the original if it was the one refused. Leave the original's meta as it is: "
                "references to its sub-asset use that uuid. If this asset is the copy, its meta is '{}'",
                taken,
                others_with_the_same_problem(takenCount - 1),
                meta_path_of(job.filePath)
              )
            );
            return;
        }

        // The hash describes the bytes the importer read, not a second read that a concurrent
        // write could make disagree with the blob.
        job.sourceHash = hash_source_bytes(bytes.value(), job.sideFiles);
        const u64 settingsHash = canonical_settings_hash(job.meta.settings.root());

        // Stage, then replace: every output is written beside its cached file first, and only when all of them
        // are on disk are they put in place. A write that fails (a full disk) then leaves every cached file of
        // the source as it was, not parts of two versions that do not belong together.
        std::vector<asset_id> staged = {};
        staged.reserve(output.value().assets.size());
        for (imported_asset &asset : output.value().assets) {
            source_job::produced item = {};
            item.id = asset.subPath.empty() ? job.id : job.subAssets->id_for(asset.subPath);
            item.subPath = asset.subPath;
            item.displayName = asset.displayName;
            item.type = asset.type;
            item.dependencies = std::move(asset.dependencies);
            std::erase(item.dependencies, item.id);
            std::sort(item.dependencies.begin(), item.dependencies.end());
            item.dependencies.erase(
              std::unique(item.dependencies.begin(), item.dependencies.end()),
              item.dependencies.end()
            );

            cooked_blob_header header = {};
            header.type = asset.type;
            header.typeVersion = mTypes->find(asset.type)->version;
            header.importerVersion = job.importerVersion;
            header.sourceHash = job.sourceHash;
            header.settingsHash = settingsHash;
            header.id = item.id;
            const cooked_blob blob = make_cooked_blob(header, item.dependencies, std::move(asset.payload));
            item.payloadHash = blob.header.payloadHash;

            core::result<void> written = mCache->write_staged(blob);
            if (!written.has_value()) {
                mCache->discard_staged(item.id);
                for (const asset_id &id : staged) {
                    mCache->discard_staged(id);
                }
                job.failure = core::make_error(
                  assets_error::IO_ERROR,
                  std::format("{}; nothing was replaced", written.get_error().message())
                );
                return;
            }
            // Two outputs under one uuid share a staged file; the later one wins, as it always did.
            if (std::find(staged.begin(), staged.end(), item.id) == staged.end()) {
                staged.push_back(item.id);
            }
            job.outputs.push_back(std::move(item));
        }

        // The primary goes last: it is the file a load starts from, and while it is the old one the source
        // still reads as stale. A rename needs no new space, so a failure here takes a failing disk or another
        // program holding a file; what was replaced by then stays, and the next import finishes the set.
        std::erase(staged, job.id);
        staged.push_back(job.id);
        for (usize position = 0; position < staged.size(); ++position) {
            core::result<void> committed = mCache->commit_staged(staged[position]);
            if (committed.has_value()) {
                continue;
            }
            for (usize rest = position; rest < staged.size(); ++rest) {
                mCache->discard_staged(staged[rest]);
            }
            job.partlyCommitted = position > 0;
            job.failure = core::make_error(
              assets_error::IO_ERROR,
              position == 0
                ? std::format("{}; nothing was replaced", committed.get_error().message())
                : std::format(
                    "{} of {} cached files were replaced, then: {}. Reimport the asset to finish",
                    position,
                    staged.size(),
                    committed.get_error().message()
                  )
            );
            return;
        }
    };
    if (mCook != nullptr) {
        if (!run_cook_jobs(*mCook, cook_part::IMPORTING, &jobs, sourceJobs.size(), importOne)) {
            mImporters->end_imports();
            return core::error(core::error_code::CANCELLED, "stopped importing assets");
        }
    } else if (sourceJobs.size() > 1) {
        jobs.parallel_for(sourceJobs.size(), importOne);
    } else {
        for (usize index = 0; index < sourceJobs.size(); ++index) {
            importOne(index);
        }
    }
    mImporters->end_imports();

    CONJURE_TRY(apply_import_results(sourceJobs, report));

    // An import changes the cached files of its own sources only. An output's id is checked too: it answers
    // for its own source, and for the other one when two sources share a sub-asset uuid.
    std::vector<asset_id> imported = {};
    for (const source_job &job : sourceJobs) {
        imported.push_back(job.id);
        for (const source_job::produced &item : job.outputs) {
            imported.push_back(item.id);
        }
    }
    refresh_stale(imported);
    if (deferred) {
        return report;   // note_deferred() writes both files, once for many imports
    }

    core::result<void> logged = write_import_log(report);
    if (!logged.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", logged.get_error().message());
    }
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return report;
}

void asset_database::defer_stale_imports() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::defer_stale_imports is main-thread only");
    struct waiting_source {
        asset_id id = {};
        u64 size = 0;
        bool owesRefusal = false;
    };
    std::vector<waiting_source> waiting = {};
    {
        const std::shared_lock lock(mMutex);
        for (const entry &item : mEntries) {
            if (item.stale && !item.record.is_sub_asset()) {
                waiting.push_back({item.record.id, item.record.sourceSize, item.lostSubAsset});
            }
        }
    }
    // Small files first, so that the count moves and most of the project is there soon.
    std::sort(waiting.begin(), waiting.end(), [](const waiting_source &left, const waiting_source &right) {
        if (left.owesRefusal != right.owesRefusal) {
            return left.owesRefusal;
        }
        return left.size != right.size ? left.size < right.size : left.id < right.id;
    });

    mDeferredQueue.clear();
    for (const waiting_source &source : waiting) {
        mDeferredQueue.push_back(source.id);
    }
    begin_deferred(std::nullopt);
}

void asset_database::defer_copies(std::span<const asset_id> sources, asset_id boundary) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::defer_copies is main-thread only");
    CONJURE_ASSERT(mDeferred.empty(), "another import list is active");
    mDeferredQueue.assign(sources.begin(), sources.end());
    begin_deferred(boundary);
}

void asset_database::begin_deferred(std::optional<asset_id> boundary) {
    mDeferred.clear();
    mDeferredReport = import_report();
    mDeferredSinceSave = 0;
    for (const auto &id : mDeferredQueue) {
        mDeferred.insert(id);
    }
    mDeferredTotal = static_cast<u32>(mDeferred.size());
    mDeferring = !mDeferred.empty();
    mCopyBoundary = mDeferring ? boundary : std::nullopt;
    judge_cycles();   // the scan judged them by dependency lists that the listed sources may replace
}

bool asset_database::is_import_deferred(const asset_id &id) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::is_import_deferred is main-thread only");
    return !deferred_among(std::span<const asset_id>(&id, 1)).empty();
}

std::vector<asset_id> asset_database::next_deferred(const deferred_import_limits &limits) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::next_deferred is main-thread only");
    std::vector<asset_id> batch = {};
    u64 bytes = 0;
    const std::shared_lock lock(mMutex);
    for (const asset_id &id : mDeferredQueue) {
        if (!mDeferred.contains(id)) {
            continue;
        }
        const entry *found = find_entry_locked(id);
        const u64 size = found != nullptr ? found->record.sourceSize : 0;
        const bool full = batch.size() >= limits.sources || size > limits.sourceBytes - bytes;
        if (!batch.empty() && (full || mCopyBoundary == id)) {
            break;
        }
        batch.push_back(id);
        bytes += std::min(size, limits.sourceBytes);
    }
    return batch;
}

void asset_database::advance_deferred(std::span<const asset_id> ids) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::advance_deferred is main-thread only");
    const std::vector<asset_id> wanted = deferred_among(ids);
    if (wanted.empty()) {
        return;
    }
    core::flat_hash_set<asset_id> first = {};
    first.insert(wanted.begin(), wanted.end());
    std::stable_partition(mDeferredQueue.begin(), mDeferredQueue.end(), [&first](const asset_id &id) {
        return first.contains(id);
    });
}

core::result<import_report> asset_database::import_deferred(
  const deferred_import_limits &limits,
  core::jobs::job_system &jobs
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::import_deferred is main-thread only");
    return import_listed(next_deferred(limits), jobs);
}

core::result<import_report> asset_database::import_deferred_for(
  std::span<const asset_id> ids,
  core::jobs::job_system &jobs
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::import_deferred_for is main-thread only");
    const std::vector<asset_id> needed = deferred_among(ids);
    if (needed.empty()) {
        return import_report();
    }
    for (const asset_id &id : needed) {
        const std::optional<asset_record> record = find(id);
        if (record.has_value() && record->sourceSize >= LARGE_SOURCE_BYTES) {
            CONJURE_LOG_INFO(
              LOG_ASSETS,
              "importing '{}' ({} MB) before its turn, because something needs it now",
              asset_path_of(id).value_or(id.to_string()),
              record->sourceSize / BYTES_PER_MEGABYTE
            );
        }
    }
    return import_listed(needed, jobs);
}

core::result<import_report> asset_database::import_listed(
  std::span<const asset_id> ids,
  core::jobs::job_system &jobs
) {
    core::result<import_report> report = import_sources(ids, jobs, true);
    if (report.has_value()) {
        // Nobody else reads this report: the person sees its warnings here or not at all.
        for (const std::string &warning : report.value().warnings) {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", warning);
        }
    }
    return report;
}

void asset_database::stop_deferring_imports() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::stop_deferring_imports is main-thread only");
    if (!mDeferring) {
        return;
    }
    const usize left = mDeferred.size();
    const bool owesRefusal = listed_source_owes_refusal();
    mDeferring = false;
    mCopyBoundary.reset();
    mDeferredQueue.clear();
    mDeferred.clear();
    judge_cycles();
    const import_report report = std::exchange(mDeferredReport, import_report());
    core::result<void> logged = write_import_log(report);
    if (!logged.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", logged.get_error().message());
    }
    core::result<void> saved = owesRefusal ? core::status::success() : persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    CONJURE_LOG_INFO(
      LOG_ASSETS,
      "deferred imports: {} source(s) imported, {} failed, {} left for the next start",
      report.sourcesImported,
      report.sourcesFailed,
      left
    );
}

void asset_database::note_deferred(const import_report &report) {
    if (!mDeferring) {
        return;
    }
    add_to_report(mDeferredReport, report);
    if (mDeferred.empty()) {
        stop_deferring_imports();
        return;
    }
    // The queue lets go of what was imported at its head, which the next batch would walk past again.
    const auto next = std::find_if(mDeferredQueue.begin(), mDeferredQueue.end(), [this](const asset_id &id) {
        return mDeferred.contains(id);
    });
    mDeferredQueue.erase(mDeferredQueue.begin(), next);
    mDeferredSinceSave += report.sourcesImported + report.sourcesFailed;
    if (mDeferredSinceSave < DEFERRED_SAVE_INTERVAL || listed_source_owes_refusal()) {
        return;
    }
    // A crash does not cost the whole catch-up.
    mDeferredSinceSave = 0;
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
}

std::vector<asset_id> asset_database::deferred_among(std::span<const asset_id> ids) const {
    std::vector<asset_id> sources = {};
    if (mDeferred.empty()) {
        return sources;   // every load asks, long after the last one was imported
    }
    core::flat_hash_set<asset_id> seen = {};
    const std::shared_lock lock(mMutex);
    for (const asset_id &id : ids) {
        const asset_id source = source_of_locked(id);
        if (mDeferred.contains(source) && seen.insert(source).second) {
            sources.push_back(source);
        }
    }
    return sources;
}

void asset_database::take_off_deferred(std::span<const asset_id> ids) {
    for (const asset_id &id : ids) {
        mDeferred.erase(id);
    }
    if (mDeferred.empty()) {
        stop_deferring_imports();
    }
}

asset_id asset_database::source_of_locked(const asset_id &id) const {
    const entry *found = find_entry_locked(id);
    if (found != nullptr) {
        return found->record.is_sub_asset() ? found->record.parentId : id;
    }
    // A sub-asset that the source's meta lists and its last import did not produce: a new version of the source,
    // pulled with its meta, may well do.
    const auto claim = mSubAssetClaims.find(id);
    return claim != mSubAssetClaims.end() ? claim->second.source : id;
}

std::vector<asset_id> asset_database::deferred_used_by(const asset_id &root) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::deferred_used_by is main-thread only");
    if (mDeferred.empty()) {
        return {};
    }
    // The dependency lists are walked by uuid, not through the graph, which leaves out what has no record.
    std::vector<asset_id> used = {root};
    core::flat_hash_set<asset_id> seen = {};
    seen.insert(root);
    {
        const std::shared_lock lock(mMutex);
        for (usize index = 0; index < used.size(); ++index) {
            const entry *found = find_entry_locked(used[index]);
            if (found == nullptr || mDeferred.contains(source_of_locked(used[index]))) {
                continue;   // what a listed source used before says nothing about what it uses now
            }
            for (const asset_id &dependency : found->dependencies) {
                if (seen.insert(dependency).second) {
                    used.push_back(dependency);
                }
            }
        }
    }
    return deferred_among(used);
}

core::result<import_report> asset_database::import_deferred_closure(
  const asset_id &root,
  core::jobs::job_system &jobs
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::import_deferred_closure is main-thread only");
    import_report total = {};
    for (std::vector<asset_id> needed = deferred_used_by(root); !needed.empty(); needed = deferred_used_by(root)) {
        CONJURE_TRY_ASSIGN(const import_report round, import_listed(needed, jobs));
        add_to_report(total, round);
        total.changed.insert(total.changed.end(), round.changed.begin(), round.changed.end());
    }
    return total;
}

bool asset_database::owes_refusal() const {
    return std::any_of(mEntries.begin(), mEntries.end(), [](const entry &item) {
        return item.lostSubAsset && item.stale;   // no importer now: nothing will import it, so nothing waits
    });
}

bool asset_database::listed_source_owes_refusal() const {
    // A scan in the middle of the list can mark a source whose turn is over, a failed one above all. Nothing here
    // is about to clear that mark, and waiting for it would hold every save back.
    return std::any_of(mEntries.begin(), mEntries.end(), [this](const entry &item) {
        return item.lostSubAsset && item.stale && mDeferred.contains(item.record.id);
    });
}

void asset_database::judge_cycles() {
    if (mCycleHolds > 0) {
        mCycleCheckDue = true;
        return;
    }
    const std::unique_lock lock(mMutex);
    detect_cycles_locked();
    mRevision.fetch_add(1, std::memory_order_release);   // a cycle's members have a new status
}

core::result<void> asset_database::apply_import_results(std::vector<source_job> &sourceJobs, import_report &report) {
    const std::unique_lock lock(mMutex);
    core::flat_hash_set<asset_id> droppedSubAssets = {};

    // The uuids an import gave to sub-assets its meta did not list yet go into the meta (it is append-only).
    const auto write_new_sub_assets = [this](source_job &job, const std::string &created) {
        if (job.access == meta_access::CREATE_MISSING) {
            // Deferred imports may run long after the initial scan. Only complete our own unchanged sidecar.
            const auto current = file_system_of(job.mountIndex).read_text_file(meta_path_of(job.filePath));
            if (!current.has_value() || *current != created || serialize_asset_meta(job.meta) != created) {
                CONJURE_LOG_WARN(LOG_ASSETS, "{}: its .meta changed before the first import finished", job.assetPath);
                return;
            }
        }
        job.meta.subAssets = job.subAssets->entries();
        core::result<void> written = write_asset_meta(
          file_system_of(job.mountIndex),
          meta_path_of(job.filePath),
          job.meta
        );
        if (!written.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "{}: its .meta is out of date, it lacks sub-assets the import produced, and cannot be written: {}",
              job.assetPath,
              written.get_error().message()
            );
        }
    };
    for (source_job &job : sourceJobs) {
        if (job.entryIndex >= mEntries.size() || mEntries[job.entryIndex].record.id != job.id) {
            ++report.sourcesSkipped;
            continue;
        }
        for (const std::string &warning : job.diagnostics.warnings) {
            report.warnings.push_back(std::format("{}: {}", job.assetPath, warning));
        }
        // Keep the importer's own words for Properties. A failure outside the importer, e.g. a full cache
        // disk, has only the job's message. Clean imports need no allocation and clear any previous problem.
        if (job.failure.has_value() && job.diagnostics.failure.empty()) {
            job.diagnostics.failure = job.failure->message();
        }
        ++mEntries[job.entryIndex].importAttempt;
        auto &lastImport = mEntries[job.entryIndex].lastImport;
        if (job.failure.has_value() || !job.diagnostics.warnings.empty()) {
            lastImport = std::make_shared<const import_diagnostics>(std::move(job.diagnostics));
        } else {
            lastImport.reset();
        }

        // mChildren was built before this merge; the entries appended below are new sub-assets
        // of a successful job, which are in its producedIds, so the stale index is sufficient.
        const std::vector<usize> children = mChildren[job.entryIndex];
        std::string created = {};
        if (job.access == meta_access::CREATE_MISSING) {
            const auto pending = mNewLinkedMetas.find(job.assetPath);
            if (pending != mNewLinkedMetas.end()) {
                // A source fixed after a failed first import still needs its part ids saved.
                if (job.failure.has_value()) {
                    created = pending->second;
                } else {
                    created = std::move(pending->second);
                    mNewLinkedMetas.erase(pending);
                }
            }
        }
        const bool mayCompleteMeta = job.access == meta_access::WRITABLE || !created.empty();

        if (job.failure.has_value()) {
            // A meta naming an unknown importer is a configuration state, not a broken import:
            // the record becomes NO_IMPORTER (browsable, not loadable) like at scan.
            const bool noImporter = job.failure->is(assets_error::NO_IMPORTER);
            const asset_record_status status = noImporter
              ? asset_record_status::NO_IMPORTER
              : asset_record_status::IMPORT_FAILED;
            entry &primary = mEntries[job.entryIndex];
            primary.record.status = status;
            if (job.importer != nullptr || noImporter) {
                // The meta was read: it names the importer the record now stands for.
                primary.record.importerId = job.meta.importerId;
                primary.record.importerVersion = noImporter ? job.meta.importerVersion : job.importerVersion;
            }

            // The importer finished and it is the cache that could not take the result. The cached files are
            // (mostly) the previous import's, and without a scan the record still carries that import's hashes,
            // so the two would agree and the source would look up to date while holding the old version. The
            // record takes the hashes of what was imported, and the stale check keeps asking for an import.
            const bool cacheRefused = job.sourceHash != 0;
            if (cacheRefused) {
                primary.record.sourceHash = job.sourceHash;
                job.give_source_stat(primary.record);
                primary.record.settingsHash = canonical_settings_hash(job.meta.settings.root());
            } else if (job.importer != nullptr) {
                primary.forceReimport = false;      // the import was tried; IMPORT_FAILED waits for a change
                primary.lostSubAsset = false;       // and so was the import that says whose the uuid is
            }
            for (const usize child : children) {
                mEntries[child].record.status = status;
                mEntries[child].record.importerId = primary.record.importerId;
                mEntries[child].record.importerVersion = primary.record.importerVersion;
                if (cacheRefused) {
                    mEntries[child].record.sourceSize = primary.record.sourceSize;
                    mEntries[child].record.sourceWriteTime = primary.record.sourceWriteTime;
                    mEntries[child].record.sourceHash = primary.record.sourceHash;
                    mEntries[child].record.settingsHash = primary.record.settingsHash;
                }
            }

            // Side files asked for by the failed import join the known ones (never replace them: a
            // failure before the importer ran has none), so a missing one re-imports its owner
            // when it appears.
            primary.sideFiles.insert(primary.sideFiles.end(), job.sideFiles.begin(), job.sideFiles.end());
            std::sort(primary.sideFiles.begin(), primary.sideFiles.end());
            primary.sideFiles.erase(
              std::unique(primary.sideFiles.begin(), primary.sideFiles.end()),
              primary.sideFiles.end()
            );
            if (noImporter) {
                CONJURE_LOG_WARN(LOG_ASSETS, "import of {} skipped: {}", job.assetPath, job.failure->message());
            } else {
                CONJURE_LOG_ERROR(LOG_ASSETS, "import of {} failed: {}", job.assetPath, job.failure->to_string());
            }
            report.failures.push_back(import_failure{job.id, job.assetPath, job.failure->to_string()});
            ++report.sourcesFailed;

            // A sub-asset that is new in this run may have its cached file in place under a uuid only this run
            // knows. Keeping the uuid lets the next import write the same file again, instead of leaving an
            // orphan behind and giving the sub-asset another uuid. Its record comes with that import.
            if (job.partlyCommitted && job.subAssets->changed() && mayCompleteMeta) {
                write_new_sub_assets(job, created);
            }
            continue;
        }

        ++report.sourcesImported;
        {
            entry &primary = mEntries[job.entryIndex];
            primary.record.sourceHash = job.sourceHash;
            job.give_source_stat(primary.record);
            primary.record.importerId = job.meta.importerId;
            primary.record.importerVersion = job.importerVersion;
            primary.record.settingsHash = canonical_settings_hash(job.meta.settings.root());
            primary.sideFiles = job.sideFiles;
            primary.forceReimport = false;
            primary.lostSubAsset = false;
            primary.record.status = asset_record_status::OK;
        }

        core::flat_hash_set<asset_id> producedIds = {};
        for (source_job::produced &item : job.outputs) {
            if (!item.subPath.empty()) {
                // import() refuses a source that produces a sub-asset under another asset's uuid before anything
                // is staged, so no meta leads here. Should another path ever do, the other asset's record is not
                // this source's to rewrite. The record of a sub-asset whose source is missing is no other
                // asset's: this source takes it over below (a meta restored after it was lost).
                const entry *known = find_entry_locked(item.id);
                const bool anothers = known != nullptr && known->record.parentId != job.id &&
                  !(known->record.is_sub_asset() && known->record.status == asset_record_status::MISSING_SOURCE);
                if (anothers) {
                    CONJURE_LOG_ERROR(
                      LOG_ASSETS,
                      "{}#{}: the uuid {} belongs to another asset, whose record was left alone",
                      job.assetPath,
                      item.subPath,
                      item.id
                    );
                    continue;
                }
            }
            producedIds.insert(item.id);
            ++report.assetsProduced;
            entry *target = nullptr;
            if (item.subPath.empty()) {
                target = &mEntries[job.entryIndex];
            } else {
                target = find_entry_locked(item.id);
                if (target == nullptr) {
                    entry newPart = {};
                    newPart.record.id = item.id;
                    newPart.record.parentId = job.id;
                    mEntries.push_back(std::move(newPart));
                    target = &mEntries.back();
                }
            }
            const entry &owner = mEntries[job.entryIndex];
            const bool changed = target->record.payloadHash != item.payloadHash || target->record.type != item.type;
            if (!item.subPath.empty()) {
                target->record.parentId = job.id;   // already so, except for a record taken over
            }
            target->record.mountIndex = owner.record.mountIndex;
            target->record.relativePath = owner.record.relativePath;
            target->record.subPath = item.subPath;
            target->record.importerId = owner.record.importerId;
            target->record.importerVersion = owner.record.importerVersion;
            target->record.sourceSize = owner.record.sourceSize;
            target->record.sourceWriteTime = owner.record.sourceWriteTime;
            target->record.sourceHash = owner.record.sourceHash;
            target->record.settingsHash = owner.record.settingsHash;
            target->record.type = item.type;
            target->record.payloadHash = item.payloadHash;
            target->record.status = asset_record_status::OK;
            if (!item.displayName.empty()) {
                target->record.displayName = item.displayName;
            } else if (target->record.displayName.empty()) {
                target->record.displayName = item.subPath.empty()
                  ? std::string(path_utils::stem(owner.record.relativePath))
                  : std::string(path_utils::filename(item.subPath));
            }
            target->dependencies = std::move(item.dependencies);
            if (changed) {
                report.changed.push_back(item.id);
            }
        }

        // Sub-assets the importer stopped producing keep their uuid in the meta (append-only) but
        // have no blob any more, so they leave the record table once every job is merged (erasing
        // here would shift the entry indices the other jobs still hold).
        for (const usize child : children) {
            if (!producedIds.contains(mEntries[child].record.id)) {
                droppedSubAssets.insert(mEntries[child].record.id);
            }
        }

        // A uuid the meta keeps for a sub-asset this import did not produce has no record to say whose it is.
        // The claim is noted as a scan notes it, so that no other source's import takes the uuid meanwhile.
        for (const sub_asset_entry &sub : job.meta.subAssets) {
            if (!producedIds.contains(sub.id) && !job.takenSubAssets.contains(sub.subPath)) {
                mSubAssetClaims.try_emplace(sub.id, sub_asset_claim{job.id});
            }
        }

        if (job.subAssets->changed() && !mayCompleteMeta) {
            CONJURE_LOG_ERROR(
              LOG_ASSETS,
              "{}: its meta lacks sub-assets the import produced, and the mount '{}' is read-only",
              job.assetPath,
              mMounts[job.mountIndex].name
            );
        } else if (job.subAssets->changed()) {
            write_new_sub_assets(job, created);
        }
    }

    if (!droppedSubAssets.empty()) {
        std::erase_if(mEntries, [&](const entry &candidate) {
            return droppedSubAssets.contains(candidate.record.id);
        });

        // Their blobs go too: a scan or write_meta() tells a dropped sub-asset (no blob) from one
        // whose record was lost before a snapshot save (blob kept, record re-created).
        for (const asset_id &dropped : droppedSubAssets) {
            core::result<void> removed = mCache->remove(dropped);
            if (!removed.has_value()) {
                CONJURE_LOG_WARN(LOG_ASSETS, "{}", removed.get_error().message());
            }
        }
    }
    rebuild_indexes_locked();
    rebuild_graphs_locked();
    detect_cycles_locked();
    return core::status::success();
}

core::result<void> asset_database::write_import_log(const import_report &report) const {
    std::string text = {};
    text.append(
      std::format(
        "imported {} source(s), {} asset(s); {} failed; {} skipped\n",
        report.sourcesImported,
        report.assetsProduced,
        report.sourcesFailed,
        report.sourcesSkipped
      )
    );
    for (const import_failure &failure : report.failures) {
        text.append(std::format("FAILED {} {}: {}\n", failure.id, failure.assetPath, failure.message));
    }
    for (const std::string &warning : report.warnings) {
        text.append(std::format("WARN {}\n", warning));
    }
    const std::string path = path_utils::join(mCacheRoot, IMPORT_LOG_FILE);
    core::result<void> written = mFileSystem->write_file_atomic(path, to_bytes(text));
    if (!written.has_value()) {
        return io_error("write import log", path, written.get_error());
    }
    return core::status::success();
}

/*===========================================================================*/
/*===========================================================================*/
// Editing

core::result<asset_id> asset_database::add_file(std::string_view assetPath, meta_policy policy) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::add_file is main-thread only");
    CONJURE_TRY(ensure_open());

    const std::optional<asset_path_parts> parts = split_asset_path(assetPath);
    if (!parts.has_value() || !parts->subPath.empty()) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is not a source asset path", assetPath)
        );
    }
    const std::optional<u32> mountIndex = mount_index(parts->mount);
    if (!mountIndex.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("unknown mount '{}'", parts->mount));
    }
    const std::string relative = path_utils::normalize(parts->relativePath);
    if (!stays_in_mount(relative)) {
        return leaves_mount(assetPath);
    }
    if (is_editor_source(*mountIndex, relative)) {
        return inside_editor_folder(assetPath);
    }
    // A scan gives a copy or an unreadable meta a transient record. Ask the file again: its meta may
    // have been repaired or the asset it was copied from may have moved.
    // A missing record may share its path with a different source. Only its own .meta can prove
    // that identity, so register_source checks it before creating or changing anything.
    const auto known = find_by_path(assetPath);
    if (known.has_value()) {
        const auto status = status_of(*known);
        const bool retry = status.has_value() && is_transient(*status);
        const bool waiting = status == asset_record_status::MISSING_SOURCE &&
          mMounts[*mountIndex].access_for(relative) != meta_access::READ_ONLY;
        if (!waiting && !retry) {
            return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is already known", assetPath));
        }
    }
    const std::string filePath = file_path_for(*mountIndex, relative);
    core::result<core::vfs::file_stat> stat = file_system_of(*mountIndex).stat(filePath);
    if (!stat.has_value() || !stat.value().isRegular) {
        if (known.has_value() && status_of(*known) == asset_record_status::MISSING_SOURCE) {
            return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is already known", assetPath));
        }
        return core::make_error(assets_error::NOT_FOUND, std::format("no source file at '{}'", assetPath));
    }

    core::result<asset_id> registered = register_source(*mountIndex, relative, policy);
    if (!registered.has_value()) {
        return registered;
    }
    const std::string registeredPath = make_asset_path(parts->mount, relative);
    mLeftOut.erase(registeredPath);
    forget_taken_uuid(registered.value(), registeredPath);
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return registered;
}

void asset_database::remember_taken_uuid(const asset_id &id, std::string_view originalPath) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::remember_taken_uuid is main-thread only");
    note_taken_uuid(id, originalPath);
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
}

void asset_database::note_taken_uuid(const asset_id &id, std::string_view originalPath) {
    if (was_uuid_taken_from(id, originalPath)) {
        return;
    }
    // A copy can lose the uuid to another copy in turn, so an asset can have several such paths. The number is
    // bounded: copying a file and deleting the first one is how some people move files, again and again.
    const auto same = [&id](const taken_uuid &item) {
        return item.id == id;
    };
    if (std::count_if(mTaken.begin(), mTaken.end(), same) >= static_cast<std::ptrdiff_t>(MAX_TAKEN_PATHS)) {
        mTaken.erase(std::find_if(mTaken.begin(), mTaken.end(), same));
    }
    mTaken.push_back(taken_uuid{id, std::string(originalPath), 0});
}

u64 asset_database::stand_in_hash(const asset_id &id) const {
    const std::optional<asset_record> record = find(id);
    if (!record.has_value() || record->is_sub_asset() || !source_declares(*record)) {
        return 0;
    }
    return hash_source(record->mountIndex, record->relativePath, {});
}

void asset_database::end_taken_uuids(const core::flat_hash_map<asset_id, std::string> &heldAt) {
    // A branch is switched, the copy is edited there, and the branch is switched back: the asset still wants its
    // uuid. A copy whose content changes in a later run is the file people work on now, and an old version of
    // the asset that turns up at the old path must not take the uuid from it.
    core::flat_hash_map<asset_id, u64> contents = {};
    for (const taken_uuid &item : mTaken) {
        if (!contents.contains(item.id)) {
            contents.try_emplace(item.id, stand_in_hash(item.id));
        }
    }
    std::erase_if(mTaken, [&](const taken_uuid &item) {
        const u64 content = contents.find(item.id)->second;
        const auto before = heldAt.find(item.id);
        const bool sameFile = before != heldAt.end() && asset_path_of(item.id) == before->second;
        return sameFile && content != 0 && item.standInHash != 0 && item.standInHash != content;
    });
    for (taken_uuid &item : mTaken) {
        const u64 content = contents.find(item.id)->second;
        item.standInHash = content != 0 ? content : item.standInHash;
    }
}

void asset_database::forget_left_out(std::span<const std::string> assetPaths) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::forget_left_out is main-thread only");
    core::flat_hash_set<std::string> gone = {};
    for (const std::string &assetPath : assetPaths) {
        mLeftOut.erase(assetPath);
        gone.insert(assetPath);
    }
    {
        const std::unique_lock lock(mMutex);
        const usize dropped = std::erase_if(mEntries, [this, &gone](const entry &item) {
            return item.record.status == asset_record_status::DUPLICATE_UUID &&
              gone.contains(make_asset_path(mMounts[item.record.mountIndex].name, item.record.relativePath));
        });
        if (dropped == 0) {
            return;
        }
        rebuild_indexes_locked();
        rebuild_graphs_locked();
    }
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
}

bool asset_database::was_uuid_taken_from(const asset_id &id, std::string_view assetPath) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::was_uuid_taken_from is main-thread only");
    return std::any_of(mTaken.begin(), mTaken.end(), [&id, assetPath](const taken_uuid &item) {
        return item.id == id && item.originalPath == assetPath;
    });
}

void asset_database::forget_taken_uuid(const asset_id &id, std::string_view assetPath) {
    // Copies that took the uuid after this path had lost it have nothing to take back any more. An asset that
    // lost it earlier still has: a copy of it can come back before it does.
    const auto from = std::find_if(mTaken.begin(), mTaken.end(), [&id, assetPath](const taken_uuid &item) {
        return item.id == id && item.originalPath == assetPath;
    });
    mTaken.erase(
      std::remove_if(from, mTaken.end(), [&id](const taken_uuid &item) { return item.id == id; }),
      mTaken.end()
    );
}

core::result<asset_id> asset_database::create_asset(
  std::string_view assetPath,
  std::string_view importerId,
  std::span<const std::byte> initialBytes
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::create_asset is main-thread only");
    CONJURE_TRY(ensure_open());

    const std::optional<asset_path_parts> parts = split_asset_path(assetPath);
    if (!parts.has_value() || !parts->subPath.empty()) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is not a source asset path", assetPath)
        );
    }
    const std::optional<u32> mountIndex = mount_index(parts->mount);
    if (!mountIndex.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("unknown mount '{}'", parts->mount));
    }
    CONJURE_TRY(ensure_writable(*mountIndex, parts->relativePath));
    const std::string relative = path_utils::normalize(parts->relativePath);
    if (!stays_in_mount(relative)) {
        return leaves_mount(assetPath);
    }
    if (is_editor_source(*mountIndex, relative)) {
        return inside_editor_folder(assetPath);
    }
    // The file system refuses such a name anyway (10_core.md C12); refusing it here is a bad argument rather
    // than a failed write, and the same answer move_asset gives.
    const std::string_view unportable = first_unportable_name(relative);
    if (!unportable.empty()) {
        return not_portable(assetPath, unportable);
    }
    const asset_importer *importer = mImporters->find(importerId);
    if (importer == nullptr) {
        return core::make_error(
          assets_error::NO_IMPORTER,
          std::format("importer '{}' is not registered", importerId)
        );
    }
    if (find_by_path(assetPath).has_value()) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is already known", assetPath));
    }
    const std::string filePath = file_path_for(*mountIndex, relative);
    core::vfs::file_system &fileSystem = file_system_of(*mountIndex);
    if (fileSystem.exists(filePath)) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("a file exists at '{}'", assetPath));
    }

    core::result<void> written = fileSystem.write_file_atomic(filePath, initialBytes);
    if (!written.has_value()) {
        return io_error("write source", filePath, written.get_error());
    }
    asset_meta meta = {};
    meta.id = asset_id::generate();
    meta.importerId = std::string(importer->id());
    meta.importerVersion = importer->version();
    meta.settings = importer->default_settings();
    core::result<void> metaWritten = write_asset_meta(fileSystem, meta_path_of(filePath), meta);
    if (!metaWritten.has_value()) {
        // A source without its meta would get a fresh uuid at the next scan: the pair is created
        // together or not at all.
        core::result<void> removed = fileSystem.remove(filePath);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ASSETS,
              "cannot remove '{}' after its meta failed to write: {}",
              filePath,
              removed.get_error().message()
            );
        }
        return metaWritten.get_error();
    }

    core::result<asset_id> registered = register_source(*mountIndex, relative, meta_policy::CREATE_IF_MISSING);
    if (!registered.has_value()) {
        return registered;
    }
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return registered;
}

core::result<asset_id> asset_database::register_source(
  u32 mountIndex,
  std::string_view relativePath,
  meta_policy policy
) {
    const std::string filePath = file_path_for(mountIndex, relativePath);
    const std::string metaPath = meta_path_of(filePath);
    core::vfs::file_system &fileSystem = file_system_of(mountIndex);

    core::result<core::vfs::file_stat> stat = fileSystem.stat(filePath);
    if (!stat.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("no source file at '{}'", filePath));
    }

    core::result<asset_meta> metaRead = read_asset_meta(fileSystem, metaPath);
    const std::string assetPath = make_asset_path(mMounts[mountIndex].name, relativePath);
    std::optional<usize> firstMissing = {};
    bool retry = false;
    {
        const std::shared_lock lock(mMutex);
        const auto found = mIndexByPath.find(assetPath);
        retry = found != mIndexByPath.end() && is_transient(mEntries[found->second].record.status);
        if (found != mIndexByPath.end() &&
          mEntries[found->second].record.status == asset_record_status::MISSING_SOURCE) {
            // Never invent a new identity here or take an existing uuid from another asset.
            if (!metaRead.has_value() || find_entry_locked(metaRead.value().id) != nullptr) {
                return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is already known", assetPath));
            }
            firstMissing = found->second;
        }
    }
    // A delayed source event can overtake the watcher debounce for this sidecar. Test the same
    // bytes we will register, so even a valid intermediate uuid must wait for a stable meta event.
    if (retry && policy == meta_policy::MATCH_REFUSED_UUID) {
        const auto refused = mLeftOut.find(assetPath);
        if (!metaRead.has_value() || refused == mLeftOut.end() || metaRead.value().id != refused->second.uuid) {
            return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' awaits a stable meta", assetPath));
        }
    }
    asset_meta meta = {};
    if (metaRead.has_value()) {
        meta = std::move(metaRead).value();
    } else if (mMounts[mountIndex].access_for(relativePath) == meta_access::READ_ONLY) {
        return core::make_error(
          assets_error::META_INVALID,
          std::format(
            "the meta '{}' of the read-only mount '{}' cannot be used: {}",
            metaPath,
            mMounts[mountIndex].name,
            metaRead.get_error().message()
          )
        );
    } else if (policy == meta_policy::CREATE_IF_MISSING && metaRead.get_error().is(assets_error::NOT_FOUND)) {
        // As in scan(): a file under a name another platform cannot hold gets no meta. A bad argument, the
        // answer create_asset and move_asset give, instead of the failed write of a meta.
        const std::string_view unportable = first_unportable_name(relativePath);
        if (!unportable.empty()) {
            return not_portable(make_asset_path(mMounts[mountIndex].name, relativePath), unportable);
        }
        meta.id = asset_id::generate();
        const asset_importer *byExtension = mImporters->find_for_path(relativePath);
        if (byExtension != nullptr) {
            meta.importerId = std::string(byExtension->id());
            meta.importerVersion = byExtension->version();
            meta.settings = byExtension->default_settings();
        }
        CONJURE_TRY(write_asset_meta(fileSystem, metaPath, meta));
        if (mMounts[mountIndex].access_for(relativePath) == meta_access::CREATE_MISSING && byExtension != nullptr) {
            mNewLinkedMetas.insert_or_assign(assetPath, serialize_asset_meta(meta));
        }
    } else {
        return metaRead.get_error();
    }

    // Prepare the scan's choice of importer in memory. A refused uuid must leave the sidecar alone.
    std::string beforePin = {};
    if (retry && mMounts[mountIndex].access_for(relativePath) == meta_access::WRITABLE && meta.importerId.empty()) {
        if (const auto *byExtension = mImporters->find_for_path(relativePath); byExtension != nullptr) {
            beforePin = serialize_asset_meta(meta);
            meta.importerId = std::string(byExtension->id());
            meta.importerVersion = byExtension->version();
            meta.settings = byExtension->default_settings();
        }
    }
    const asset_importer *importer = meta.importerId.empty() ? nullptr : mImporters->find(meta.importerId);
    entry primary = {};
    primary.record.id = meta.id;
    primary.record.mountIndex = mountIndex;
    primary.record.relativePath = std::string(relativePath);
    primary.record.displayName = std::string(path_utils::stem(relativePath));
    primary.record.importerId = meta.importerId;
    primary.record.importerVersion = importer != nullptr ? importer->version() : meta.importerVersion;
    primary.record.settingsHash = canonical_settings_hash(meta.settings.root());
    primary.record.sourceSize = stat.value().size;
    primary.record.sourceWriteTime = static_cast<i64>(stat.value().writeTimeNanoseconds);
    primary.record.status = importer != nullptr ? asset_record_status::OK : asset_record_status::NO_IMPORTER;

    // A uuid that has a record already. A copy of a source and its meta is refused: the uuid is the original's.
    // When the record's own source is gone, this file is that asset, moved or renamed with its meta outside the
    // editor, and the record follows it (code sweep F299). Gone means no regular file at the record's path. Any
    // other answer of stat (access denied, a share that dropped out) is not "gone", so a hiccup never gives a
    // copy the original's identity. A record that waits as MISSING_SOURCE is gone too, whatever answers at its
    // path (after a rename that only changes letter case the old name still answers), with one exception: a
    // source is there, and the meta beside it cannot be read, or could not be read when a scan last looked and
    // names the uuid now. Those are the markers of a merge conflict, for which a scan sets the record aside.
    // That asset is where it was, and one bad merge must not hand what refers to it to a copy.
    // A sub-asset's uuid, a transient one and a read-only mount's are never taken over.
    {
        const auto refuse_copy = [&](std::string_view holder, bool reserved) {
            // A restored external plugin can displace a project copy at the next scan. It is never the
            // project copy to mark as left out, and the user must keep its supplied sidecar.
            if (mMounts[mountIndex].access_for(relativePath) == meta_access::READ_ONLY) {
                return core::make_error(
                  assets_error::DUPLICATE_UUID,
                  std::format(
                    "'{}' is not added yet: its .meta carries uuid {}, which {} has. Keep both files and "
                    "their .meta files, and restart the editor",
                    assetPath,
                    meta.id,
                    holder
                  )
                );
            }
            mLeftOut.insert_or_assign(
              assetPath,
              left_out_file{stat.value().size, static_cast<i64>(stat.value().writeTimeNanoseconds), meta.id}
            );
            if (reserved) {
                return core::make_error(
                  assets_error::DUPLICATE_UUID,
                  std::format(
                    "'{}' is left out: its .meta carries uuid {}, which {} has. Delete the .meta beside this "
                    "file to make it an asset of its own",
                    filePath,
                    meta.id,
                    holder
                  )
                );
            }
            // Either file can be the one to keep: a copy that took the uuid while the asset was away has it now,
            // and the asset may be this file, back at another path.
            return core::make_error(
              assets_error::DUPLICATE_UUID,
              std::format(
                "'{}' is left out: its .meta carries uuid {}, which {} has, so the project uses that file. If "
                "this file is the copy, delete it, or delete its .meta to make it an asset of its own. If this "
                "file is the one to keep, remove the other file and its .meta instead",
                filePath,
                meta.id,
                holder
              )
            );
        };
        std::optional<asset_record> existing = std::nullopt;
        bool setAside = false;   // a scan could not read the meta at the record's path
        {
            const std::shared_lock lock(mMutex);
            if (const entry *known = find_entry_locked(meta.id); known != nullptr) {
                existing = known->record;
                setAside = meta_unreadable_locked(known->record);
            } else if (const auto held = sub_asset_owner_locked(meta.id, meta.id)) {
                // The owner stopped producing the part, but its meta still reserves the uuid.
                return refuse_copy(held->assetPath, true);
            }
        }
        if (existing.has_value()) {
            // Only this exact path and uuid may revive the missing family behind a transient record.
            // A different spelling could be a copy on a case-sensitive file system.
            if (!existing->is_sub_asset() && existing->status == asset_record_status::MISSING_SOURCE &&
              existing->mountIndex == mountIndex && existing->relativePath == relativePath) {
                return rebind_source(meta.id, mountIndex, relativePath, stat.value(), meta, beforePin);
            }
            bool moved = !existing->is_sub_asset() && !is_transient(existing->status) &&
              mMounts[existing->mountIndex].access_for(existing->relativePath) != meta_access::READ_ONLY &&
              mMounts[mountIndex].access_for(relativePath) != meta_access::READ_ONLY &&
              (existing->mountIndex != mountIndex || existing->relativePath != relativePath);
            if (moved) {
                core::vfs::file_system &oldSystem = file_system_of(existing->mountIndex);
                const std::string oldFile = file_path_for(existing->mountIndex, existing->relativePath);
                const core::result<core::vfs::file_stat> old = oldSystem.stat(oldFile);
                if (existing->status != asset_record_status::MISSING_SOURCE) {
                    moved = old.has_value() ? !old.value().isRegular : old.get_error().is(core::error_code::NOT_FOUND);
                } else if (old.has_value() && old.value().isRegular) {
                    const core::result<asset_meta> oldMeta = read_asset_meta(oldSystem, meta_path_of(oldFile));
                    // Between removing a conflicted meta and placing its repair, the original source
                    // still owns the uuid. A refused copy may be asked again in precisely that gap.
                    moved = oldMeta.has_value() ? !setAside || oldMeta.value().id != meta.id
                                                : !setAside && oldMeta.get_error().is(assets_error::NOT_FOUND);
                }
            }
            if (!moved) {
                const std::string holder =
                  make_asset_path(mMounts[existing->mountIndex].name, existing->relativePath, existing->subPath);
                const bool sameLetters = existing->mountIndex == mountIndex &&
                  core::str::iequals(existing->relativePath, relativePath);
                // Another file can have taken the asset's old path while the asset moved here (numbered files that a
                // rename shifts by one), and then this file is all there is. It also is when the two paths are
                // one file under two spellings, which a record a scan set aside does not tell. Nothing may be
                // deleted then.
                if (!source_declares(*existing) || (setAside && sameLetters)) {
                    return core::make_error(
                      assets_error::DUPLICATE_UUID,
                      std::format(
                        "'{}' is not added yet: its .meta carries uuid {}, which {} had, and this file may be "
                        "that asset, moved. Keep both files and their .meta files, and restart the editor",
                        filePath,
                        meta.id,
                        holder
                      )
                    );
                }
                const bool reserved = existing->is_sub_asset() ||
                  mMounts[existing->mountIndex].access_for(existing->relativePath) == meta_access::READ_ONLY;
                return refuse_copy(holder, reserved);
            }
            return rebind_source(meta.id, mountIndex, relativePath, stat.value(), meta, beforePin);
        }
    }
    primary.record.sourceHash = hash_source(mountIndex, relativePath, {});

    // As at scan, a sub-asset uuid that another asset already has stays with that asset: the new source gets no
    // record under it (and its import is refused until the meta is fixed), so deleting the new source later
    // cannot take the other asset's record or cached file along.
    std::vector<entry> subEntries = {};
    {
        const std::shared_lock lock(mMutex);
        const std::string &mountName = mMounts[mountIndex].name;
        core::flat_hash_map<asset_id, std::string_view> ownEntries = {};   // uuid -> its first sub path here
        for (const sub_asset_entry &sub : meta.subAssets) {
            std::optional<std::string> owner = std::nullopt;
            const auto own = ownEntries.find(sub.id);
            if (own != ownEntries.end() && own->second == sub.subPath) {
                continue;   // the same entry twice is one entry
            }
            if (sub.id == meta.id) {
                owner = make_asset_path(mountName, relativePath);
            } else if (own != ownEntries.end()) {
                owner = make_asset_path(mountName, relativePath, own->second);
            } else {
                // A different primary at this path can keep a part the repaired meta still names.
                // The old record is protected until the transient record goes, then import takes it over.
                const entry *known = find_entry_locked(sub.id);
                if (known != nullptr && known->record.is_sub_asset() &&
                  known->record.status == asset_record_status::MISSING_SOURCE &&
                  known->record.mountIndex == mountIndex && known->record.relativePath == relativePath) {
                    ownEntries.try_emplace(sub.id, sub.subPath);
                    continue;
                }
                if (std::optional<sub_asset_owner> other = sub_asset_owner_locked(meta.id, sub.id)) {
                    owner = std::move(other->assetPath);
                }
            }
            if (owner.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "{} duplicates uuid {} of {}; excluded",
                  make_asset_path(mountName, relativePath, sub.subPath),
                  sub.id,
                  *owner
                );
                continue;
            }
            ownEntries.try_emplace(sub.id, sub.subPath);
            if (find_entry_locked(sub.id) != nullptr) {
                // The record of a sub-asset whose source is missing. This source's first import takes it over;
                // a second record under the uuid would never be imported, and the source would stay stale.
                continue;
            }

            entry subEntry = {};
            subEntry.record = primary.record;
            subEntry.record.id = sub.id;
            subEntry.record.parentId = meta.id;
            subEntry.record.subPath = sub.subPath;
            subEntry.record.displayName = std::string(path_utils::filename(sub.subPath));
            subEntries.push_back(std::move(subEntry));
        }
    }

    if (!beforePin.empty()) {
        CONJURE_TRY(pin_repaired_meta(fileSystem, metaPath, beforePin, meta));
    }
    const asset_id id = meta.id;
    {
        const std::unique_lock lock(mMutex);
        const usize firstNew = mEntries.size();
        mEntries.push_back(std::move(primary));
        for (entry &subEntry : subEntries) {
            mEntries.push_back(std::move(subEntry));
        }
        if (!erase_transient_locked(assetPath, firstNew)) {
            prefer_restored_family_locked(firstMissing, firstNew);
        }
        rebuild_indexes_locked();
        rebuild_graphs_locked();
    }
    refresh_stale(std::span<const asset_id>(&id, 1));
    return id;
}

void asset_database::prefer_restored_family_locked(std::optional<usize> waiting, usize firstNew) {
    // Both the index and the next scan take the first primary at each source path. Removing the restored
    // family again must expose the older record, even if all we restored was an orphaned .meta.
    if (waiting.has_value()) {
        std::rotate(
          mEntries.begin() + static_cast<std::ptrdiff_t>(*waiting),
          mEntries.begin() + static_cast<std::ptrdiff_t>(firstNew),
          mEntries.end()
        );
    }
}

bool asset_database::erase_transient_locked(const std::string &assetPath, usize owner) {
    const auto found = mIndexByPath.find(assetPath);
    if (found == mIndexByPath.end() || !is_transient(mEntries[found->second].record.status)) {
        return false;
    }
    // As in scan(), the live primary must win the path even when an older missing record precedes it.
    usize drop = found->second;
    if (drop < owner) {
        std::swap(mEntries[drop], mEntries[owner]);
        drop = owner;
    }
    mEntries.erase(mEntries.begin() + static_cast<std::ptrdiff_t>(drop));
    return true;
}

core::result<asset_id> asset_database::rebind_source(
  const asset_id &id,
  u32 mountIndex,
  std::string_view relativePath,
  const core::vfs::file_stat &stat,
  const asset_meta &meta,
  std::string_view beforePin
) {
    std::vector<std::string> sideFiles = {};
    std::string oldPath = {};
    const std::string newPath = make_asset_path(mMounts[mountIndex].name, relativePath);
    asset_meta completed = meta;   // with the sub-assets the records know and the moved meta lacks
    bool anotherHolds = false;     // a uuid the meta lists for a sub-asset is with another asset now
    {
        const std::shared_lock lock(mMutex);
        const entry *existing = find_entry_locked(id);
        if (existing == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
        }
        sideFiles = existing->sideFiles;
        oldPath = make_asset_path(mMounts[existing->record.mountIndex].name, existing->record.relativePath);
        // An import that ended after the files were moved wrote the uuids of its new sub-assets into a meta at
        // the old place. The records have them and the meta that came along does not: without them the next
        // start would call those sub-assets missing, and a later import would give them new uuids.
        for (const usize child : mChildren[static_cast<usize>(existing - mEntries.data())]) {
            const asset_record &sub = mEntries[child].record;
            const auto listed = [&sub](const sub_asset_entry &held) {
                return held.id == sub.id || held.subPath == sub.subPath;
            };
            // A repair at the same path has no second meta to merge. Respect the repaired table.
            if (oldPath != newPath && std::none_of(meta.subAssets.begin(), meta.subAssets.end(), listed)) {
                completed.subAssets.push_back(sub_asset_entry{.subPath = sub.subPath, .id = sub.id});
            }
        }
        for (const sub_asset_entry &held : meta.subAssets) {
            anotherHolds = anotherHolds || sub_asset_owner_locked(id, held.id).has_value();
        }
    }
    // The side files keep their recorded paths, as move_asset and a scan leave them: moved along, they are
    // gone from there, the hash differs and the import finds them anew; left behind, they still answer.
    const u64 sourceHash = hash_source(mountIndex, relativePath, sideFiles);
    if (sourceHash == 0) {
        return core::make_error(
          assets_error::IO_ERROR,
          std::format(
            "cannot read the {}source '{}'",
            oldPath == newPath ? "" : "moved ",
            file_path_for(mountIndex, relativePath)
          )
        );
    }

    if (!beforePin.empty()) {
        const std::string metaPath = meta_path_of(file_path_for(mountIndex, relativePath));
        CONJURE_TRY(pin_repaired_meta(file_system_of(mountIndex), metaPath, beforePin, completed));
    }
    const asset_importer *importer = meta.importerId.empty() ? nullptr : mImporters->find(meta.importerId);
    {
        const std::unique_lock lock(mMutex);
        entry *primary = find_entry_locked(id);
        if (primary == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
        }
        // The meta came along and may name another importer than the record: as in write_meta.
        if (primary->record.type != asset_type_id::INVALID && primary->record.importerId != meta.importerId) {
            primary->forceReimport = true;
        }
        // A move repairs nothing. An import that had failed is owed again at the new place, and so is one that
        // says who has a sub-asset uuid this source lists: the status below is OK, and without the mark nothing
        // would ask for either (the source's own cached files are still good).
        if (primary->record.status == asset_record_status::IMPORT_FAILED || anotherHolds) {
            primary->lostSubAsset = true;
        }
        // Only the paths change: the uuids, the children and the side files are who and where they were, so
        // the lookup by path is corrected for this source alone. A rebuild of every table for each file made a
        // renamed folder cost its size times the project's. Where two records have one of these paths (a meta
        // that cannot be read beside the records that wait for it) the table names one of them, and which other
        // record a freed path then belongs to is found by the rebuild alone.
        const usize primaryIndex = static_cast<usize>(primary - mEntries.data());
        const auto path_is_shared = [this](const asset_record &record) {
            return mSharedPaths.contains(
              make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath)
            );
        };
        bool pathsAreUnique = !path_is_shared(primary->record);
        for (const usize child : mChildren[primaryIndex]) {
            pathsAreUnique = pathsAreUnique && !path_is_shared(mEntries[child].record);
        }
        const auto forget_path = [this](const asset_record &record, usize index) {
            const auto known = mIndexByPath.find(
              make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath)
            );
            if (known != mIndexByPath.end() && known->second == index) {
                mIndexByPath.erase(known);
            }
        };
        if (pathsAreUnique) {
            forget_path(primary->record, primaryIndex);
            for (const usize child : mChildren[primaryIndex]) {
                forget_path(mEntries[child].record, child);
            }
        }
        primary->record.mountIndex = mountIndex;
        primary->record.relativePath = std::string(relativePath);
        primary->record.displayName = std::string(path_utils::stem(relativePath));
        primary->record.sourceSize = stat.size;
        primary->record.sourceWriteTime = static_cast<i64>(stat.writeTimeNanoseconds);
        primary->record.sourceHash = sourceHash;
        primary->record.importerId = meta.importerId;
        primary->record.importerVersion = importer != nullptr ? importer->version() : meta.importerVersion;
        primary->record.settingsHash = canonical_settings_hash(meta.settings.root());
        primary->record.status = importer != nullptr ? asset_record_status::OK : asset_record_status::NO_IMPORTER;
        const asset_record moved = primary->record;
        bool hasEdges = primary->edgeCount != 0;
        for (const usize child : mChildren[primaryIndex]) {
            asset_record &sub = mEntries[child].record;
            sub.mountIndex = moved.mountIndex;
            sub.relativePath = moved.relativePath;
            sub.status = moved.status;
            sub.sourceHash = moved.sourceHash;
            sub.importerId = moved.importerId;
            sub.importerVersion = moved.importerVersion;
            sub.settingsHash = moved.settingsHash;
            hasEdges = hasEdges || mEntries[child].edgeCount != 0;
        }
        if (erase_transient_locked(newPath, primaryIndex)) {
            // The transient record a scan left at this path ends here: the file is the asset now. An
            // entry went, so every index moved, and the graph's edges are indices.
            rebuild_indexes_locked();
            rebuild_graphs_locked();
        } else if (!pathsAreUnique) {
            rebuild_indexes_locked();
        } else {
            bool shared = !mIndexByPath.try_emplace(newPath, primaryIndex).second;
            for (const usize child : mChildren[primaryIndex]) {
                const std::string subPath =
                  make_asset_path(mMounts[mountIndex].name, relativePath, mEntries[child].record.subPath);
                shared = !mIndexByPath.try_emplace(subPath, child).second || shared;
            }
            if (shared) {
                rebuild_indexes_locked();   // which of two records a path names is for the rebuild to say
            } else {
                mRevision.fetch_add(1, std::memory_order_release);   // new paths, and no rebuild to say so
            }
        }
        // The status is OK again and no import need follow (the cached files of a moved source are still
        // good), so a member of a dependency cycle is marked again. Only a record that depends on something
        // can be one, and a caller that re-points many sources in one go asks for the check once.
        if (hasEdges && mCycleHolds > 0) {
            mCycleCheckDue = true;
        } else if (hasEdges) {
            detect_cycles_locked();
        }
    }
    // Another file has a taken uuid now, unless it is the same one, renamed: the next scan looks at it anew.
    for (taken_uuid &item : mTaken) {
        if (item.id == id && item.standInHash != 0 && item.standInHash != hash_source(mountIndex, relativePath, {})) {
            item.standInHash = 0;
        }
    }
    if (beforePin.empty() && completed.subAssets.size() != meta.subAssets.size() &&
        mMounts[mountIndex].access_for(relativePath) == meta_access::WRITABLE) {
        const std::string metaPath = meta_path_of(file_path_for(mountIndex, relativePath));
        const core::result<void> written = write_asset_meta(file_system_of(mountIndex), metaPath, completed);
        if (!written.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", written.get_error().message());
        }
    }
    refresh_stale(std::span<const asset_id>(&id, 1));
    if (oldPath != newPath) {
        CONJURE_LOG_INFO(LOG_ASSETS, "{} moved to {} outside the editor, kept as {}", oldPath, newPath, id);
    }
    return id;
}

core::result<void> asset_database::relocate_sources(
  std::span<const std::pair<std::string, std::string>> paths,
  std::span<const std::string> rewritten,
  const std::function<core::result<void>()> &move
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::relocate_sources is main-thread only");
    CONJURE_TRY(ensure_open());
    const auto mount = mount_index("assets");
    if (!mount || !move || mImporting || has_open_batch() || !mDeferred.empty()) {
        return core::error(core::error_code::INVALID_STATE, "Assets unavailable or an import is in progress");
    }
    core::flat_hash_map<std::string, std::string> rename = {};
    core::flat_hash_map<std::string, std::string> foldedFiles = {};
    core::flat_hash_set<std::string> reserved = {};
    core::flat_hash_set<std::string> edited = {};
    for (const auto &name : rewritten) {
        edited.insert(name);
    }
    for (const auto &[from, to] : paths) {
        for (const auto *name : {&from, &to}) {
            if (!stays_in_mount(*name) || path_utils::normalize(*name) != *name || is_editor_source(*mount, *name) ||
                !first_unportable_name(*name).empty() || mLeftOut.contains(make_asset_path("assets", *name))) {
                return core::error(core::error_code::INVALID_ARGUMENT, std::format("Cannot move '{}'", *name));
            }
            CONJURE_TRY(ensure_writable(*mount, *name));
        }
        if (!rename.try_emplace(from, to).second || !reserved.insert(to).second) {
            return core::error(core::error_code::INVALID_ARGUMENT, "An asset appears twice in the move");
        }
        auto [alternative, unique] = foldedFiles.try_emplace(core::str::fold_case_unicode(from), to);
        if (!unique) {
            alternative->second.clear();
        }
    }
    core::flat_hash_set<asset_id> moved = {};
    {
        const std::shared_lock lock(mMutex);
        for (const auto &item : mEntries) {
            const auto &record = item.record;
            if (record.mountIndex != *mount || record.is_sub_asset()) {
                continue;
            }
            if (reserved.contains(record.relativePath)) {
                return core::error(
                  core::error_code::ALREADY_EXISTS, std::format("'{}' is already registered", record.relativePath)
                );
            }
            if (rename.contains(record.relativePath)) {
                if (record.status == asset_record_status::MISSING_SOURCE ||
                    record.status == asset_record_status::META_INVALID ||
                    record.status == asset_record_status::DUPLICATE_UUID) {
                    return core::error(
                      core::error_code::INVALID_STATE, std::format("Repair '{}' first", record.relativePath)
                    );
                }
                moved.insert(record.id);
            } else if (record.status != asset_record_status::MISSING_SOURCE) {
                foldedFiles.erase(core::str::fold_case_unicode(record.relativePath));
            }
        }
    }
    CONJURE_TRY(move());
    {
        // The physical move doesn't change any graph edge or generation of a loaded asset.
        const std::unique_lock lock(mMutex);
        for (auto &item : mEntries) {
            auto &record = item.record;
            if (record.mountIndex == *mount) {
                if (edited.contains(record.relativePath) && !record.is_sub_asset()) {
                    item.forceReimport = true;
                    item.stale = true;
                }
                const auto found = rename.find(record.relativePath);
                if (found != rename.end()) {
                    record.relativePath = found->second;
                    if (!record.is_sub_asset()) {
                        record.displayName = std::string(path_utils::stem(record.relativePath));
                    }
                }
            }
            for (auto &side : item.sideFiles) {
                if (side.starts_with("assets://")) {
                    const auto relative = side.substr(9);
                    const auto found = rename.find(relative);
                    if (found != rename.end()) {
                        side = make_asset_path("assets", found->second);
                    } else {
                        const auto other = foldedFiles.find(core::str::fold_case_unicode(relative));
                        if (other != foldedFiles.end() && !other->second.empty()) {
                            side = make_asset_path("assets", other->second);
                        }
                    }
                }
            }
        }
        rebuild_indexes_locked();
    }
    std::erase_if(mTaken, [&](const taken_uuid &item) { return moved.contains(item.id); });
    const auto saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return core::status::success();
}

core::result<void> asset_database::move_asset(const asset_id &id, std::string_view newAssetPath) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::move_asset is main-thread only");
    CONJURE_TRY(ensure_open());

    const std::optional<asset_path_parts> parts = split_asset_path(newAssetPath);
    if (!parts.has_value() || !parts->subPath.empty()) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is not a source asset path", newAssetPath)
        );
    }
    const std::optional<u32> mountIndex = mount_index(parts->mount);
    if (!mountIndex.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("unknown mount '{}'", parts->mount));
    }
    const std::string newRelative = path_utils::normalize(parts->relativePath);
    if (!stays_in_mount(newRelative)) {
        return leaves_mount(newAssetPath);
    }
    if (is_editor_source(*mountIndex, newRelative)) {
        return inside_editor_folder(newAssetPath);
    }
    // Checked before anything moves (code sweep F753). The file system refuses to create a name that is not
    // portable, but the .meta of "rock." is "rock..meta", which is one: the meta would move, the source would
    // be refused, and the meta would have to be moved back, which fails in turn when the asset's present name
    // is not portable either (a source made on another platform) and strands the asset's identity.
    const std::string_view unportable = first_unportable_name(newRelative);
    if (!unportable.empty()) {
        return not_portable(newAssetPath, unportable);
    }
    std::optional<asset_record> record = find(id);
    if (!record.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
    }
    if (record->is_sub_asset()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "sub-assets move with their primary");
    }
    CONJURE_TRY(ensure_writable(record->mountIndex, record->relativePath));
    CONJURE_TRY(ensure_writable(*mountIndex, newRelative));
    if (mMounts[record->mountIndex].fileSystem != mMounts[*mountIndex].fileSystem) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("'{}' is on another file system than its asset", newAssetPath)
        );
    }
    if (find_by_path(newAssetPath).has_value()) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is already known", newAssetPath));
    }

    core::vfs::file_system &fileSystem = file_system_of(*mountIndex);
    const std::string oldFile = file_path_for(record->mountIndex, record->relativePath);
    const std::string newFile = file_path_for(*mountIndex, newRelative);
    if (fileSystem.exists(newFile)) {
        return core::error(core::error_code::ALREADY_EXISTS, std::format("a file exists at '{}'", newAssetPath));
    }
    const std::string_view parent = path_utils::parent(newFile);
    if (!parent.empty()) {
        core::result<void> created = fileSystem.create_directories(parent);
        if (!created.has_value()) {
            return io_error("create directory", parent, created.get_error());
        }
    }

    // The .meta is the identity (D1), so it moves first: a source left behind without its meta
    // would get a fresh uuid at the next scan and orphan every reference. If the source rename
    // then fails, the meta goes back so the pair stays together.
    const std::string oldMeta = meta_path_of(oldFile);
    const std::string newMeta = meta_path_of(newFile);
    const bool hasMeta = fileSystem.exists(oldMeta);
    if (hasMeta) {
        core::result<void> metaRenamed = fileSystem.rename(oldMeta, newMeta);
        if (!metaRenamed.has_value()) {
            return io_error("move meta", oldMeta, metaRenamed.get_error());
        }
    }
    core::result<void> renamed = fileSystem.rename(oldFile, newFile);
    if (!renamed.has_value()) {
        if (hasMeta) {
            core::result<void> restored = fileSystem.rename(newMeta, oldMeta);
            if (!restored.has_value()) {
                CONJURE_LOG_ERROR(
                  LOG_ASSETS,
                  "cannot move '{}' back after a failed source move: {}",
                  newMeta,
                  restored.get_error().message()
                );
            }
        }
        return io_error("move source", oldFile, renamed.get_error());
    }

    {
        const std::unique_lock lock(mMutex);
        entry *primary = find_entry_locked(id);
        if (primary != nullptr) {
            const usize primaryIndex = static_cast<usize>(primary - mEntries.data());
            primary->record.mountIndex = *mountIndex;
            primary->record.relativePath = newRelative;
            primary->record.displayName = std::string(path_utils::stem(newRelative));
            for (const usize child : mChildren[primaryIndex]) {
                mEntries[child].record.mountIndex = *mountIndex;
                mEntries[child].record.relativePath = newRelative;
            }
        }
        rebuild_indexes_locked();
    }
    // Whoever moves the asset in the editor works on it: no file at an old path of it takes the uuid any more.
    std::erase_if(mTaken, [&id](const taken_uuid &item) { return item.id == id; });
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return core::status::success();
}

core::result<void> asset_database::delete_asset(const asset_id &id) {
    return delete_assets(std::span<const asset_id>(&id, 1));
}

core::result<void> asset_database::delete_assets(
  std::span<const asset_id> ids,
  deleted_source_keeper *keeper,
  bool *outUnchanged
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::delete_assets is main-thread only");
    bool unchanged = true;
    if (outUnchanged != nullptr) {
        *outUnchanged = true;
    }
    CONJURE_TRY(ensure_open());
    if (ids.empty()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "select at least one asset to delete");
    }

    core::flat_hash_set<asset_id> primaries = {};
    std::vector<asset_delete_file> pending = {};
    for (const asset_id &id : ids) {
        if (!primaries.insert(id).second) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::format("asset {} occurs twice", id));
        }
        const auto record = find(id);
        if (!record.has_value()) {
            return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
        }
        if (record->is_sub_asset()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "sub-assets are deleted with their primary");
        }
        CONJURE_TRY(ensure_writable(record->mountIndex, record->relativePath));
        if (is_shadowed(id)) {
            continue;   // the file and the .meta at its path are another asset's: only the record goes
        }
        const std::string path = make_asset_path(mMounts[record->mountIndex].name, record->relativePath);
        if (find_by_path(path) != id) {
            return core::make_error(assets_error::IO_ERROR, "'{}' now names another asset", path);
        }
        constexpr usize OPEN_SOURCE_LIMIT = 256;
        CONJURE_TRY(prepare_asset_delete(
          file_system_of(record->mountIndex),
          *record,
          file_path_for(record->mountIndex, record->relativePath),
          keeper != nullptr && primaries.size() > OPEN_SOURCE_LIMIT,
          pending
        ));
    }
    const auto removal = remove_asset_files(std::move(pending), keeper, unchanged);
    if (outUnchanged != nullptr) {
        *outUnchanged = !removal.has_value() && unchanged;
    }
    if (!removal.has_value()) {
        return removal.get_error();
    }

    std::vector<asset_id> blobs = {};
    {
        const std::unique_lock lock(mMutex);
        std::erase_if(mEntries, [&](const entry &candidate) {
            const asset_record &record = candidate.record;
            if (!primaries.contains(record.is_sub_asset() ? record.parentId : record.id)) {
                return false;
            }
            blobs.push_back(record.id);
            return true;
        });
        rebuild_indexes_locked();
        rebuild_graphs_locked();
        detect_cycles_locked();
    }
    refresh_stale({});   // the deleted records took their flags along; only a registration change is checked
    for (const asset_id &blob : blobs) {
        core::result<void> removed = mCache->remove(blob);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", removed.get_error().message());
        }
    }
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    take_off_deferred(ids);
    return core::status::success();
}

core::result<asset_database::folder_records> asset_database::capture_folder(std::string_view assetPath) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::capture_folder is main-thread only");
    CONJURE_TRY(ensure_open());
    const auto parts = split_asset_path(assetPath);
    if (!parts.has_value() || parts->mount != "assets" || assetPath.find('#') != std::string_view::npos ||
      !stays_in_mount(parts->relativePath) || path_utils::normalize(parts->relativePath) != parts->relativePath ||
      detail::in_folder_stage(parts->relativePath)) {
        return leaves_mount(assetPath);
    }
    const auto index = mount_index(parts->mount);
    if (!index.has_value() || file_system_of(*index).is_read_only() || &file_system_of(*index) != mFileSystem ||
      is_editor_source(*index, parts->relativePath) ||
      is_at_or_below(mCacheRoot, file_path_for(*index, parts->relativePath))) {
        return core::error(core::error_code::PERMISSION_DENIED, std::format("Cannot remove '{}'", assetPath));
    }
    CONJURE_TRY(ensure_writable(*index, parts->relativePath));
    folder_records folder = {};
    folder.mMount = *index;
    folder.mFolder = parts->relativePath;
    folder.mOwner = this;
    folder.mMemory = sizeof(folder_records) + folder.mFolder.size();
    const std::shared_lock lock(mMutex);
    core::flat_hash_set<asset_id> ids = {};
    for (const entry &item : mEntries) {
        const auto &record = item.record;
        if (record.mountIndex != *index || !is_at_or_below(record.relativePath, folder.mFolder)) {
            continue;
        }
        ids.insert(record.id);
        folder.mSaved.push_back(item);
        folder.mMemory += record.relativePath.size() + record.subPath.size() + record.importerId.size() +
          record.displayName.size() + item.dependencies.size() * sizeof(asset_id);
        for (const auto &path : item.sideFiles) {
            folder.mMemory += sizeof(std::string) + path.size();
        }
    }
    folder.mMemory += folder.mSaved.capacity() * sizeof(entry);
    for (const auto &[id, claim] : mSubAssetClaims) {
        if (ids.contains(claim.source)) {
            folder.mClaims.emplace_back(id, claim);
        }
    }
    for (const auto &[path, excluded] : mLeftOut) {
        if (is_at_or_below(path, assetPath)) {
            folder.mExcluded.emplace_back(path, excluded);
            folder.mMemory += path.size();
        }
    }
    for (const auto &taken : mTaken) {
        if (ids.contains(taken.id)) {
            folder.mTaken.push_back(taken);
            folder.mMemory += taken.originalPath.size();
        }
    }
    folder.mMemory += folder.mClaims.capacity() * sizeof(folder.mClaims.front()) +
      folder.mExcluded.capacity() * sizeof(folder.mExcluded.front()) + folder.mTaken.capacity() * sizeof(taken_uuid);
    return folder;
}

core::result<void> asset_database::check_folder_restore(const folder_records &folder) const {
    const folder_records *const one[] = {&folder};
    return check_folders_restore(one);
}

core::result<asset_database::folder_lookup> asset_database::look_up_folders(
  std::span<const folder_records *const> folders
) const {
    folder_lookup lookup = {};
    for (const auto *folder : folders) {
        if (folder == nullptr || folder->mOwner != this) {
            return core::error(core::error_code::INVALID_STATE, "The folder is from another project");
        }
        if (folder->mMount != folders.front()->mMount || !lookup.byPath.try_emplace(folder->mFolder, folder).second) {
            return core::error(core::error_code::INVALID_ARGUMENT, "The folders overlap or are in different mounts");
        }
    }
    for (const auto *folder : folders) {
        const auto slash = folder->mFolder.rfind('/');
        if (slash != std::string::npos && lookup.find(std::string_view(folder->mFolder).substr(0, slash)) != nullptr) {
            return core::error(core::error_code::INVALID_ARGUMENT, "The folders overlap or are in different mounts");
        }
    }
    return lookup;
}

core::result<void> asset_database::check_folders_restore(std::span<const folder_records *const> folders) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::check_folder_restore is main-thread only");
    CONJURE_TRY_ASSIGN(const auto lookup, look_up_folders(folders));
    const std::shared_lock lock(mMutex);
    const auto occupied = [&](const asset_record &record) {
        const auto path = make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath);
        return core::error(core::error_code::ALREADY_EXISTS, std::format("An asset is now at '{}'", path));
    };
    for (const entry &item : mEntries) {
        const auto &record = item.record;
        if (record.status != asset_record_status::MISSING_SOURCE && lookup.holds(record)) {
            return occupied(record);
        }
    }
    const auto check = [&](const asset_id &id) -> core::result<void> {
        const auto *holder = find_entry_locked(source_of_locked(id));
        if (holder != nullptr && holder->record.status != asset_record_status::MISSING_SOURCE) {
            return occupied(holder->record);
        }
        return core::status::success();
    };
    for (const auto *folder : folders) {
        for (const auto &item : folder->mSaved) {
            CONJURE_TRY(check(item.record.id));
        }
        for (const auto &claim : folder->mClaims) {
            CONJURE_TRY(check(claim.first));
        }
    }
    return core::status::success();
}

core::result<void> asset_database::move_folder(
  const folder_records &folder,
  bool restore,
  const std::function<core::result<void>()> &move
) {
    const folder_records *const one[] = {&folder};
    return move_folders(one, restore, move);
}

core::result<void> asset_database::move_folders(
  std::span<const folder_records *const> folders,
  bool restore,
  const std::function<core::result<void>()> &move,
  bool undoCopies
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::move_folders is main-thread only");
    const bool takingCopies = undoCopies && !restore;
    if (!move || mImporting || has_open_batch() || (!mDeferred.empty() && !(takingCopies && importing_copies()))) {
        return core::error(core::error_code::INVALID_STATE, "Folder is unavailable or an import is in progress");
    }
    if (folders.empty()) {
        return move();
    }
    CONJURE_TRY_ASSIGN(const auto lookup, look_up_folders(folders));
    core::flat_hash_set<asset_id> ids = {};
    for (const auto *folder : folders) {
        CONJURE_TRY(ensure_writable(folder->mMount, folder->mFolder));
        for (const entry &item : folder->mSaved) {
            ids.insert(item.record.id);
        }
    }
    for (const auto &waiting : mDeferred) {
        if (!ids.contains(waiting)) {
            return core::error(core::error_code::INVALID_STATE, "Another copy still waits for its import");
        }
    }
    const auto conflict = [](const folder_records &folder) {
        return core::error(
          core::error_code::INVALID_STATE, std::format("Asset ownership changed under '{}'", folder.mFolder)
        );
    };
    if (restore) {
        CONJURE_TRY(check_folders_restore(folders));
        for (const auto *folder : folders) {
            for (const auto &claim : folder->mClaims) {
                ids.insert(claim.first);
            }
        }
    } else {
        const std::shared_lock lock(mMutex);
        for (const auto &item : mEntries) {
            // A deferred import can add parts after Duplicate took its snapshot. Take those records back
            // with their saved primary. The original records and claims must still match below.
            if (takingCopies && item.record.is_sub_asset() && ids.contains(item.record.parentId)) {
                ids.insert(item.record.id);
                continue;
            }
            if (ids.contains(item.record.id) || item.record.status == asset_record_status::MISSING_SOURCE) {
                continue;
            }
            if (const auto *folder = lookup.holder_of(item.record); folder != nullptr) {
                return conflict(*folder);
            }
        }
        if (takingCopies) {
            for (const auto &[id, claim] : mSubAssetClaims) {
                if (ids.contains(claim.source)) {
                    ids.insert(id);
                }
            }
        }
        for (const auto *folder : folders) {
            for (const entry &item : folder->mSaved) {
                const auto &record = item.record;
                const auto *live = find_entry_locked(record.id);
                // add_file listed all the parts in the copied meta. The first import can turn an obsolete
                // part into a claim, still owned by that same source and still to be taken back with it.
                if (takingCopies && live == nullptr && record.is_sub_asset()) {
                    const auto claim = mSubAssetClaims.find(record.id);
                    if (claim != mSubAssetClaims.end() && claim->second.source == record.parentId) {
                        continue;
                    }
                }
                if (live == nullptr || lookup.holder_of(live->record) != folder ||
                    live->record.relativePath != record.relativePath || live->record.parentId != record.parentId ||
                    live->record.subPath != record.subPath) {
                    return conflict(*folder);
                }
            }
            for (const auto &[id, claim] : folder->mClaims) {
                const auto current = mSubAssetClaims.find(id);
                if (current == mSubAssetClaims.end() || current->second.source != claim.source) {
                    return conflict(*folder);
                }
            }
        }
    }
    // Only the main thread changes ownership. Do not hold up background readers during the rename.
    CONJURE_TRY(move());
    {
        const std::unique_lock lock(mMutex);
        if (restore) {
            // A watcher can leave a missing family in the way, even under another name if a
            // checkout took a saved id. Retire that family only once the rename has succeeded.
            std::erase_if(mEntries, [&](const entry &item) {
                const auto &record = item.record;
                if (record.status != asset_record_status::MISSING_SOURCE ||
                    (!lookup.holds(record) && !ids.contains(record.id) && !ids.contains(record.parentId))) {
                    return false;
                }
                ids.insert(record.id);
                return true;
            });
            std::vector<asset_id> released = {};
            for (const auto &[id, claim] : mSubAssetClaims) {
                if (ids.contains(id) || ids.contains(claim.source)) {
                    released.push_back(id);
                }
            }
            for (const auto &id : released) {
                mSubAssetClaims.erase(id);
            }
            std::erase_if(mTaken, [&](const taken_uuid &taken) { return ids.contains(taken.id); });
            for (const auto *folder : folders) {
                mEntries.insert(mEntries.end(), folder->mSaved.begin(), folder->mSaved.end());
                for (const auto &[id, claim] : folder->mClaims) {
                    mSubAssetClaims.try_emplace(id, claim);
                }
                for (const auto &[path, excluded] : folder->mExcluded) {
                    mLeftOut.try_emplace(path, excluded);
                }
                mTaken.insert(mTaken.end(), folder->mTaken.begin(), folder->mTaken.end());
            }
        } else {
            std::erase_if(mEntries, [&](const entry &item) { return ids.contains(item.record.id); });
            if (takingCopies) {
                for (const auto &id : ids) {
                    const auto claim = mSubAssetClaims.find(id);
                    if (claim != mSubAssetClaims.end() && ids.contains(claim->second.source)) {
                        mSubAssetClaims.erase(id);
                    }
                }
            }
            for (const auto *folder : folders) {
                for (const auto &claim : folder->mClaims) {
                    mSubAssetClaims.erase(claim.first);
                }
                for (const auto &excluded : folder->mExcluded) {
                    mLeftOut.erase(excluded.first);
                }
            }
            std::erase_if(mTaken, [&](const taken_uuid &taken) { return ids.contains(taken.id); });
        }
        rebuild_indexes_locked();
        rebuild_graphs_locked();
        detect_cycles_locked();
    }
    if (!mDeferred.empty()) {
        // Ownership, the move and the index change have all succeeded. This writes the snapshot too.
        mDeferred.clear();
        stop_deferring_imports();
        return core::status::success();
    }
    const auto saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return core::status::success();
}

core::result<std::string> asset_database::discard_folder(const folder_records &folder) {
    auto *files = dynamic_cast<core::vfs::native_file_system *>(mFileSystem);
    if (folder.mOwner != this || files == nullptr || files->is_read_only()) {
        return core::error(core::error_code::PERMISSION_DENIED, "A writable project folder is required");
    }
    const auto source = file_path_for(folder.mMount, folder.mFolder);
    const auto beside = path_utils::join(path_utils::parent(source), ".conjure-folder");
    CONJURE_TRY_ASSIGN(const auto stage, set_aside_name(*files, beside));
    const auto from = folder_name_on_disk(source);
    const auto envelope = folder_name_on_disk(stage);
    const auto &root = files->root();
    const auto move = [&]() -> core::result<void> {
        CONJURE_TRY(core::vfs::move_native_entry_below(root, from, envelope, core::vfs::native_move::CHECK));
        const auto made = core::vfs::create_native_directory(root / envelope);
        if (!made.has_value()) {
            return core::make_error(
              assets_error::IO_ERROR, "Cannot stage '{}' at '{}': {}", source, stage, made.get_error().message()
            );
        }
        const auto marked = files->write_text_file(path_utils::join(stage, "remove.tmp"), path_utils::filename(stage));
        if (!marked.has_value()) {
            (void) core::vfs::remove_native_entry_below(root, envelope, core::vfs::native_cleanup::ENTRY);
            return marked.get_error();
        }
        const auto moved = core::vfs::move_native_entry_below(root, from, envelope / "entry");
        if (!moved.has_value()) {
            // Nothing was put in 'entry'. Never clear an occupant that made the rename fail.
            (void) core::vfs::remove_native_entry_below(root, envelope / "remove.tmp");
            (void) core::vfs::remove_native_entry_below(root, envelope, core::vfs::native_cleanup::ENTRY);
            return moved.get_error();
        }
        return core::status::success();
    };
    CONJURE_TRY(move_folder(folder, false, move));
    for (const entry &item : folder.mSaved) {
        const auto removed = mCache->remove(item.record.id);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(LOG_ASSETS, "{}", removed.get_error().message());
        }
    }
    const auto purged = finish_folder_removal(*files, stage);
    if (!purged.has_value()) {
        return std::format(
          "Deleted '{}'. Files remain at '{}'. The next project start will retry. {}",
          source, stage, purged.get_error().message()
        );
    }
    return std::string{};
}

core::result<asset_meta> asset_database::read_meta(const asset_id &id) const {
    std::optional<asset_record> record = find(id);
    if (!record.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
    }
    if (record->is_sub_asset()) {
        record = find(record->parentId);
        if (!record.has_value()) {
            return core::make_error(assets_error::NOT_FOUND, std::format("primary of {} is unknown", id));
        }
    }
    return read_asset_meta(
      file_system_of(record->mountIndex),
      meta_path_of(file_path_for(record->mountIndex, record->relativePath))
    );
}

core::result<void> asset_database::write_meta(const asset_id &id, const asset_meta &meta) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::write_meta is main-thread only");
    std::optional<asset_record> record = find(id);
    if (!record.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
    }
    if (record->is_sub_asset()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "sub-assets share their primary's meta");
    }
    if (meta.id != id) {
        CONJURE_LOG_ERROR(
          LOG_ASSETS,
          "refusing to change the uuid of {} to {}: it would orphan every reference",
          id,
          meta.id
        );
        return core::error(core::error_code::INVALID_ARGUMENT, "a meta's uuid cannot change");
    }
    if (status_blocks_import(record->status)) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("asset {} is {}", id, to_string(record->status))
        );
    }

    CONJURE_TRY(ensure_writable(record->mountIndex, record->relativePath));
    const std::string filePath = file_path_for(record->mountIndex, record->relativePath);
    CONJURE_TRY(write_asset_meta(file_system_of(record->mountIndex), meta_path_of(filePath), meta));

    const asset_importer *importer = meta.importerId.empty() ? nullptr : mImporters->find(meta.importerId);
    bool importsAnew = false;
    {
        const std::unique_lock lock(mMutex);
        entry *primary = find_entry_locked(id);
        if (primary == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
        }
        importsAnew = primary->record.importerId != meta.importerId ||
          primary->record.settingsHash != canonical_settings_hash(meta.settings.root());
        // A blob header names no importer, so the stale rule cannot see a switch between two
        // importers of the same version: the flag keeps the primary stale until it is imported.
        if (primary->record.type != asset_type_id::INVALID && primary->record.importerId != meta.importerId) {
            primary->forceReimport = true;
        }
        primary->record.importerId = meta.importerId;
        primary->record.importerVersion = importer != nullptr ? importer->version() : meta.importerVersion;
        primary->record.settingsHash = canonical_settings_hash(meta.settings.root());
        if (importer == nullptr) {
            primary->record.status = asset_record_status::NO_IMPORTER;
        } else if (primary->record.status == asset_record_status::NO_IMPORTER) {
            primary->record.status = asset_record_status::OK;
        }
        const asset_record primaryRecord = primary->record;
        for (const usize child : mChildren[static_cast<usize>(primary - mEntries.data())]) {
            mEntries[child].record.importerId = primaryRecord.importerId;
            mEntries[child].record.importerVersion = primaryRecord.importerVersion;
            mEntries[child].record.settingsHash = primaryRecord.settingsHash;
            mEntries[child].record.status = primaryRecord.status;
        }
        // As at scan: a sub-asset the last import dropped stays out of the table (no record, no
        // blob); a primary that was never imported gets every sub-asset of its meta.
        const bool primaryImported = primaryRecord.type != asset_type_id::INVALID;
        for (const sub_asset_entry &sub : meta.subAssets) {
            if (find_entry_locked(sub.id) != nullptr || sub_asset_owner_locked(id, sub.id).has_value()) {
                continue;   // the uuid has a record, or another asset's meta keeps it
            }
            if (primaryImported && !mCache->contains(sub.id)) {
                continue;
            }
            entry subEntry = {};
            subEntry.record = primaryRecord;
            subEntry.record.id = sub.id;
            subEntry.record.parentId = id;
            subEntry.record.subPath = sub.subPath;
            subEntry.record.type = asset_type_id::INVALID;
            subEntry.record.payloadHash = 0;
            subEntry.record.displayName = std::string(path_utils::filename(sub.subPath));
            mEntries.push_back(std::move(subEntry));
        }
        rebuild_indexes_locked();
        rebuild_graphs_locked();
    }
    refresh_stale(std::span<const asset_id>(&id, 1));
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    // Whoever changes how a source is imported wants the result now: the caller or hot reload imports it, and hot
    // reload leaves a listed source to its turn.
    if (importsAnew && mDeferred.erase(id) && mDeferred.empty()) {
        stop_deferring_imports();
    }
    return core::status::success();
}

core::result<void> asset_database::set_importer(const asset_id &id, std::string_view importerId) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::set_importer is main-thread only");
    const asset_importer *importer = mImporters->find(importerId);
    if (importer == nullptr) {
        return core::make_error(
          assets_error::NO_IMPORTER,
          std::format("importer '{}' is not registered", importerId)
        );
    }
    CONJURE_TRY_ASSIGN(asset_meta meta, read_meta(id));
    if (meta.importerId == importer->id()) {
        return core::status::success();
    }
    // The sub-asset table stays: it is identity (D1), so the uuids of a model's meshes survive a
    // switch to another importer and back.
    meta.importerId = std::string(importer->id());
    meta.importerVersion = importer->version();
    meta.settings = importer->default_settings();
    return write_meta(id, meta);
}

namespace {
    [[nodiscard]] bool restorable_asset_name(std::string_view relative) {
        return stays_in_mount(relative) && path_utils::normalize(relative) == relative &&
          first_unportable_name(relative).empty() && relative.find('#') == std::string_view::npos &&
          !is_meta_path(relative) && !detail::is_temporary_path(relative);
    }

    /// <summary>
    /// A missing family can include both children with records and ids retained only in the .meta.
    /// Neither set may claim the same id under two names or put another id under a name already taken.
    /// </summary>
    [[nodiscard]] core::result<std::vector<asset_id>> missing_family_ids(
      const detail::database_snapshot &family,
      std::span<const std::byte> sidecar
    ) {
        const asset_record &owner = family.records.front().record;
        core::flat_hash_map<std::string, asset_id> paths = {};
        core::flat_hash_set<asset_id> ids = {};
        std::vector<asset_id> claims = {};
        for (const detail::snapshot_record &item : family.records) {
            const asset_record &record = item.record;
            const bool primary = claims.empty();
            if (record.status != asset_record_status::MISSING_SOURCE || record.mountIndex != owner.mountIndex ||
                record.relativePath != owner.relativePath || record.is_sub_asset() == primary ||
                record.parentId != (primary ? asset_id{} : owner.id) || record.id.is_null() ||
                !ids.insert(record.id).second || !paths.try_emplace(record.subPath, record.id).second) {
                return core::make_error(assets_error::CACHE_CORRUPT, "inconsistent missing asset records");
            }
            for (const std::string &side : item.sideFiles) {
                const auto parts = split_asset_path(side);
                if (!parts.has_value() || !stays_in_mount(path_utils::normalize(parts->relativePath))) {
                    return core::make_error(assets_error::CACHE_CORRUPT, "invalid side file in a missing asset");
                }
            }
            claims.push_back(record.id);
        }
        if (sidecar.empty()) {
            return claims;
        }
        std::string_view text(reinterpret_cast<const char *>(sidecar.data()), sidecar.size());
        if (text.starts_with("\xEF\xBB\xBF")) {
            text.remove_prefix(3);
        }
        CONJURE_TRY_ASSIGN(const auto meta, parse_asset_meta(text));
        if (meta.id != owner.id) {
            return core::make_error(assets_error::META_INVALID, "the .meta belongs to a different asset");
        }
        std::string_view previous = {};
        for (const sub_asset_entry &child : meta.subAssets) {
            const auto [at, added] = paths.try_emplace(child.subPath, child.id);
            if (child.subPath == previous || at->second != child.id || (added && !ids.insert(child.id).second)) {
                return core::make_error(assets_error::META_INVALID, "conflicting id for '{}'", child.subPath);
            }
            previous = child.subPath;
            if (added) {
                claims.push_back(child.id);
            }
        }
        return claims;
    }
}

core::result<std::vector<std::byte>> asset_database::capture_missing_asset(const asset_id &id) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "capture_missing_asset is main-thread only");
    CONJURE_TRY(ensure_open());
    detail::database_snapshot family = {};
    for (const asset_mount &mount : mMounts) {
        family.mountNames.push_back(mount.name);
    }
    {
        const std::shared_lock lock(mMutex);
        const entry *primary = find_entry_locked(id);
        if (primary == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, "asset {} is unknown", id);
        }
        if (primary->record.is_sub_asset() || is_transient(primary->record.status)) {
            return core::error(core::error_code::INVALID_ARGUMENT, "only a primary with a stable uuid can be saved");
        }
        const auto append = [&family](const entry &item) {
            family.records.push_back(detail::snapshot_record{
              .record = item.record,
              .dependencies = item.dependencies,
              .sideFiles = item.sideFiles
            });
            family.records.back().record.status = asset_record_status::MISSING_SOURCE;
        };
        append(*primary);
        for (const usize child : mChildren[static_cast<usize>(primary - mEntries.data())]) {
            append(mEntries[child]);
        }
    }
    const asset_record &owner = family.records.front().record;
    CONJURE_TRY(ensure_writable(owner.mountIndex, owner.relativePath));
    if (!restorable_asset_name(owner.relativePath) || is_editor_source(owner.mountIndex, owner.relativePath)) {
        const std::string_view badName = first_unportable_name(owner.relativePath);
        if (!badName.empty()) {
            return unportable_delete_name(make_asset_path(mMounts[owner.mountIndex].name, owner.relativePath), badName);
        }
        return core::error(core::error_code::INVALID_ARGUMENT, "the missing asset's name cannot be restored");
    }
    const std::string path = make_asset_path(mMounts[owner.mountIndex].name, owner.relativePath);
    const std::string file = file_path_for(owner.mountIndex, owner.relativePath);
    core::vfs::file_system &files = file_system_of(owner.mountIndex);
    const bool recordOnly = is_shadowed(id);
    std::vector<std::byte> meta = {};
    if (!recordOnly) {
        CONJURE_TRY_ASSIGN(const bool present, delete_file_present(files, file));
        if (present || find_by_path(path) != id) {
            return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' is no longer missing", path));
        }
        const std::string metaPath = meta_path_of(file);
        CONJURE_TRY_ASSIGN(const bool hasMeta, delete_file_present(files, metaPath));
        if (hasMeta) {
            CONJURE_TRY_ASSIGN(meta, files.read_file(metaPath));
            if (meta.empty()) {
                return core::make_error(assets_error::META_INVALID, "'{}' is empty", metaPath);
            }
        }
    }
    CONJURE_TRY_ASSIGN(const auto claims, missing_family_ids(family, meta));
    {
        const std::shared_lock lock(mMutex);
        for (const asset_id &claimed : claims) {
            if (claimed == id) {
                continue;
            }
            const entry *known = find_entry_locked(claimed);
            if ((known != nullptr && known->record.parentId != id) || sub_asset_owner_locked(id, claimed).has_value()) {
                return core::make_error(assets_error::DUPLICATE_UUID, "another asset owns {} in '{}'", claimed, path);
            }
        }
    }
    // Retain the exact bytes including unknown keys, whitespace and any byte order mark.
    std::vector<std::byte> backup = {};
    detail::byte_writer writer(backup);
    writer.u8_value(recordOnly ? 1 : 0);
    writer.u64_value(meta.size());
    writer.bytes(meta);
    writer.bytes(detail::write_database_snapshot(family));
    return backup;
}

core::result<void> asset_database::restore_missing_asset(
  const asset_id &id,
  std::string_view assetPath,
  std::span<const std::byte> backup
) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "restore_missing_asset is main-thread only");
    CONJURE_TRY(ensure_open());
    detail::byte_reader reader(backup);
    u8 kind = 0;
    u64 size = 0;
    std::span<const std::byte> meta = {};
    if (!reader.u8_value(kind) || !reader.u64_value(size) || size > reader.remaining() ||
        !reader.bytes(static_cast<usize>(size), meta)) {
        return core::make_error(assets_error::CACHE_CORRUPT, "missing asset backup is truncated");
    }
    const bool recordOnly = kind == 1;
    if (kind > 1 || (recordOnly && !meta.empty())) {
        return core::make_error(assets_error::CACHE_CORRUPT, "invalid missing asset backup");
    }
    CONJURE_TRY_ASSIGN(auto family, detail::parse_database_snapshot(backup.subspan(reader.cursor())));
    if (family.records.empty() || !family.taken.empty() || family.mountNames.size() != mMounts.size()) {
        return core::make_error(assets_error::CACHE_CORRUPT, "invalid missing asset backup");
    }
    const asset_record &owner = family.records.front().record;
    const u32 mount = owner.mountIndex;   // checked by parse_database_snapshot
    const std::string &relative = owner.relativePath;
    if (owner.id != id || family.mountNames[mount] != mMounts[mount].name ||
        make_asset_path(mMounts[mount].name, relative) != assetPath ||
        !restorable_asset_name(relative) || is_editor_source(mount, relative)) {
        return core::error(core::error_code::INVALID_ARGUMENT, "the backup does not name this primary asset");
    }
    CONJURE_TRY(ensure_writable(mount, relative));
    CONJURE_TRY_ASSIGN(const auto claims, missing_family_ids(family, meta));
    {
        const std::shared_lock lock(mMutex);
        for (const asset_id &claimed : claims) {
            if (find_entry_locked(claimed) != nullptr || sub_asset_owner_locked(id, claimed).has_value()) {
                return core::make_error(assets_error::DUPLICATE_UUID, "{} has a new owner", claimed);
            }
        }
    }
    core::vfs::file_system &files = file_system_of(mount);
    const std::string file = file_path_for(mount, relative);
    const std::string metaPath = meta_path_of(file);
    std::optional<usize> waiting = {};
    if (!recordOnly) {   // a record that stood beside another at its path takes nothing there, so nothing is in its way
        CONJURE_TRY_ASSIGN(const bool present, delete_file_present(files, file));
        CONJURE_TRY_ASSIGN(const bool hasMeta, delete_file_present(files, metaPath));
        bool occupied = present || hasMeta;
        const std::shared_lock lock(mMutex);
        const auto found = mIndexByPath.find(std::string(assetPath));
        if (found != mIndexByPath.end()) {
            waiting = found->second;
            occupied = occupied || mEntries[*waiting].record.status != asset_record_status::MISSING_SOURCE;
        }
        if (occupied) {
            return core::error(core::error_code::ALREADY_EXISTS, std::format("'{}' or its .meta is in use", assetPath));
        }
    }
    if (!meta.empty()) {
        const auto written = files.write_file_atomic(metaPath, meta);
        if (!written.has_value()) {
            return io_error("restore", metaPath, written.get_error());
        }
    }
    {
        const std::unique_lock lock(mMutex);
        const usize firstNew = mEntries.size();
        for (detail::snapshot_record &saved : family.records) {
            mEntries.push_back(entry{
              .record = std::move(saved.record),
              .dependencies = std::move(saved.dependencies),
              .sideFiles = std::move(saved.sideFiles)
            });
        }
        prefer_restored_family_locked(waiting, firstNew);
        rebuild_indexes_locked();
        rebuild_graphs_locked();
        detect_cycles_locked();
    }
    refresh_stale({});
    const auto saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "restored '{}', but could not save its record: {}", assetPath, saved.get_error());
    }
    return core::status::success();
}

core::result<void> asset_database::mark_source_missing(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::mark_source_missing is main-thread only");
    return set_source_status(id, false);
}

core::result<void> asset_database::mark_source_present(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::mark_source_present is main-thread only");
    return set_source_status(id, true);
}

core::result<void> asset_database::refresh_source(const asset_id &id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::refresh_source is main-thread only");
    CONJURE_TRY(ensure_open());
    constexpr u64 MAX_HASHED_BYTES = 16ull * 1024 * 1024;   // a saved video or scene of another program can be large
    const std::optional<asset_record> record = find(id);
    if (!record.has_value()) {
        return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
    }
    if (record->status != asset_record_status::NO_IMPORTER || record->is_sub_asset()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("asset {} is {}", id, to_string(record->status))
        );
    }

    // The size and write time are taken before the bytes, as by an import.
    const std::string filePath = file_path_for(record->mountIndex, record->relativePath);
    const core::result<core::vfs::file_stat> stat = file_system_of(record->mountIndex).stat(filePath);
    if (!stat.has_value() || !stat.value().isRegular) {
        return core::make_error(assets_error::NOT_FOUND, std::format("no source file at '{}'", filePath));
    }
    const i64 writeTime = static_cast<i64>(stat.value().writeTimeNanoseconds);
    if (record->sourceHash != 0 && record->sourceSize == stat.value().size && record->sourceWriteTime == writeTime) {
        return core::status::success();   // add_file() has just read it
    }
    const u64 sourceHash =
      stat.value().size > MAX_HASHED_BYTES ? 0 : hash_source(record->mountIndex, record->relativePath, {});
    {
        const std::unique_lock lock(mMutex);
        entry *primary = find_entry_locked(id);
        primary->record.sourceSize = stat.value().size;
        primary->record.sourceWriteTime = writeTime;
        primary->record.sourceHash = sourceHash;
        mRevision.fetch_add(1, std::memory_order_release);   // a record change that rebuilds no index
    }
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return core::status::success();
}

core::result<void> asset_database::save_snapshot() const {
    CONJURE_TRY(ensure_open());
    detail::database_snapshot snapshot = {};
    {
        const std::shared_lock lock(mMutex);
        for (const asset_mount &mount : mMounts) {
            snapshot.mountNames.push_back(mount.name);
        }
        for (const entry &item : mEntries) {
            if (item.record.status == asset_record_status::META_INVALID) {
                continue;   // rebuilt from the files that exist
            }
            // A copy that was left out is kept: the next start has to know it for one when the asset it was
            // copied from has moved meanwhile. load_snapshot() gives it a new transient id.
            detail::snapshot_record persisted = {};
            persisted.record = item.record;
            if (item.forceReimport || item.lostSubAsset) {
                // A missing importer on an imported record asks for a fresh import. A valid header cannot
                // reveal a changed importer, damaged payload or an outstanding refusal about a lost part.
                persisted.record.importerId.clear();
            }
            persisted.dependencies = item.dependencies;
            persisted.sideFiles = item.sideFiles;
            snapshot.records.push_back(std::move(persisted));
        }
    }
    for (const taken_uuid &item : mTaken) {
        snapshot.taken.push_back(detail::snapshot_taken_uuid{item.id, item.originalPath, item.standInHash});
    }
    const std::string path = path_utils::join(mCacheRoot, SNAPSHOT_FILE);
    core::result<void> written = mFileSystem->write_file_atomic(path, detail::write_database_snapshot(snapshot));
    if (!written.has_value()) {
        return io_error("write snapshot", path, written.get_error());
    }
    return core::status::success();
}

void asset_database::hold_snapshot() noexcept {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::hold_snapshot is main-thread only");
    ++mSnapshotHolds;
}

void asset_database::hold_cycle_check() noexcept {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::hold_cycle_check is main-thread only");
    ++mCycleHolds;
}

void asset_database::release_cycle_check() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::release_cycle_check is main-thread only");
    CONJURE_ASSERT(mCycleHolds > 0, "asset_database::release_cycle_check without a matching hold_cycle_check");
    if (mCycleHolds == 0) {
        return;   // nothing was held, so nothing waits to be checked
    }
    --mCycleHolds;
    if (mCycleHolds > 0 || !mCycleCheckDue) {
        return;
    }
    mCycleCheckDue = false;
    const std::unique_lock lock(mMutex);
    detect_cycles_locked();
    mRevision.fetch_add(1, std::memory_order_release);   // a cycle's members have a new status
}

core::result<void> asset_database::release_snapshot() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_database::release_snapshot is main-thread only");
    CONJURE_ASSERT(mSnapshotHolds > 0, "asset_database::release_snapshot without a matching hold_snapshot");
    if (mSnapshotHolds == 0) {
        return core::status::success();   // nothing was held, so nothing waits to be written
    }
    --mSnapshotHolds;
    if (mSnapshotHolds > 0 || !mSnapshotDue) {
        return core::status::success();
    }
    mSnapshotDue = false;
    return save_snapshot();
}

core::result<void> asset_database::load_snapshot() {
    const std::string path = path_utils::join(mCacheRoot, SNAPSHOT_FILE);
    core::result<std::vector<std::byte>> bytes = mFileSystem->read_file(path);
    if (!bytes.has_value()) {
        return core::make_error(assets_error::CACHE_MISS, std::format("no snapshot at '{}'", path));
    }
    core::result<detail::database_snapshot> parsed = detail::parse_database_snapshot(bytes.value());
    if (!parsed.has_value()) {
        return parsed.get_error();
    }
    const detail::database_snapshot &snapshot = parsed.value();
    // Mounts added after the snapshot's own have no records yet, and every record's mount index still holds: the next
    // scan adds what they have. An update of the engine that adds a mount then imports no project again.
    if (snapshot.mountNames.size() > mMounts.size()) {
        return core::make_error(assets_error::CACHE_CORRUPT, "snapshot mounts differ from the configured mounts");
    }
    for (usize index = 0; index < snapshot.mountNames.size(); ++index) {
        if (snapshot.mountNames[index] != mMounts[index].name) {
            return core::make_error(
              assets_error::CACHE_CORRUPT,
              "snapshot mounts differ from the configured mounts"
            );
        }
    }

    std::vector<entry> entries = {};
    entries.reserve(snapshot.records.size());
    for (const detail::snapshot_record &persisted : snapshot.records) {
        entry item = {};
        item.record = persisted.record;
        if (is_transient(item.record.status)) {
            item.record.id = transient_id();   // transient ids do not outlive the process
        }
        item.forceReimport = !item.record.is_sub_asset() && item.record.type != asset_type_id::INVALID &&
          item.record.importerId.empty();   // save_snapshot()
        item.dependencies = persisted.dependencies;
        item.sideFiles = persisted.sideFiles;
        entries.push_back(std::move(item));
    }
    {
        const std::unique_lock lock(mMutex);
        mEntries = std::move(entries);
        rebuild_indexes_locked();
        rebuild_graphs_locked();
    }
    mTaken.clear();
    for (const detail::snapshot_taken_uuid &item : snapshot.taken) {
        mTaken.push_back(taken_uuid{item.id, item.originalPath, item.standInHash});
    }
    recompute_stale();
    return core::status::success();
}

/*===========================================================================*/
/*===========================================================================*/
// Lookups

std::vector<asset_record> asset_database::records() const {
    const std::shared_lock lock(mMutex);
    std::vector<asset_record> copies = {};
    copies.reserve(mEntries.size());
    for (const entry &item : mEntries) {
        copies.push_back(item.record);
    }
    return copies;
}

usize asset_database::record_count() const {
    const std::shared_lock lock(mMutex);
    return mEntries.size();
}

std::optional<asset_record> asset_database::find(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return std::nullopt;
    }
    return found->record;
}

import_diagnostics asset_database::last_import(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found != nullptr && found->record.is_sub_asset()) {
        found = find_entry_locked(found->record.parentId);
    }
    if (found == nullptr) {
        return {};
    }
    import_diagnostics messages = found->lastImport != nullptr ? *found->lastImport : import_diagnostics{};
    messages.attempt = found->importAttempt;
    return messages;
}

void asset_database::add_import_warning(const asset_id &id, u64 attempt, std::string warning) {
    const std::unique_lock lock(mMutex);
    entry *source = find_entry_locked(id);
    if (source == nullptr || source->record.is_sub_asset() || attempt == 0 || source->importAttempt != attempt) {
        return;
    }
    auto messages = source->lastImport ? *source->lastImport : import_diagnostics{};
    messages.warnings.push_back(std::move(warning));
    source->lastImport = std::make_shared<const import_diagnostics>(std::move(messages));
}

bool asset_database::contains(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    return mIndexById.contains(id);
}

std::optional<asset_type_id> asset_database::type_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr || found->record.type == asset_type_id::INVALID) {
        return std::nullopt;
    }
    return found->record.type;
}

std::optional<asset_record_status> asset_database::status_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return std::nullopt;
    }
    return found->record.status;
}

bool asset_database::is_shadowed(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *item = find_entry_locked(id);
    if (item == nullptr || item->record.status != asset_record_status::MISSING_SOURCE) {
        return false;
    }
    const asset_record &record = item->record;
    const auto found = mIndexByPath.find(
      make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath)
    );
    return found != mIndexByPath.end() && mEntries[found->second].record.id != id;
}

std::optional<asset_id> asset_database::find_by_path(std::string_view assetPath) const {
    const std::shared_lock lock(mMutex);
    const auto found = mIndexByPath.find(std::string(assetPath));
    if (found == mIndexByPath.end()) {
        return std::nullopt;
    }
    return mEntries[found->second].record.id;
}

std::optional<asset_id> asset_database::find_by_file_path(std::string_view filePath) const {
    const std::string normalized = path_utils::normalize(filePath);
    for (u32 mountIndex = 0; mountIndex < mMounts.size(); ++mountIndex) {
        const asset_mount &mount = mMounts[mountIndex];
        if (mount.fileSystem != mFileSystem) {
            continue;
        }
        std::string_view relative = normalized;
        if (!mount.rootPath.empty()) {
            const std::string prefix = mount.rootPath + "/";
            if (!core::str::starts_with(relative, prefix)) {
                continue;
            }
            relative.remove_prefix(prefix.size());
        }
        const std::optional<asset_id> found = find_by_path(make_asset_path(mount.name, relative));
        if (found.has_value()) {
            return found;
        }
    }
    return std::nullopt;
}

bool asset_database::is_cache_path(std::string_view filePath) const {
    return is_at_or_below(path_utils::normalize(filePath), mCacheRoot);
}

bool asset_database::is_editor_path(std::string_view filePath) const {
    const std::string normalized = path_utils::normalize(filePath);
    if (is_at_or_below(normalized, mCacheRoot)) {
        return true;
    }
    return std::any_of(mMounts.begin(), mMounts.end(), [&](const asset_mount &mount) {
        if (mount.fileSystem != mFileSystem) {
            return false;
        }
        if (mount.rootPath.empty()) {
            return detail::is_in_state_folder(normalized);
        }
        return is_at_or_below(normalized, mount.rootPath) && normalized.size() > mount.rootPath.size() &&
          detail::is_in_state_folder(std::string_view(normalized).substr(mount.rootPath.size() + 1));
    });
}

std::optional<std::string> asset_database::asset_path_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return std::nullopt;
    }
    return make_asset_path(mMounts[found->record.mountIndex].name, found->record.relativePath, found->record.subPath);
}

std::optional<std::string> asset_database::file_path_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return std::nullopt;
    }
    return file_path_for(found->record.mountIndex, found->record.relativePath);
}

std::vector<std::string> asset_database::side_files_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const auto *source = find_entry_locked(id);
    return source == nullptr ? std::vector<std::string>{} : source->sideFiles;
}

std::vector<asset_id> asset_database::dependencies_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return {};
    }
    std::vector<asset_id> ids = {};
    ids.reserve(found->edgeCount);
    for (u32 edge = 0; edge < found->edgeCount; ++edge) {
        ids.push_back(mEntries[mForwardEdges[found->firstEdge + edge]].record.id);
    }
    return ids;
}

std::vector<asset_id> asset_database::dependents_of(const asset_id &id) const {
    const std::shared_lock lock(mMutex);
    const entry *found = find_entry_locked(id);
    if (found == nullptr) {
        return {};
    }
    std::vector<asset_id> ids = {};
    ids.reserve(found->reverseEdgeCount);
    for (u32 edge = 0; edge < found->reverseEdgeCount; ++edge) {
        ids.push_back(mEntries[mReverseEdges[found->firstReverseEdge + edge]].record.id);
    }
    return ids;
}

std::vector<asset_id> asset_database::owners_of_side_file(std::string_view assetPath) const {
    const std::shared_lock lock(mMutex);
    const auto found = mSideFileOwners.find(std::string(assetPath));
    if (found == mSideFileOwners.end()) {
        return {};
    }
    return found->second;
}

core::result<std::vector<asset_id>> asset_database::dependency_closure(std::span<const asset_id> roots) const {
    const std::shared_lock lock(mMutex);
    std::vector<asset_id> closure = {};
    core::flat_hash_set<usize> visited = {};
    std::vector<usize> stack = {};
    for (const asset_id &root : roots) {
        const entry *found = find_entry_locked(root);
        if (found == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, std::format("closure root {} is unknown", root));
        }
        stack.push_back(static_cast<usize>(found - mEntries.data()));
    }
    while (!stack.empty()) {
        const usize index = stack.back();
        stack.pop_back();
        if (!visited.insert(index).second) {
            continue;
        }
        const entry &item = mEntries[index];
        closure.push_back(item.record.id);
        for (u32 edge = 0; edge < item.edgeCount; ++edge) {
            stack.push_back(mForwardEdges[item.firstEdge + edge]);
        }
    }
    std::sort(closure.begin(), closure.end());
    return closure;
}

void asset_database::collect_dependents(std::span<const asset_id> roots, std::vector<asset_id> &outOrdered) const {
    const std::shared_lock lock(mMutex);
    core::flat_hash_set<usize> visited = {};
    std::deque<usize> frontier = {};
    for (const asset_id &root : roots) {
        const entry *found = find_entry_locked(root);
        if (found == nullptr) {
            continue;
        }
        const usize index = static_cast<usize>(found - mEntries.data());
        if (visited.insert(index).second) {
            frontier.push_back(index);
            outOrdered.push_back(found->record.id);
        }
    }
    while (!frontier.empty()) {
        const usize index = frontier.front();
        frontier.pop_front();
        const entry &item = mEntries[index];
        for (u32 edge = 0; edge < item.reverseEdgeCount; ++edge) {
            const usize dependent = mReverseEdges[item.firstReverseEdge + edge];
            if (visited.insert(dependent).second) {
                frontier.push_back(dependent);
                outOrdered.push_back(mEntries[dependent].record.id);
            }
        }
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

std::string asset_database::file_path_for(u32 mountIndex, std::string_view relativePath) const {
    CONJURE_ASSERT(mountIndex < mMounts.size(), "mount index {} out of range", mountIndex);
    if (mountIndex >= mMounts.size()) {
        return std::string(relativePath);
    }
    return path_utils::normalize(path_utils::join(mMounts[mountIndex].rootPath, relativePath));
}

bool asset_database::is_editor_source(u32 mountIndex, std::string_view relativePath) const {
    if (detail::is_in_state_folder(relativePath) || detail::in_folder_stage(relativePath)) {
        return true;
    }
    if (mountIndex >= mMounts.size() || mMounts[mountIndex].fileSystem != mFileSystem) {
        return false;   // the cache is on the database's own file system only
    }
    return is_at_or_below(file_path_for(mountIndex, relativePath), mCacheRoot);
}

core::vfs::file_system &asset_database::file_system_of(u32 mountIndex) const noexcept {
    CONJURE_ASSERT(mountIndex < mMounts.size(), "mount index {} out of range", mountIndex);
    if (mountIndex >= mMounts.size()) {
        return *mFileSystem;
    }
    return *mMounts[mountIndex].fileSystem;
}

core::result<void> asset_database::ensure_writable(u32 mountIndex, std::string_view relativePath) const {
    if (mountIndex < mMounts.size() && mMounts[mountIndex].access_for(relativePath) != meta_access::WRITABLE) {
        return core::error(
          core::error_code::PERMISSION_DENIED,
          std::format(
            "'{}' is in the read-only mount '{}'",
            make_asset_path(mMounts[mountIndex].name, relativePath),
            mMounts[mountIndex].name
          )
        );
    }
    return core::status::success();
}

std::optional<u32> asset_database::mount_index(std::string_view mountName) const noexcept {
    for (u32 index = 0; index < mMounts.size(); ++index) {
        if (mMounts[index].name == mountName) {
            return index;
        }
    }
    return std::nullopt;
}

const asset_database::entry *asset_database::find_entry_locked(const asset_id &id) const noexcept {
    const auto found = mIndexById.find(id);
    if (found == mIndexById.end()) {
        return nullptr;
    }
    return &mEntries[found->second];
}

asset_database::entry *asset_database::find_entry_locked(const asset_id &id) noexcept {
    const auto found = mIndexById.find(id);
    if (found == mIndexById.end()) {
        return nullptr;
    }
    return &mEntries[found->second];
}

bool asset_database::meta_unreadable_locked(const asset_record &record) const {
    const auto atSource = mIndexByPath.find(make_asset_path(mMounts[record.mountIndex].name, record.relativePath));
    return atSource != mIndexByPath.end() &&
      mEntries[atSource->second].record.status == asset_record_status::META_INVALID;
}

bool asset_database::source_declares(const asset_record &record) const {
    core::vfs::file_system &fileSystem = file_system_of(record.mountIndex);
    const std::string filePath = file_path_for(record.mountIndex, record.relativePath);
    const core::result<core::vfs::file_stat> stat = fileSystem.stat(filePath);
    const core::result<asset_meta> meta = read_asset_meta(fileSystem, meta_path_of(filePath));
    if (!stat.has_value() || !stat.value().isRegular || !meta.has_value()) {
        return false;
    }
    const std::vector<sub_asset_entry> &subAssets = meta.value().subAssets;
    return meta.value().id == record.id ||
      std::any_of(subAssets.begin(), subAssets.end(), [&record](const sub_asset_entry &sub) {
          return sub.id == record.id;
      });
}

std::optional<asset_database::sub_asset_owner> asset_database::sub_asset_owner_locked(
  const asset_id &source,
  const asset_id &subAsset
) const {
    const entry *found = find_entry_locked(subAsset);
    if (found != nullptr) {
        const asset_record &record = found->record;
        // Records that wait for a meta to be readable again are not gone, so they are not free to take.
        const bool sourceGone =
          record.status == asset_record_status::MISSING_SOURCE && !meta_unreadable_locked(record);
        if (record.is_sub_asset() && (record.parentId == source || sourceGone)) {
            // Its own already, or the record of a sub-asset whose source is gone: no asset has it now, and the
            // source that produces it takes the record over (a scan decides the same way).
            return std::nullopt;
        }
        return sub_asset_owner{
          make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath),
          true
        };
    }

    // No record: a meta keeps the uuid for a sub-asset its source does not produce now. A claim is as old as
    // the scan or import that noted it, so the meta itself decides whether it still holds. The claim of an asset
    // that was deleted since, or whose source is missing, holds nothing.
    const auto claim = mSubAssetClaims.find(subAsset);
    if (claim == mSubAssetClaims.end() || claim->second.source == source) {
        return std::nullopt;
    }
    const entry *holder = find_entry_locked(claim->second.source);
    if (holder == nullptr || holder->record.status == asset_record_status::MISSING_SOURCE) {
        return std::nullopt;
    }
    const asset_record &held = holder->record;
    const core::result<asset_meta> meta = read_asset_meta(
      file_system_of(held.mountIndex),
      meta_path_of(file_path_for(held.mountIndex, held.relativePath))
    );
    if (!meta.has_value()) {
        return std::nullopt;
    }
    for (const sub_asset_entry &sub : meta.value().subAssets) {
        if (sub.id == subAsset) {
            return sub_asset_owner{
              make_asset_path(mMounts[held.mountIndex].name, held.relativePath, sub.subPath),
              false
            };
        }
    }
    return std::nullopt;
}

core::result<void> asset_database::ensure_open() const {
    if (mCache == nullptr) {
        return not_open();
    }
    return core::status::success();
}

core::result<void> asset_database::persist_snapshot() {
    if (mSnapshotHolds > 0) {
        mSnapshotDue = true;   // release_snapshot() writes it, once for every edit made meanwhile
        return core::status::success();
    }
    return save_snapshot();
}

core::result<void> asset_database::set_source_status(const asset_id &id, bool present) {
    CONJURE_TRY(ensure_open());
    bool changed = false;
    {
        const std::unique_lock lock(mMutex);
        entry *primary = find_entry_locked(id);
        if (primary != nullptr && primary->record.is_sub_asset()) {
            primary = find_entry_locked(primary->record.parentId);
        }
        if (primary == nullptr) {
            return core::make_error(assets_error::NOT_FOUND, std::format("asset {} is unknown", id));
        }
        if (is_transient(primary->record.status)) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("asset {} is {}", id, to_string(primary->record.status))
            );
        }

        asset_record_status status = primary->record.status;
        if (!present) {
            // The import that failed is still owed when the source is back, at this path or at another.
            primary->lostSubAsset = primary->lostSubAsset || status == asset_record_status::IMPORT_FAILED;
            status = asset_record_status::MISSING_SOURCE;
        } else if (primary->record.status == asset_record_status::MISSING_SOURCE) {
            const std::string filePath = file_path_for(primary->record.mountIndex, primary->record.relativePath);
            core::result<core::vfs::file_stat> stat = file_system_of(primary->record.mountIndex).stat(filePath);
            if (!stat.has_value() || !stat.value().isRegular) {
                return core::make_error(assets_error::NOT_FOUND, std::format("no source file at '{}'", filePath));
            }
            const asset_importer *importer = mImporters->find(primary->record.importerId);
            status = importer != nullptr ? asset_record_status::OK : asset_record_status::NO_IMPORTER;
            primary->record.sourceSize = stat.value().size;
            primary->record.sourceWriteTime = static_cast<i64>(stat.value().writeTimeNanoseconds);
            primary->record.sourceHash = hash_source(
              primary->record.mountIndex,
              primary->record.relativePath,
              primary->sideFiles
            );
        }
        changed = status != primary->record.status;
        primary->record.status = status;
        if (changed) {
            mRevision.fetch_add(1, std::memory_order_release);   // a record change that rebuilds no index
        }
        const usize primaryIndex = static_cast<usize>(primary - mEntries.data());
        for (const usize child : mChildren[primaryIndex]) {
            mEntries[child].record.status = status;
            mEntries[child].record.sourceHash = primary->record.sourceHash;
        }
    }
    if (!changed) {
        return core::status::success();
    }
    refresh_stale(std::span<const asset_id>(&id, 1));   // a sub-asset id answers for its source
    core::result<void> saved = persist_snapshot();
    if (!saved.has_value()) {
        CONJURE_LOG_WARN(LOG_ASSETS, "{}", saved.get_error().message());
    }
    return core::status::success();
}

u64 asset_database::hash_source(
  u32 mountIndex,
  std::string_view relativePath,
  std::span<const std::string> sideFiles
) const {
    const std::string filePath = file_path_for(mountIndex, relativePath);
    core::result<std::vector<std::byte>> bytes = file_system_of(mountIndex).read_file(filePath);
    if (!bytes.has_value()) {
        return 0;
    }
    return hash_source_bytes(bytes.value(), sideFiles);
}

u64 asset_database::hash_source_bytes(
  std::span<const std::byte> primaryBytes,
  std::span<const std::string> sideFiles
) const {
    u64 hash = detail::fnv1a64_bytes(primaryBytes);
    std::vector<std::string> sorted(sideFiles.begin(), sideFiles.end());
    std::sort(sorted.begin(), sorted.end());
    for (const std::string &sidePath : sorted) {
        hash = detail::fnv1a64(sidePath) ^ hash;
        const std::optional<asset_path_parts> parts = split_asset_path(sidePath);
        if (!parts.has_value()) {
            continue;
        }
        const std::optional<u32> sideMount = mount_index(parts->mount);
        if (!sideMount.has_value()) {
            continue;
        }
        core::result<std::vector<std::byte>> sideBytes = file_system_of(*sideMount).read_file(
          file_path_for(*sideMount, parts->relativePath)
        );
        if (sideBytes.has_value()) {
            hash = detail::fnv1a64_bytes(sideBytes.value(), hash);
        }
    }
    return hash == 0 ? 1 : hash;   // 0 means "never hashed"
}

void asset_database::rebuild_indexes_locked() {
    // Nearly every change to the records ends here, so this is where revision() moves on. Three changes rebuild
    // no index and move it on themselves: set_source_status(), a source re-pointed in place (rebind_source) and
    // a held cycle check that runs at last (release_cycle_check). The caller holds the lock until its last
    // write, so nobody who reads the new number can still be given the records from before.
    mRevision.fetch_add(1, std::memory_order_release);
    mIndexById.clear();
    mIndexByPath.clear();
    mSideFileOwners.clear();
    mChildren.clear();
    mSharedPaths.clear();
    mIndexById.reserve(mEntries.size());
    mIndexByPath.reserve(mEntries.size());
    mChildren.resize(mEntries.size());
    std::vector<usize> sharedParts = {};
    for (usize index = 0; index < mEntries.size(); ++index) {
        const entry &item = mEntries[index];
        mIndexById.try_emplace(item.record.id, index);
        const std::string path = make_asset_path(
          mMounts[item.record.mountIndex].name,
          item.record.relativePath,
          item.record.subPath
        );
        if (!mIndexByPath.try_emplace(path, index).second) {
            mSharedPaths.insert(path);
            if (item.record.is_sub_asset()) {
                sharedParts.push_back(index);
            }
        }
        for (const std::string &sideFile : item.sideFiles) {
            mSideFileOwners[sideFile].push_back(item.record.id);
        }
    }
    // Import can append a new part after a missing one with the same path. A part may also precede its
    // primary, so wait for all source paths before preferring the part of the primary that owns the path.
    // If that primary has no such part, the first record still answers for it.
    for (const usize index : sharedParts) {
        const asset_record &part = mEntries[index].record;
        const std::string &mount = mMounts[part.mountIndex].name;
        const auto owner = mIndexByPath.find(make_asset_path(mount, part.relativePath));
        if (owner != mIndexByPath.end() && mEntries[owner->second].record.id == part.parentId) {
            mIndexByPath.at(make_asset_path(mount, part.relativePath, part.subPath)) = index;
        }
    }
    for (usize index = 0; index < mEntries.size(); ++index) {
        const entry &item = mEntries[index];
        if (!item.record.is_sub_asset()) {
            continue;
        }
        const auto parent = mIndexById.find(item.record.parentId);
        if (parent != mIndexById.end()) {
            mChildren[parent->second].push_back(index);
        }
    }
    for (auto &[sideFile, owners] : mSideFileOwners) {
        std::sort(owners.begin(), owners.end());
        owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    }
}

void asset_database::rebuild_graphs_locked() {
    mForwardEdges.clear();
    mReverseEdges.clear();
    std::vector<std::vector<usize>> reverse(mEntries.size());
    for (usize index = 0; index < mEntries.size(); ++index) {
        entry &item = mEntries[index];
        item.firstEdge = static_cast<u32>(mForwardEdges.size());
        item.edgeCount = 0;
        for (const asset_id &dependency : item.dependencies) {
            const auto found = mIndexById.find(dependency);
            if (found == mIndexById.end()) {
                continue;   // unknown dependency: resolved by the manager at load time
            }
            mForwardEdges.push_back(found->second);
            reverse[found->second].push_back(index);
            ++item.edgeCount;
        }
    }
    for (usize index = 0; index < mEntries.size(); ++index) {
        entry &item = mEntries[index];
        item.firstReverseEdge = static_cast<u32>(mReverseEdges.size());
        item.reverseEdgeCount = static_cast<u32>(reverse[index].size());
        mReverseEdges.insert(mReverseEdges.end(), reverse[index].begin(), reverse[index].end());
    }
}

void asset_database::detect_cycles_locked() {
    // Tarjan's strongly connected components in the iterative form (an explicit stack of
    // {node, next edge} frames), so a dependency chain as deep as the record table cannot
    // overflow the call stack. Every member of a component with more than one node, or with a
    // self edge, is in a cycle.
    const usize count = mEntries.size();
    std::vector<i32> index(count, -1);
    std::vector<i32> lowLink(count, 0);
    std::vector<bool> onStack(count, false);
    std::vector<bool> cyclic(count, false);
    std::vector<usize> stack = {};
    i32 nextIndex = 0;

    struct frame {
        usize node = 0;
        u32 nextEdge = 0;
    };
    std::vector<frame> frames = {};

    const auto has_self_edge = [&](usize node) {
        const entry &item = mEntries[node];
        for (u32 edge = 0; edge < item.edgeCount; ++edge) {
            if (mForwardEdges[item.firstEdge + edge] == node) {
                return true;
            }
        }
        return false;
    };

    const auto visit = [&](usize node) {
        index[node] = nextIndex;
        lowLink[node] = nextIndex;
        ++nextIndex;
        stack.push_back(node);
        onStack[node] = true;
        frames.push_back(frame{node, 0});
    };

    for (usize root = 0; root < count; ++root) {
        if (index[root] >= 0) {
            continue;
        }
        visit(root);
        while (!frames.empty()) {
            frame &current = frames.back();
            const entry &item = mEntries[current.node];
            if (current.nextEdge < item.edgeCount) {
                const usize next = mForwardEdges[item.firstEdge + current.nextEdge];
                ++current.nextEdge;
                if (index[next] < 0) {
                    visit(next);   // descend; 'current' may dangle after the push
                } else if (onStack[next]) {
                    lowLink[current.node] = std::min(lowLink[current.node], index[next]);
                }
                continue;
            }

            // Every edge of this node is explored: close its component, then fold its low link
            // into the parent frame exactly as the recursive return would.
            const usize node = current.node;
            if (lowLink[node] == index[node]) {
                std::vector<usize> component = {};
                while (true) {
                    const usize member = stack.back();
                    stack.pop_back();
                    onStack[member] = false;
                    component.push_back(member);
                    if (member == node) {
                        break;
                    }
                }
                // Which way a source that still waits for its import points is known only after it: two assets
                // whose reference was turned round, one of them imported, look like a cycle until then.
                const bool undecided = !mDeferred.empty() &&
                  std::any_of(component.begin(), component.end(), [this](usize member) {
                      const asset_record &record = mEntries[member].record;
                      return mDeferred.contains(record.is_sub_asset() ? record.parentId : record.id);
                  });
                if (!undecided && (component.size() > 1 || has_self_edge(node))) {
                    for (const usize member : component) {
                        cyclic[member] = true;
                    }
                }
            }
            frames.pop_back();
            if (!frames.empty()) {
                lowLink[frames.back().node] = std::min(lowLink[frames.back().node], lowLink[node]);
            }
        }
    }

    const auto cyclic_dependencies_of = [&](const asset_id &id) {
        std::vector<asset_id> named = {};
        for (const asset_id &dependency : mEntries[mIndexById.find(id)->second].dependencies) {
            const auto found = mIndexById.find(dependency);
            if (found != mIndexById.end() && cyclic[found->second]) {
                named.push_back(dependency);
            }
        }
        return named;
    };
    const auto path_of = [this](const asset_id &id) {
        const asset_record &record = mEntries[mIndexById.find(id)->second].record;
        return make_asset_path(mMounts[record.mountIndex].name, record.relativePath, record.subPath);
    };

    for (usize node = 0; node < count; ++node) {
        entry &item = mEntries[node];
        if (cyclic[node]) {
            if (item.record.status == asset_record_status::OK) {
                CONJURE_LOG_WARN(
                  LOG_ASSETS,
                  "'{}' (asset {}) is part of a dependency cycle, so it can never load: {}. Take one asset of the loop "
                  "out of the list that names it, such as a font's 'fallback'",
                  path_of(item.record.id),
                  item.record.id,
                  detail::loop_text(detail::shortest_loop(item.record.id, cyclic_dependencies_of), path_of)
                );
            }
            if (
              item.record.status == asset_record_status::OK || item.record.status == asset_record_status::IMPORT_FAILED
            ) {
                item.record.status = asset_record_status::CYCLIC_DEPENDENCY;
            }
        } else if (item.record.status == asset_record_status::CYCLIC_DEPENDENCY) {
            item.record.status = asset_record_status::OK;
        }
    }
}

void asset_database::recompute_stale() {
    compute_stale(nullptr);
    mStaleFingerprint = registration_fingerprint();
}

void asset_database::refresh_stale(std::span<const asset_id> primaries) {
    // What makes a source stale is its own record and its own cached files, so an edit of one asset can only
    // change that asset's answer. The exception is the registrations: a module that brings another importer
    // version or type version outdates sources no edit names, and nothing scans after it attaches, so the first
    // edit after such a change checks every source once more.
    if (registration_fingerprint() != mStaleFingerprint) {
        recompute_stale();
        return;
    }
    if (primaries.empty()) {
        return;
    }
    const std::vector<asset_id> only(primaries.begin(), primaries.end());
    compute_stale(&only);
}

void asset_database::compute_stale(const std::vector<asset_id> *only) {
    // The blob headers are read without any lock held: a scan of a large project would otherwise
    // block every lookup thread for the duration of thousands of header reads. Mutations are
    // main-thread only, so the record snapshot taken under the shared lock stays consistent with
    // the table until the result is published under the unique lock.
    struct blob_probe {
        asset_id id = {};
        cache_expectation expected = {};
        u64 payloadHash = 0;
        usize dependencyCount = 0;
    };
    struct stale_candidate {
        asset_id primary = {};
        std::vector<blob_probe> probes = {};
        bool stale = false;
    };
    std::vector<stale_candidate> candidates = {};
    {
        const std::shared_lock lock(mMutex);

        // A primary that cannot import is never stale. The full pass clears every flag before it publishes, so
        // it leaves such a primary out; a pass over chosen primaries keeps it as a candidate without probes,
        // which clears the flag it may still carry.
        const auto add_candidate = [&](usize index) {
            const entry &primary = mEntries[index];
            stale_candidate candidate = {};
            candidate.primary = primary.record.id;

            const bool importable = primary.record.status == asset_record_status::OK ||
              primary.record.status == asset_record_status::IMPORT_FAILED ||
              primary.record.status == asset_record_status::CYCLIC_DEPENDENCY;
            const asset_importer *importer = importable ? mImporters->find(primary.record.importerId) : nullptr;
            if (importer == nullptr) {
                if (only != nullptr) {
                    candidates.push_back(std::move(candidate));
                }
                return;
            }

            // The blob headers cannot rule out a forced import or a part lost during a scan.
            candidate.stale = primary.forceReimport || primary.lostSubAsset;
            const auto probe = [&](const entry &item) {
                if (item.record.type == asset_type_id::INVALID) {
                    candidate.stale = true;   // never imported
                    return;
                }
                const asset_type_desc *type = mTypes->find(item.record.type);
                if (type == nullptr) {
                    candidate.stale = true;   // the type left: its blob cannot be trusted
                    return;
                }
                blob_probe blob = {};
                blob.id = item.record.id;
                blob.expected.type = item.record.type;
                blob.expected.typeVersion = type->version;
                blob.expected.importerVersion = importer->version();
                blob.expected.sourceHash = primary.record.sourceHash;
                blob.expected.settingsHash = primary.record.settingsHash;
                blob.payloadHash = item.record.payloadHash;
                blob.dependencyCount = item.dependencies.size();
                candidate.probes.push_back(blob);
            };
            probe(primary);
            for (const usize child : mChildren[index]) {
                probe(mEntries[child]);
            }
            candidates.push_back(std::move(candidate));
        };

        if (only == nullptr) {
            for (usize index = 0; index < mEntries.size(); ++index) {
                if (!mEntries[index].record.is_sub_asset()) {
                    add_candidate(index);
                }
            }
        } else {
            core::flat_hash_set<usize> seen = {};
            for (const asset_id &id : *only) {
                const entry *found = find_entry_locked(id);
                if (found != nullptr && found->record.is_sub_asset()) {
                    found = find_entry_locked(found->record.parentId);
                }
                if (found == nullptr) {
                    continue;
                }
                const usize index = static_cast<usize>(found - mEntries.data());
                if (seen.insert(index).second) {
                    add_candidate(index);
                }
            }
        }
    }

    usize checked = 0;
    for (stale_candidate &candidate : candidates) {
        if (mCook != nullptr && !mCook->next(cook_part::SCANNING, checked++, candidates.size())) {
            return;   // the private database is about to be discarded
        }
        for (const blob_probe &blob : candidate.probes) {
            if (candidate.stale) {
                break;
            }
            core::result<cooked_blob_header> header = mCache->read_header(blob.id);
            // A process that ended between an import and the next save of the snapshot leaves a cached file that
            // is good and a record that never heard of it: its list of dependencies is the previous import's.
            candidate.stale = !header.has_value() || !asset_cache::is_valid(header.value(), blob.expected) ||
              header.value().payloadHash != blob.payloadHash ||
              header.value().dependencyCount != blob.dependencyCount;
        }
    }

    // Every mutation runs on the main thread, as this does, so a candidate's entry is still in the table.
    const std::unique_lock lock(mMutex);
    if (only == nullptr) {
        for (entry &item : mEntries) {
            item.stale = false;
        }
    }
    for (const stale_candidate &candidate : candidates) {
        entry *primary = find_entry_locked(candidate.primary);
        if (primary != nullptr) {
            primary->stale = candidate.stale;
        }
    }
}

u64 asset_database::registration_fingerprint() const {
    if (mCook != nullptr) {
        // Both registries of a captured cook are fixed for its lifetime.
        return 1;
    }
    // Compared within one process only, where the registration order is fixed, so the spans are hashed in
    // their own order.
    constexpr std::byte END_OF_TEXT{0};
    constexpr std::byte END_OF_IMPORTERS{1};
    u64 hash = detail::FNV1A64_OFFSET_BASIS;
    for (const asset_importer *importer : mImporters->importers()) {
        const std::string_view id = importer->id();
        hash = detail::fnv1a64_bytes(std::as_bytes(std::span<const char>(id.data(), id.size())), hash);
        hash = detail::fnv1a64_bytes(std::span<const std::byte>(&END_OF_TEXT, 1), hash);
        hash = detail::fnv1a64_u64(importer->version(), hash);
    }
    hash = detail::fnv1a64_bytes(std::span<const std::byte>(&END_OF_IMPORTERS, 1), hash);
    for (const asset_type_desc *type : mTypes->types()) {
        hash = detail::fnv1a64_u64(static_cast<u64>(type->id), hash);
        hash = detail::fnv1a64_u64(type->version, hash);
    }
    return hash == 0 ? u64{1} : hash;   // 0 means "no full pass yet"
}
