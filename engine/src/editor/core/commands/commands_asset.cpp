#include "editor/core/commands/command_support.h"
#include "editor/core/path_text.h"
#include "editor/core/commands/material_edit.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/undo_stack.h"
#include "editor/core/commands/asset_duplicate.h"
#include "editor/core/commands/asset_move.h"
#include "editor/core/commands/asset_undo_files.h"
#include "editor/core/commands/asset_resolution.h"
#include "editor/core/commands/model_base.h"
#include "editor/core/commands/prefab_files.h"
#include "editor/core/import_facts.h"
#include "editor/core/import_help.h"
#include "editor/core/script_source.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/project.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/sprite_sheet.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <semaphore>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// asset.* (docs/design/04_editor.md 4.4, R35): the editor-side asset database. Imports are synchronous on
// the main thread. Commands snapshot the bytes they change for asset.restore, keeping the same uuid.

namespace conjure::editor {

    struct file_stamp {
        usize size = 0;
        std::vector<u64> hashes = {};       // empty for a file too large to read for this: 'contents' alone knows it
        u64 contents = 0;                   // the number of its contents (undo_payload_store::note_placed)

        [[nodiscard]] bool is_hashed() const noexcept {
            return size == 0 || !hashes.empty();
        }

        [[nodiscard]] bool operator==(const file_stamp &other) const noexcept {
            return is_hashed() && size == other.size && hashes == other.hashes;
        }
    };

    struct import_stamp {
        std::string importer = "";
        u64 settingsHash = 0;
        u64 generatorHash = 0;

        [[nodiscard]] bool operator==(const import_stamp &) const = default;
    };

    struct kept_folder {
        assets::asset_database::folder_records records = {};
        std::shared_ptr<undo_payload> slot = {};
        std::string expected = "";
        u64 bytes = 0;
    };

    struct asset_edit {
        assets::asset_id id = {};
        std::string path = "";
        file_stamp written = {};
        std::optional<file_stamp> previous = std::nullopt;
        std::optional<file_stamp> previousMeta = std::nullopt;
        std::optional<import_stamp> settings = std::nullopt;
        std::optional<import_stamp> previousSettings = std::nullopt;
        std::filesystem::path native = {};
        std::filesystem::path resolved = {};
        std::unique_ptr<support::prefab_history> prefab = {};
        std::string command = "";
        bool folder = false;
        std::unique_ptr<kept_folder> tree = {};
        std::shared_ptr<moving::history> relocation = {};
        std::shared_ptr<duplicating::history> duplication = {};
        std::shared_ptr<resolving::history> resolution = {};
        std::shared_ptr<filing::history> files = {};
        // The older files a model's prefab took along when it was renewed: on the prefab's record, and run with it.
        std::shared_ptr<filing::history> holders = {};
        // Which way 'holders' go when this record runs, whatever History says about the step. Set on the record a
        // batch takes one half of a step back with: that one runs against the step.
        std::optional<bool> holdersUndo = std::nullopt;
        bool heldOnly = false;          // the record is about nothing but 'holders'
        bool sourceOnly = false;
        bool generated = false;
        bool settingsOnly = false;
        bool blockedRestore = false;
        bool registered = false;
        std::vector<asset_edit> together = {};
        bool removal = false;
        bool missing = false;
        bool restoreProject = true;    // a script deletion that left Game.csproj alone also leaves it alone on undo
        bool recordOnly = false;        // a missing asset whose path another one has: no file belongs to the step
        bool kept = false;
    };

    void duplicating::keep_copy(command_inverse &inverse, std::shared_ptr<duplicating::history> saved) {
        inverse.fileEdit = std::make_shared<asset_edit>();
        inverse.fileEdit->duplication = std::move(saved);
    }

    void resolving::keep_resolution(command_inverse &inverse, std::shared_ptr<resolving::history> saved) {
        inverse.fileEdit = std::make_shared<asset_edit>();
        inverse.fileEdit->resolution = std::move(saved);
    }

    void filing::keep_files(command_inverse &inverse, std::shared_ptr<filing::history> saved) {
        inverse.fileEdit = std::make_shared<asset_edit>();
        inverse.fileEdit->files = std::move(saved);
    }

    filing::history *filing::kept_files(const asset_edit *edit) noexcept {
        return edit != nullptr ? edit->files.get() : nullptr;
    }

    void filing::hold_files(command_inverse &inverse, std::shared_ptr<filing::history> saved) {
        if (inverse.fileEdit != nullptr) {
            inverse.fileEdit->holders = std::move(saved);
        }
    }

    filing::history *filing::held_files(const asset_edit *edit) noexcept {
        return edit != nullptr ? edit->holders.get() : nullptr;
    }

    void moving::keep_move(command_inverse &inverse, std::shared_ptr<moving::history> saved) {
        inverse.fileEdit = std::make_shared<asset_edit>();
        inverse.fileEdit->relocation = std::move(saved);
    }

}

namespace conjure::editor::support {

    namespace {
        constexpr usize FILE_BLOCK_BYTES = 16384;

        [[nodiscard]] file_stamp stamp(std::span<const std::byte> bytes) {
            file_stamp result = {};
            result.size = bytes.size();
            while (!bytes.empty()) {
                const auto block = bytes.first(std::min(bytes.size(), FILE_BLOCK_BYTES));
                result.hashes.push_back(core::hash::fnv1a64(block));
                bytes = bytes.subspan(block.size());
            }
            result.contents = core::hash::fnv1a64(std::as_bytes(std::span(result.hashes)));
            return result;
        }

        [[nodiscard]] bool model_pair(const asset_edit &edit) {
            return edit.together.size() == 1 && edit.together.front().generated;
        }

        [[nodiscard]] file_stamp prefab_stamp(std::string_view text) {
            const auto document = core::json::document::parse(text);
            if (!document.has_value()) {
                return {};
            }
            const auto canonical = document.value().to_canonical_string();
            return stamp(std::as_bytes(std::span(canonical)));
        }

        /// <summary>
        /// What is known of a file without reading it: its size, and the number undo_payload_store::contents_at gives
        /// its contents.
        /// </summary>
        [[nodiscard]] file_stamp stamp_of_unread(u64 size, u64 contents) {
            file_stamp result = {};
            result.size = static_cast<usize>(size);
            result.contents = contents;
            return result;
        }

        [[nodiscard]] bool absent(core::vfs::file_system &files, std::string_view path) {
            const auto status = files.stat(path);
            return !status.has_value() && status.get_error().generic_code() == core::error_code::NOT_FOUND;
        }

        [[nodiscard]] core::result<assets::asset_meta> parse_metadata(std::span<const std::byte> bytes);

        [[nodiscard]] import_stamp settings_of(const assets::asset_meta &meta) {
            const auto stamp = meta.unknown.root()["modelPrefab"];
            const u64 hash = stamp.is_valid() ? assets::canonical_settings_hash(stamp) : 0;
            return {meta.importerId, assets::canonical_settings_hash(meta.settings.root()), hash};
        }

        [[nodiscard]] std::optional<import_stamp> settings_of(std::span<const std::byte> bytes) {
            const auto parsed = parse_metadata(bytes);
            if (!parsed.has_value()) {
                return std::nullopt;
            }
            return settings_of(parsed.value());
        }

        /// <summary>
        /// A source can be unreadable for one step without having changed. Keep its undo in that case.
        /// </summary>
        [[nodiscard]] core::error cannot_verify(std::string_view path) {
            return io_error(std::format("cannot read '{}' to verify its contents", path));
        }

        /// <summary>
        /// Reject a changed size before opening the file. A coarse or restored write time alone cannot
        /// identify its contents. Check large sources in parallel through the VFS random-access handle.
        /// A file the editor itself put there is known by its file id as well. It is read only when that or a time
        /// differs; if its contents were never hashed, it counts as changed then.
        /// </summary>
        [[nodiscard]] core::result<bool> matches_file(
          editor_context &context,
          std::string_view path,
          const file_stamp &expected
        ) {
            core::vfs::file_system &files = context.filesystem();
            const auto status = files.stat(path);
            if (!status.has_value()) {
                if (status.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return false;
                }
                return cannot_verify(path);
            }
            if (!status.value().isRegular || status.value().size != expected.size) {
                return false;
            }
            assets::asset_database *database = context.asset_database();
            if (database != nullptr) {
                CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(*database, path));
                const core::result<bool> same = context.undo_payloads().is_placed(
                  database->vfs(), filePath, expected.contents, expected.is_hashed()
                );
                if (!same.has_value()) {
                    return cannot_verify(path);
                }
                if (same.value()) {
                    // The step will move or read it. One that another program holds closed is found out here, before
                    // anything of the step is done.
                    if (!files.open_read(path).has_value()) {
                        return cannot_verify(path);
                    }
                    return true;
                }
            }
            if (!expected.is_hashed()) {
                return false;
            }
            const auto input = files.open_read(path);
            if (!input.has_value() || input.value()->size() != expected.size) {
                return cannot_verify(path);
            }
            std::atomic<bool> matches = true;
            std::atomic<bool> failed = false;
            const auto verify = [&](usize begin, usize end) {
                std::array<std::byte, FILE_BLOCK_BYTES> buffer = {};
                for (usize index = begin; index < end && matches.load(std::memory_order_relaxed); ++index) {
                    const usize offset = index * FILE_BLOCK_BYTES;
                    const usize size = std::min(FILE_BLOCK_BYTES, expected.size - offset);
                    const auto count = input.value()->read_at(offset, buffer);
                    if (!count.has_value() || count.value() != size) {
                        failed.store(true, std::memory_order_relaxed);
                        return;
                    }
                    if (core::hash::fnv1a64(std::span(buffer).first(size)) != expected.hashes[index]) {
                        matches.store(false, std::memory_order_relaxed);
                        return;
                    }
                }
            };
            core::jobs::job_system *jobs = context.engine_context().jobs;
            if (jobs != nullptr && expected.size >= 1024 * 1024) {
                jobs->parallel_for(expected.hashes.size(), 4, verify);
            } else {
                verify(0, expected.hashes.size());
            }
            const auto after = files.stat(path);
            if (failed.load(std::memory_order_relaxed) || !after.has_value() || after.value().size != expected.size ||
              after.value().writeTimeNanoseconds != status.value().writeTimeNanoseconds) {
                return cannot_verify(path);
            }
            return matches.load(std::memory_order_relaxed);
        }

        /// <summary>
        /// Scripts and project settings live outside the asset mounts. A link retargeted since the write
        /// must not turn a restore into a write to some other file, even one containing the same text.
        /// </summary>
        [[nodiscard]] core::result<bool> matches_native(const asset_edit &edit, bool undo, bool &gone) {
            std::error_code error = {};
            const auto canonical = core::canonical_path(edit.native, error);
            if (error) {
                return cannot_verify(edit.path);
            }
            if (canonical != edit.resolved) {
                return false;
            }
            const bool expectWritten = undo != edit.removal;
            const auto kind = core::vfs::native_kind_of(edit.native);
            if (!kind.has_value()) {
                if (kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return cannot_verify(edit.path);
                }
                gone = expectWritten && !edit.previous.has_value();
                return !edit.previous.has_value();
            }
            if (kind.value() != core::vfs::native_entry_kind::REGULAR_FILE ||
              (!expectWritten && !edit.previous.has_value())) {
                return false;
            }
            const file_stamp &expected = expectWritten ? edit.written : *edit.previous;
            const auto nativeFile = core::native_path(edit.native);
            const auto size = std::filesystem::file_size(nativeFile, error);
            if (error) {
                return cannot_verify(edit.path);
            }
            if (size != expected.size) {
                return false;
            }
            const auto modified = std::filesystem::last_write_time(nativeFile, error);
            if (error) {
                return cannot_verify(edit.path);
            }
            std::ifstream input(nativeFile, std::ios::binary);
            if (!input) {
                return cannot_verify(edit.path);
            }
            std::array<char, FILE_BLOCK_BYTES> buffer = {};
            usize remaining = expected.size;
            for (const u64 hash : expected.hashes) {
                const usize count = std::min(remaining, buffer.size());
                if (!input.read(buffer.data(), static_cast<std::streamsize>(count))) {
                    return cannot_verify(edit.path);
                }
                if (core::hash::fnv1a64(std::as_bytes(std::span(buffer).first(count))) != hash) {
                    return false;
                }
                remaining -= count;
            }
            if (input.peek() != std::char_traits<char>::eof() || input.bad() ||
              std::filesystem::file_size(nativeFile, error) != size || error ||
              std::filesystem::last_write_time(nativeFile, error) != modified || error) {
                return cannot_verify(edit.path);
            }
            return true;
        }

        [[nodiscard]] core::result<bool> vacant(core::vfs::file_system &files, std::string_view path) {
            const auto status = files.stat(path);
            if (status.has_value()) {
                return false;
            }
            if (status.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return true;
            }
            return cannot_verify(path);
        }

        /// <summary>
        /// A directory can contain a file kept by a later inverse, or a new file unrelated to the step.
        /// Independent drops already report unrelated leftovers together and discard their redo tail.
        /// </summary>
        [[nodiscard]] core::result<bool> prepare_folder(
          editor_context &context,
          const std::string &path,
          bool create,
          std::span<const command_inverse> independent
        ) {
            auto &files = context.filesystem();
            const auto status = files.stat(path);
            if (!status.has_value()) {
                if (status.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return create;
                }
                return cannot_verify(path);
            }
            if (!status.value().isDirectory) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Kept '{}' because a file now occupies the folder's path.", path);
                return false;
            }
            if (create) {
                return false;
            }
            bool empty = true;
            const auto listed = files.enumerate(
              path, core::vfs::enumerate_flags::NONE, [&](std::string_view, const core::vfs::file_stat &) {
                  empty = false;
              }
            );
            if (!listed.has_value()) {
                return read_failure(path, listed.get_error());
            }
            if (empty) {
                return true;
            }
            if (!independent.empty()) {
                const auto prefix = path + "/";
                if (std::ranges::none_of(independent, [&](const command_inverse &inverse) {
                    return inverse.fileEdit && inverse.fileEdit->kept && inverse.fileEdit->path.starts_with(prefix);
                })) {
                    return io_error(std::format("cannot remove '{}': directory is not empty", path));
                }
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "Kept folder '{}' because it is not empty.", path);
            return false;
        }

        /// <summary>
        /// Whether the args of an asset.restore carry the source's bytes or name the undo file that holds them.
        /// </summary>
        [[nodiscard]] bool has_contents(const core::json::value &args) {
            return args.contains("contentBase64") || args.contains("contentFile");
        }

        struct file_check {
            bool gone = false;
            bool sidecar = false;
            std::string moved = "";
        };

        [[nodiscard]] core::result<bool> matches_edit(
          editor_context &context,
          const asset_edit &edit,
          bool undo,
          file_check &check
        ) {
            check = {};
            bool &gone = check.gone;
            if (!edit.native.empty()) {
                return matches_native(edit, undo, gone);
            }
            assets::asset_database *database = context.asset_database();
            if (database == nullptr) {
                return false;
            }
            if (edit.generated || model_pair(edit)) {
                CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, edit.path));
                if (blocked) {
                    return false;
                }
            }
            const auto owner = database->asset_path_of(edit.id);
            if (owner.has_value() && *owner != edit.path) {
                check.moved = *owner;
                return false;
            }
            if (edit.recordOnly) {
                // What is at the path is another asset's, whatever happened to it since.
                gone = !undo && !owner.has_value();
                if (undo || gone) {
                    return !owner.has_value();
                }
                const auto family = database->capture_missing_asset(edit.id);
                return family.has_value() && stamp(family.value()) == edit.written;
            }
            const auto atPath = database->find_by_path(edit.path);
            core::vfs::file_system &files = context.filesystem();
            const std::string metaPath = assets::meta_path_of(edit.path);
            const bool expectWritten = undo != edit.removal;
            CONJURE_TRY_ASSIGN(const bool missing, vacant(files, edit.path));
            if (!expectWritten && !edit.previous.has_value()) {
                // Another missing record may also be waiting here. Only a live file occupies the path.
                if (!missing || edit.registered != owner.has_value() ||
                  (atPath.has_value() && *atPath != edit.id &&
                    database->status_of(*atPath) != assets::asset_record_status::MISSING_SOURCE)) {
                    return false;
                }
                check.sidecar = true;
                if (edit.previousMeta.has_value()) {
                    return matches_file(context, metaPath, *edit.previousMeta);
                }
                // Only a registered move claims this id. A refused copy may have the very same
                // sidecar and is waiting for this restore to return ownership to the original (F299).
                return vacant(files, metaPath);
            }
            if (atPath.has_value() && *atPath != edit.id) {
                return false;
            }
            CONJURE_TRY_ASSIGN(const bool noMeta, vacant(files, metaPath));
            if (missing && noMeta && !edit.previous.has_value() && !edit.missing) {
                // A client may already have removed the record as well as the file.
                gone = !owner.has_value() && !atPath.has_value();
                return gone || (owner == edit.path && atPath == edit.id);
            }
            if (owner != edit.path || atPath != edit.id) {
                return false;
            }
            check.sidecar = true;
            if (edit.missing) {
                const auto family = database->capture_missing_asset(edit.id);
                if (!family.has_value()) {
                    const auto code = family.get_error().generic_code();
                    if (code == core::error_code::IO_FAILURE || code == core::error_code::PERMISSION_DENIED) {
                        return cannot_verify(metaPath);
                    }
                    return false;
                }
                if (family.value().size() != edit.written.size) {
                    return false;
                }
                return stamp(family.value()).hashes == edit.written.hashes;
            }
            if (!noMeta) {
                const auto bytes = files.read_file(metaPath);
                if (!bytes.has_value()) {
                    return cannot_verify(metaPath);
                }
                const auto meta = parse_metadata(bytes.value());
                if (!meta.has_value() || meta.value().id != edit.id) {
                    return false;
                }
                // A recook may have assigned new sub-asset ids. Only importer and settings belong to this step.
                const auto &expected = expectWritten ? edit.settings : edit.previousSettings;
                if (!edit.sourceOnly && expected != settings_of(meta.value())) {
                    return false;
                }
            } else if (!edit.sourceOnly) {
                return false;
            }
            if (missing && !edit.previous.has_value()) {
                // Still remove our own record and orphaned sidecar and undo any scene changes.
                return true;
            }
            check.sidecar = false;
            if (edit.settingsOnly) {
                if (missing) {
                    return path_not_found(std::format("the model source is missing at '{}'", edit.path));
                }
                return true;
            }
            const auto &expected = expectWritten ? edit.written : *edit.previous;
            if (edit.generated) {
                const auto text = files.read_file(edit.path);
                if (!text.has_value()) {
                    if (text.get_error().generic_code() == core::error_code::NOT_FOUND) {
                        return false;
                    }
                    return cannot_verify(edit.path);
                }
                const auto &bytes = text.value();
                return !bytes.empty() &&
                  expected == prefab_stamp({reinterpret_cast<const char *>(bytes.data()), bytes.size()});
            }
            return matches_file(context, edit.path, expected);
        }

        /// <summary>
        /// Whether the file a step put in the place of another one is gone, and nothing else has the place: the undo
        /// then brings the other one back all the same. Never for a step that only changed import settings, which has
        /// no file to put there.
        /// </summary>
        [[nodiscard]] core::result<bool> is_place_free(editor_context &context, const asset_edit &edit) {
            const assets::asset_database *database = context.asset_database();
            if (database == nullptr || edit.removal || edit.settingsOnly || !edit.previous.has_value() ||
              (!edit.together.empty() && !model_pair(edit))) {
                return false;
            }
            const auto atPath = database->find_by_path(edit.path);
            if (atPath.has_value() && *atPath != edit.id) {
                return false;
            }
            return vacant(context.filesystem(), edit.path);
        }

        /// <summary>
        /// A replayed batch still needs its children's inverses in case a later child fails. Outside a
        /// batch a command taking a step back needs only the local backups that protect a failed write.
        /// </summary>
        [[nodiscard]] bool needs_asset_history(const command_invocation &invocation) {
            return !invocation.takingBack || invocation.context.dispatcher().in_batch();
        }

        /// <summary>
        /// needs_asset_history(), unless the record would be too large and the request allows a run without one
        /// (command_dispatcher::reserve_undo).
        /// </summary>
        [[nodiscard]] bool keeps_undo_record(const command_invocation &invocation) {
            return needs_asset_history(invocation) && invocation.unrecordedReason.empty();
        }

        /// <summary>
        /// Makes 'outcome' that of a run without an undo record.
        /// </summary>
        void mark_unrecorded(const command_invocation &invocation, command_outcome &outcome) {
            outcome.inverse.reset();
            outcome.replay.reset();
            outcome.unrecorded = true;
            outcome.unrecordedReason = invocation.unrecordedReason;
        }

        /// <summary>
        /// The memory a file of 'bytes' takes as base64 in the arguments of a request.
        /// </summary>
        [[nodiscard]] constexpr u64 base64_size(u64 bytes) noexcept {
            return (bytes + 2) / 3 * 4;
        }

        /// <summary>
        /// Asks for room to undo a change of the file at 'filePath' (reserve_undo), before anything is changed. The
        /// file counts on disk when an undo file would take it, otherwise in memory; one that is not there needs none.
        /// </summary>
        [[nodiscard]] core::result<void> reserve_undo_of_file(
          command_invocation &invocation,
          core::vfs::file_system &files,
          std::string_view filePath,
          std::string_view label
        ) {
            if (!needs_asset_history(invocation)) {
                return core::result<void>::success();
            }
            const core::result<core::vfs::file_stat> status = files.stat(filePath);
            const u64 bytes = status.has_value() && status.value().isRegular ? status.value().size : 0;
            undo_size size = {};
            if (invocation.context.undo_payloads().available() && bytes > undo_payload_store::INLINE_LIMIT) {
                size.disk = bytes;
            } else {
                size.memory = static_cast<usize>(base64_size(bytes));
            }
            CONJURE_TRY(invocation.context.dispatcher().reserve_undo(invocation, label, size));
            return core::result<void>::success();
        }

        /// <summary>
        /// For files of 'bytes' the undo folder did not take: success when memory can hold them instead, and when the
        /// request allows a run without a record (keeps_undo_record() is false then). Undo and redo are not limited.
        /// </summary>
        [[nodiscard]] core::result<void> admit_in_memory(
          command_invocation &invocation,
          u64 bytes,
          std::string_view label,
          const core::error &cause
        ) {
            if (invocation.takingBack || base64_size(bytes) <= invocation.context.undo().memory_budget()) {
                return core::result<void>::success();
            }
            CONJURE_TRY(invocation.context.dispatcher().refuse_undo_files(invocation, label, bytes, cause.message()));
            return core::result<void>::success();
        }

        core::result<assets::asset_database *> require_database(editor_context &context) {
            assets::asset_database *database = context.asset_database();
            if (database == nullptr) {
                return not_available("the asset database is not available (cooked project or no project)");
            }
            return database;
        }

        core::json::document describe_record(
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            const std::optional<std::string> path = database.asset_path_of(record.id);
            std::string typeName = "";
            const assets::asset_type_desc *type = database.types().find(record.type);
            if (type != nullptr) {
                typeName = type->name;
            }
            return core::json::object({
              {"uuid", record.id.to_string()},
              {"path", path.value_or("")},
              {"type", typeName},
              {"status", assets::to_string(record.status)},
              {"importer", std::string_view(record.importerId)},
              {"displayName", std::string_view(record.displayName)},
              {"subPath", std::string_view(record.subPath)},
              {"parent", record.parentId.is_null() ? std::string("") : record.parentId.to_string()},
            });
        }

        core::json::document sub_assets_of(const assets::asset_database &database, const assets::asset_id &id) {
            core::json::document list = core::json::document::array();
            for (const assets::asset_record &record : database.records()) {
                if (record.parentId == id) {
                    const assets::asset_type_desc *type = database.types().find(record.type);
                    list.push_back(core::json::object({
                      {"uuid", record.id.to_string()},
                      {"name", std::string_view(record.subPath)},
                      {"type", type != nullptr ? std::string_view(type->name) : std::string_view("")},
                    }));
                }
            }
            return list;
        }

        /// <summary>
        /// An importer switch restores only the sidecar. The source can change independently between steps.
        /// </summary>
        [[nodiscard]] command_inverse restore_metadata(std::string_view path, std::span<const std::byte> meta) {
            return {"asset.restore", core::json::object({{"path", path}, {"metaBase64", base64_encode(meta)}})};
        }

        /// <summary>
        /// Parse without normalising the original bytes kept for undo.
        /// </summary>
        [[nodiscard]] core::result<assets::asset_meta> parse_metadata(std::span<const std::byte> bytes) {
            std::string_view text = bytes.empty() ? std::string_view{} :
              std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            // Match read_asset_meta, retaining any marker in the exact undo payload.
            if (text.starts_with("\xEF\xBB\xBF")) {
                text.remove_prefix(3);
            }
            return assets::parse_asset_meta(text);
        }

        /// <summary>
        /// The number of the contents that a command is about to take from 'filePath', to be handed on with the file
        /// (undo_payload::set_contents): under another name nothing would find it again. History ('fromHistory') has
        /// compared the file with its step by the noted number, so that one stays even if something but the contents
        /// has changed since.
        /// </summary>
        [[nodiscard]] u64 contents_before(
          editor_context &context,
          const core::vfs::file_system &files,
          std::string_view filePath,
          bool fromHistory
        ) {
            undo_payload_store &store = context.undo_payloads();
            const std::optional<u64> noted = fromHistory ? store.noted_contents(files, filePath) : std::nullopt;
            return noted.has_value() ? *noted : store.contents_at(files, filePath);
        }

        /// <summary>
        /// The source bytes and .meta text of a primary asset, for asset.restore. With 'contents' the request names
        /// that undo file in place of the bytes, which are not read, however large: the caller moves the source there.
        /// </summary>
        core::result<command_inverse> restore_inverse_for(
          editor_context &context,
          assets::asset_database &database,
          const assets::asset_id &id,
          bool deleting = false,
          std::span<const assets::sub_asset_entry> children = {},
          const std::shared_ptr<undo_payload> &contents = nullptr
        ) {
            const std::optional<assets::asset_record> record = database.find(id);
            if (!record.has_value()) {
                return core::make_error(
                  protocol_error_code::ASSET_NOT_FOUND,
                  std::format("no asset {}", id.to_string())
                );
            }
            const assets::asset_id primary = record->parentId.is_null() ? id : record->parentId;
            const std::optional<std::string> assetPath = database.asset_path_of(primary);
            const std::optional<std::string> filePath = database.file_path_of(primary);
            if (!assetPath.has_value() || !filePath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the asset has no source file");
            }
            core::vfs::file_system &files = source_files(database, primary);
            command_inverse inverse = {};
            inverse.name = "asset.restore";
            inverse.args = core::json::object({{"path", *assetPath}});
            file_stamp source = {};
            if (contents != nullptr) {
                if (deleting) {
                    const core::result<core::vfs::file_stat> status = files.stat(*filePath);
                    if (!status.has_value()) {
                        return read_failure(*filePath, status.get_error());
                    }
                    // A step of history has named the payload before, and its file.
                    const bool fromHistory = contents->contents().has_value();
                    contents->set_contents(contents_before(context, files, *filePath, fromHistory));
                    source = stamp_of_unread(status.value().size, *contents->contents());
                }
                inverse.args.set("contentFile", contents->name());
                inverse.payloads.push_back(contents);
            } else {
                const core::result<std::vector<std::byte>> bytes = files.read_file(*filePath);
                if (!bytes.has_value()) {
                    return read_failure(*filePath, bytes.get_error());
                }
                if (deleting) {
                    source = stamp(bytes.value());
                }
                inverse.args.set("contentBase64", base64_encode(bytes.value()));
            }
            core::result<std::vector<std::byte>> meta = files.read_file(assets::meta_path_of(*filePath));
            if (deleting && !meta.has_value() && meta.get_error().generic_code() == core::error_code::NOT_FOUND) {
                // Its source still exists. Restoring without a sidecar would allocate a new primary and children.
                assets::asset_meta recovered = {};
                recovered.id = primary;
                recovered.importerId = record->importerId;
                recovered.importerVersion = record->importerVersion;
                const auto *importer = database.importers().find(recovered.importerId);
                if (importer != nullptr) {
                    recovered.settings = importer->default_settings();
                }
                recovered.subAssets.assign(children.begin(), children.end());
                const auto text = assets::serialize_asset_meta(recovered);
                const auto sidecar = std::as_bytes(std::span(text));
                meta = std::vector<std::byte>(sidecar.begin(), sidecar.end());
            }
            if (meta.has_value()) {
                inverse.args.set("metaBase64", base64_encode(meta.value()));
            } else if (deleting) {
                return io_error(std::format("cannot back up '{}.meta': {}", *filePath, meta.get_error().message()));
            }
            if (deleting) {
                auto edit = std::make_shared<asset_edit>();
                edit->id = primary;
                edit->path = *assetPath;
                edit->written = std::move(source);
                edit->settings = settings_of(meta.value());
                edit->removal = true;
                inverse.fileEdit = std::move(edit);
            }
            return inverse;
        }

        /// <summary>
        /// The bytes of the file at 'filePath' as they are now, for asset.restore to put back. std::nullopt when
        /// nothing is there, and when the entry there is no regular file: a directory, which the write that follows
        /// refuses, or a special file on POSIX (a FIFO, a socket), which the restore replaces and a refused .meta
        /// then removes. A path that cannot be examined, and a file that cannot be read, are the error
        /// read_failure gives.
        /// </summary>
        [[nodiscard]] core::result<std::optional<std::vector<std::byte>>> current_contents(
          core::vfs::file_system &files,
          std::string_view filePath
        ) {
            const core::result<core::vfs::file_stat> status = files.stat(filePath);
            if (!status.has_value()) {
                if (status.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return std::optional<std::vector<std::byte>>();
                }
                return read_failure(filePath, status.get_error());
            }
            if (!status.value().isRegular) {
                return std::optional<std::vector<std::byte>>();
            }
            core::result<std::vector<std::byte>> bytes = files.read_file(filePath);
            if (!bytes.has_value()) {
                return read_failure(filePath, bytes.get_error());
            }
            return std::optional<std::vector<std::byte>>(std::move(bytes).value());
        }

        /// <summary>
        /// A source file and its .meta as they were before a command wrote over them (code sweep F090), so that a
        /// command failing after its write can put both back (put_back_source, roll_back_source).
        /// </summary>
        struct source_backup {
            std::string filePath = "";
            std::optional<std::vector<std::byte>> content = std::nullopt;     // nullopt: no regular file was there
            std::optional<std::vector<std::byte>> meta = std::nullopt;        // nullopt: no regular .meta was there
            bool registered = false;                                          // the database held a record for it
            bool large = false;             // a file too large to hold in 'content' was there
            u64 largeSize = 0;              // its size
            u64 contents = 0;               // the number of its contents, of a small one too (contents_before)
            std::optional<core::vfs::native_file_identity> identity = std::nullopt;     // back_up_replaced; if known
            std::string aside = "";         // where it lies while the command writes its place (set_aside)

            /// <summary>
            /// Whether a file was there.
            /// </summary>
            [[nodiscard]] bool has_file() const noexcept {
                return large || content.has_value();
            }

            /// <summary>
            /// The end of an error message that says where the file lies; "" while it is not aside.
            /// </summary>
            [[nodiscard]] std::string aside_note() const {
                return aside.empty() ? std::string() : std::format("; the old file lies at '{}'", aside);
            }
        };

        [[nodiscard]] std::optional<import_stamp> current_settings(editor_context &context, std::string_view path) {
            const auto meta = assets::read_asset_meta(context.filesystem(), assets::meta_path_of(path));
            if (!meta.has_value()) {
                return std::nullopt;
            }
            return settings_of(meta.value());
        }

        [[nodiscard]] asset_edit &append_file(command_inverse &inverse) {
            if (!inverse.fileEdit) {
                inverse.fileEdit = std::make_shared<asset_edit>();
                return *inverse.fileEdit;
            }
            return inverse.fileEdit->together.emplace_back();
        }

        void record_settings_edit(
          command_inverse &inverse,
          const assets::asset_id &id,
          std::string_view path,
          const assets::asset_meta &before,
          std::optional<import_stamp> after
        ) {
            auto &edit = append_file(inverse);
            edit.settingsOnly = true;
            edit.id = id;
            edit.path = path;
            edit.previous.emplace();
            edit.previousSettings = settings_of(before);
            edit.settings = std::move(after);
        }

        /// <summary>
        /// The guard of a step that put a file at 'path' where 'before' was.
        /// </summary>
        void guard_file(
          editor_context &context,
          command_outcome &outcome,
          const assets::asset_id &id,
          std::string_view path,
          file_stamp written,
          const source_backup &before
        ) {
            auto edit = std::make_shared<asset_edit>();
            edit->id = id;
            edit->path = path;
            edit->written = std::move(written);
            edit->registered = before.registered;
            edit->settings = current_settings(context, path);
            edit->previousSettings = before.meta.has_value() ? settings_of(*before.meta) : edit->settings;
            if (before.has_file()) {
                edit->previous = before.large ? stamp_of_unread(before.largeSize, before.contents) :
                  stamp(*before.content);
                edit->previous->contents = before.contents;
            } else if (before.meta.has_value()) {
                edit->previousMeta = stamp(*before.meta);
            }
            outcome.inverse->fileEdit = std::move(edit);
        }

        /// <summary>
        /// The source at 'filePath' (a database file path) and its .meta as they are now, and whether the database
        /// has a record for it. The errors of current_contents().
        /// </summary>
        [[nodiscard]] core::result<source_backup> back_up_source(
          editor_context &context,
          assets::asset_database &database,
          std::string_view filePath,
          bool fromHistory = false
        ) {
            source_backup backup = {};
            backup.filePath = std::string(filePath);
            backup.contents = contents_before(context, database.vfs(), filePath, fromHistory);
            CONJURE_TRY_ASSIGN(backup.content, current_contents(database.vfs(), filePath));
            CONJURE_TRY_ASSIGN(backup.meta, current_contents(database.vfs(), assets::meta_path_of(filePath)));
            backup.registered = database.find_by_file_path(filePath).has_value();
            return backup;
        }

        /// <summary>
        /// back_up_source() for a command that puts another file in the place of the source: one above the inline limit
        /// is not read, and set_aside() moves it out of the way once the new file is written.
        /// </summary>
        [[nodiscard]] core::result<source_backup> back_up_replaced(
          editor_context &context,
          assets::asset_database &database,
          std::string_view filePath,
          bool fromHistory = false
        ) {
            core::vfs::file_system &files = database.vfs();
            const std::optional<core::vfs::native_file_identity> identity = identify_file(files, filePath);
            const core::result<core::vfs::file_stat> status = files.stat(filePath);
            const bool large = context.undo_payloads().available() && status.has_value() &&
              status.value().isRegular && status.value().size > undo_payload_store::INLINE_LIMIT;
            if (!large) {
                CONJURE_TRY_ASSIGN(source_backup whole, back_up_source(context, database, filePath, fromHistory));
                whole.identity = identity;
                return whole;
            }
            source_backup backup = {};
            backup.filePath = std::string(filePath);
            backup.large = true;
            backup.largeSize = status.value().size;
            backup.contents = contents_before(context, files, filePath, fromHistory);
            backup.identity = identity;
            CONJURE_TRY_ASSIGN(backup.meta, current_contents(files, assets::meta_path_of(filePath)));
            backup.registered = database.find_by_file_path(filePath).has_value();
            return backup;
        }

        /// <summary>
        /// Renames a large file of 'backup' to a name beside it, as a deletion does, so that the command can put
        /// another one in its place and bring it back if that fails. A crash in between leaves the file there, and the
        /// next scan names it. A small one is written over, unless the command needs an empty place ('vacate'). An
        /// error, with nothing done, when another program has written the file since the backup: writing the new one
        /// can take a while, and nobody has agreed to lose what came meanwhile.
        /// </summary>
        [[nodiscard]] core::result<void> set_aside(
          core::vfs::file_system &files,
          source_backup &backup,
          bool vacate = false
        ) {
            if (!backup.large && !(vacate && backup.content.has_value())) {
                return core::result<void>::success();
            }
            if (is_read_only_file(files, backup.filePath)) {
                return io_error("the file is read-only");       // as a replacement answers; a rename would go through
            }
            if (backup.identity.has_value()) {
                const std::optional<core::vfs::native_file_identity> now = identify_file(files, backup.filePath);
                if (!now.has_value() || !now->same_file_and_time(*backup.identity)) {
                    return io_error("another program has just changed the file");
                }
            }
            CONJURE_TRY_ASSIGN(std::string aside, assets::set_aside_name(files, backup.filePath));
            CONJURE_TRY(files.rename(backup.filePath, aside));
            backup.aside = std::move(aside);
            return core::result<void>::success();
        }

        /// <summary>
        /// Puts a file with 'bytes' where the file of 'backup' is, in one step (docs/design/10_core.md C11): a write
        /// that fails part way, or a replace the system refuses, leaves the old file as it was. A large one is set
        /// aside, but only once the new file is complete, so its place is empty just between two renames.
        /// </summary>
        [[nodiscard]] core::result<void> replace_source(
          core::vfs::file_system &files,
          source_backup &backup,
          std::span<const std::byte> bytes
        ) {
            if (!backup.large) {
                return files.write_file_atomic(backup.filePath, bytes);
            }
            const std::string beside = name_beside(backup.filePath);
            CONJURE_TRY(files.write_file_atomic(beside, bytes));
            core::result<void> cleared = set_aside(files, backup);
            if (!cleared.has_value()) {
                (void) files.remove(beside);
                return cleared;
            }
            return place_beside(files, beside, backup.filePath);
        }

        /// <summary>
        /// replace_source() with the file 'source' has: moved, or copied beside its place first where no move will do.
        /// </summary>
        [[nodiscard]] core::result<void> replace_source(
          editor_context &context,
          core::vfs::file_system &files,
          source_backup &backup,
          undo_payload &source
        ) {
            undo_payload_store &store = context.undo_payloads();
            if (!backup.has_file()) {
                return store.give_back(source, files, backup.filePath);
            }
            CONJURE_TRY_ASSIGN(const std::string beside, store.copy_beside(source, files, backup.filePath));
            core::result<void> cleared = set_aside(files, backup, true);
            if (!cleared.has_value()) {
                if (!beside.empty()) {
                    (void) files.remove(beside);
                }
                return cleared;
            }
            return beside.empty() ? store.give_back(source, files, backup.filePath) :
              store.place_copy(source, files, beside, backup.filePath);
        }

        /// <summary>
        /// Gives the file at 'filePath' the bytes it had, or removes the regular file a command left there when it
        /// had none. An entry that is no regular file (a directory) is left alone: current_contents() never read one,
        /// so the command did not make it.
        /// </summary>
        [[nodiscard]] core::result<void> put_back_file(
          core::vfs::file_system &files,
          std::string_view filePath,
          const std::optional<std::vector<std::byte>> &bytes
        ) {
            if (bytes.has_value()) {
                return files.write_file_atomic(filePath, *bytes);
            }
            const core::result<core::vfs::file_stat> status = files.stat(filePath);
            if (!status.has_value() || !status.value().isRegular) {
                return core::result<void>::success();
            }
            return files.remove(filePath);
        }

        /// <summary>
        /// Removes the file that lies aside, once nothing needs it any more.
        /// </summary>
        void drop_aside(core::vfs::file_system &files, source_backup &backup) {
            if (backup.aside.empty()) {
                return;
            }
            const core::result<void> removed = files.remove(backup.aside);
            if (!removed.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Cannot remove the replaced file: {}.", removed.get_error().message());
            }
            backup.aside.clear();
        }

        /// <summary>
        /// put_back_file for the source of 'backup', which may lie aside (set_aside).
        /// </summary>
        [[nodiscard]] core::result<void> put_back_content(core::vfs::file_system &files, const source_backup &backup) {
            if (!backup.aside.empty()) {
                CONJURE_TRY(put_back_file(files, backup.filePath, std::nullopt));
                return files.rename(backup.aside, backup.filePath);
            }
            if (backup.large) {
                return core::result<void>::success();       // it never left its place
            }
            return put_back_file(files, backup.filePath, backup.content);
        }

        /// <summary>
        /// Puts the source and the .meta of 'backup' back as they were (put_back_content, put_back_file), the .meta
        /// last, as the commands write them.
        /// </summary>
        [[nodiscard]] core::result<void> put_back_source(core::vfs::file_system &files, const source_backup &backup) {
            CONJURE_TRY(put_back_content(files, backup));
            return put_back_file(files, assets::meta_path_of(backup.filePath), backup.meta);
        }

        /// <summary>
        /// Notes the source that is in its place again with the number it had: by now the note of its path is of the
        /// file that took the place. A large one that never lay aside never left, and whatever another program made of
        /// it meanwhile is not ours.
        /// </summary>
        void note_put_back(editor_context &context, core::vfs::file_system &files, const source_backup &backup) {
            if (backup.content.has_value() || !backup.aside.empty()) {
                context.undo_payloads().note_placed(files, backup.filePath, backup.contents);
            }
        }

        /// <summary>
        /// 'failure' with 'note' after its message, under the same protocol code (IO_ERROR for a failure of another
        /// category, which the editor's handlers never answer).
        /// </summary>
        [[nodiscard]] core::error with_note(const core::error &failure, std::string_view note) {
            const std::string message = std::format("{}; {}", failure.message(), note);
            if (failure.is_category<protocol_error_code>()) {
                return core::make_error(static_cast<protocol_error_code>(failure.code()), std::string_view(message));
            }
            return io_error(message);
        }

        /// <summary>
        /// Undoes what a command that failed after writing over 'backup' changed, so it leaves the asset as it was
        /// (code sweep F090, D4): a record the command added is dropped with the files it wrote
        /// (asset_database::delete_asset), both files get their old bytes back or are removed again, and an asset that
        /// was registered and had its source is cooked again from those bytes. Answers 'failure', with a note when
        /// the files could not be put back, which 'outPutBack' tells as well, or the old asset not cooked again.
        /// </summary>
        [[nodiscard]] core::error roll_back_source(
          editor_context &context,
          assets::asset_database &database,
          const source_backup &backup,
          const core::error &failure,
          bool *outPutBack = nullptr
        ) {
            if (outPutBack != nullptr) {
                *outPutBack = false;
            }
            const std::optional<assets::asset_id> now = database.find_by_file_path(backup.filePath);
            if (now.has_value() && !backup.registered) {
                const core::result<void> dropped = database.delete_asset(*now);
                if (!dropped.has_value()) {
                    return with_note(
                      failure,
                      std::format(
                        "the record it added could not be dropped: {}{}",
                        dropped.get_error().message(),
                        backup.aside_note()
                      )
                    );
                }
            }
            const core::result<void> putBack = put_back_source(database.vfs(), backup);
            if (!putBack.has_value()) {
                return with_note(
                  failure,
                  std::format(
                    "'{}' could not be put back: {}{}",
                    backup.filePath,
                    putBack.get_error().message(),
                    backup.aside_note()
                  )
                );
            }
            note_put_back(context, database.vfs(), backup);
            if (outPutBack != nullptr) {
                *outPutBack = true;
            }
            if (!backup.registered || !now.has_value()) {
                return failure;
            }
            if (!backup.has_file()) {
                // The record waited for its file, and waits again.
                const core::result<void> marked = database.mark_source_missing(*now);
                if (!marked.has_value()) {
                    return with_note(
                      failure,
                      std::format(
                        "'{}' could not be marked missing again: {}",
                        backup.filePath,
                        marked.get_error().message()
                      )
                    );
                }
                return failure;
            }
            const core::result<void> recooked = import_now(context, database, *now);
            if (!recooked.has_value()) {
                return with_note(
                  failure,
                  std::format(
                    "'{}' has its old bytes back but did not import again: {}",
                    backup.filePath,
                    recooked.get_error().message()
                  )
                );
            }
            refresh_imported_asset(context, *now);
            return failure;
        }

        /// <summary>
        /// The answer of an asset.restore that failed after writing its files. Over a file that was there, the
        /// file and its .meta get their old bytes back (roll_back_source). Onto nothing, what it wrote stays, with the
        /// record its import marked failed: the restore that undoes an asset.delete carries the asset's only copy,
        /// and history.undo drops an entry whose undo failed, so removing the file would lose the asset for good
        /// (an importer whose module is not loaded, a cache that cannot be written). It imports again once the cause
        /// is fixed. Answers 'failure'.
        /// </summary>
        [[nodiscard]] core::error failed_restore(
          editor_context &context,
          assets::asset_database &database,
          const source_backup &backup,
          const core::error &failure
        ) {
            if (!backup.has_file()) {
                return failure;
            }
            return roll_back_source(context, database, backup, failure);
        }

        /// <summary>
        /// Moves the file that lies aside into 'payload', with the number of its contents, or removes it when it cannot
        /// be moved but only copied. An error leaves it where it is.
        /// </summary>
        [[nodiscard]] core::result<void> keep_aside(
          editor_context &context,
          core::vfs::file_system &files,
          source_backup &backup,
          undo_payload &payload
        ) {
            payload.set_contents(backup.contents);
            CONJURE_TRY_ASSIGN(const bool moved, context.undo_payloads().take(payload, files, backup.aside));
            if (!moved) {
                drop_aside(files, backup);
            }
            backup.aside.clear();
            return core::result<void>::success();
        }

        /// <summary>
        /// The asset.restore request that writes 'backup' back at 'assetPath': the undo of a command that replaced a
        /// file which was there. Its source must have been there (backup.has_file), and one that was large is in
        /// 'contents' (keep_aside). Without a .meta in 'backup' (a file the database had not registered) the request
        /// carries none, so its undo puts the bytes back and keeps the .meta and record the replacing import made.
        /// </summary>
        [[nodiscard]] command_inverse restore_request_of(
          const source_backup &backup,
          std::string_view assetPath,
          const std::shared_ptr<undo_payload> &contents
        ) {
            command_inverse inverse = {};
            inverse.name = "asset.restore";
            inverse.args = core::json::object({{"path", assetPath}});
            if (contents != nullptr) {
                inverse.args.set("contentFile", contents->name());
                inverse.payloads.push_back(contents);
            } else {
                inverse.args.set("contentBase64", base64_encode(*backup.content));
            }
            if (backup.meta.has_value()) {
                inverse.args.set("metaBase64", base64_encode(*backup.meta));
            }
            return inverse;
        }

        /// <summary>
        /// Has the asset.restore 'request' move the file it replaces into 'payload'; nothing for null.
        /// </summary>
        void keep_in(command_inverse &request, const std::shared_ptr<undo_payload> &payload) {
            if (payload != nullptr) {
                request.args.set("keepFile", payload->name());
                request.payloads.push_back(payload);
            }
        }

        void warn_kept_in_memory(std::string_view path, const core::error &cause) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Undo keeps '{}' in memory: {}.", path, cause.message());
        }

        /// <summary>
        /// The undo of a command that put a file where none was: asset.delete. A .meta or a record that was there
        /// without its source goes along as 'previous', so the undo leaves them as they were: they hold the uuid the
        /// scenes name and the import settings. The undo moves the file into 'kept' unless that is null.
        /// </summary>
        [[nodiscard]] command_inverse removal_of(
          const source_backup &backup,
          const assets::asset_id &id,
          const std::shared_ptr<undo_payload> &kept
        ) {
            command_inverse inverse = {"asset.delete", core::json::object({{"asset", id.to_string()}})};
            if (kept != nullptr) {
                inverse.args.set("keepFiles", core::json::object({{id.to_string(), kept->name()}}));
                inverse.payloads.push_back(kept);
            }
            if (backup.meta.has_value() || backup.registered) {
                core::json::document previous = core::json::object({{"registered", backup.registered}});
                if (backup.meta.has_value()) {
                    previous.set("metaBase64", base64_encode(*backup.meta));
                }
                inverse.args.set("previous", previous);
            }
            return inverse;
        }

        /// <summary>
        /// asset.delete's work: the asset 'id' goes with its files and its record. With args.previous (removal_of) the
        /// .meta that was there before the asset's file came is written back byte for byte, and a record that was there
        /// stays, its source missing again. 'keeper' gets the source file in place of its removal.
        /// </summary>
        [[nodiscard]] core::result<void> remove_asset(
          command_invocation &invocation,
          assets::asset_database &database,
          const assets::asset_id &id,
          undo_file_keeper &keeper,
          bool &unchanged
        ) {
            const core::json::value previous = invocation.args["previous"];
            std::optional<std::vector<std::byte>> meta = std::nullopt;
            if (previous.contains("metaBase64")) {
                // Decoded before anything is removed.
                CONJURE_TRY_ASSIGN(meta, base64_decode(string_or(previous, "metaBase64", "")));
            }
            const std::string filePath = database.file_path_of(id).value_or("");
            const bool keepRecord = bool_or(previous, "registered", false) && !filePath.empty();
            if (!keepRecord) {
                const core::result<void> deleted = database.delete_assets(std::span(&id, 1), &keeper, &unchanged);
                if (!deleted.has_value()) {
                    return wrap(deleted.get_error());
                }
            }
            if (!keepRecord && !meta.has_value()) {
                return core::result<void>::success();
            }
            source_backup before = {};
            before.filePath = filePath;
            before.meta = std::move(meta);
            bool moved = false;
            if (keepRecord && !absent(database.vfs(), filePath)) {
                CONJURE_TRY_ASSIGN(moved, keeper.keep(id, database.vfs(), filePath));
            }
            const core::result<void> putBack = put_back_source(database.vfs(), before);
            if (!putBack.has_value()) {
                if (moved) {
                    CONJURE_TRY(keeper.give_back(id, database.vfs(), filePath));
                }
                return io_error(std::format("cannot put '{}' back: {}", filePath, putBack.get_error().message()));
            }
            if (keepRecord) {
                const core::result<void> marked = database.mark_source_missing(id);
                if (!marked.has_value()) {
                    return wrap(marked.get_error());
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Moves the file an asset.restore has put at 'path' back into the undo file it came from; nothing when
        /// 'source' is null, because it came from the request. A copy may stay at 'path' for the caller to replace.
        /// </summary>
        [[nodiscard]] core::result<void> return_undo_file(
          editor_context &context,
          core::vfs::file_system &files,
          std::string_view path,
          undo_payload *source
        ) {
            if (source == nullptr) {
                return core::result<void>::success();
            }
            const core::result<bool> taken = context.undo_payloads().take(*source, files, path);
            return taken.has_value() ? core::result<void>::success() : core::result<void>(taken.get_error());
        }

        /// <summary>
        /// The answer of a command whose write of 'path' failed and changed nothing: the file it had set aside gets its
        /// name back.
        /// </summary>
        [[nodiscard]] core::error refused_write(
          editor_context &context,
          core::vfs::file_system &files,
          std::string_view path,
          const source_backup &backup,
          const core::error &failure
        ) {
            if (!backup.aside.empty()) {
                // The write failed, so a file that is there now is somebody else's.
                const core::result<void> putBack = absent(files, backup.filePath) ?
                  files.rename(backup.aside, backup.filePath) :
                  core::result<void>(io_error("another file has its place"));
                if (!putBack.has_value()) {
                    return io_error(std::format(
                      "cannot write '{}': {}; the old file lies at '{}' and could not be put back: {}",
                      path,
                      failure.message(),
                      backup.aside,
                      putBack.get_error().message()
                    ));
                }
                note_put_back(context, files, backup);
            }
            return io_error(std::format("cannot write '{}': {}", path, failure.message()));
        }

        /// <summary>
        /// The answer of an asset.restore whose .meta could not be replaced after its asset was ('metaFailure': a
        /// directory at the .meta path, or on Windows a program that holds the .meta open without sharing deletion,
        /// which refuses the replace while the asset beside it is replaced). The asset gets the file of 'backup' back,
        /// or is removed when there was none, and one that came from an undo file ('source') goes back there, so the
        /// failed command leaves everything as it was (D4). IO_ERROR naming the asset and the cause; the message also
        /// says when the asset could not be put back, and why.
        /// </summary>
        [[nodiscard]] core::error refused_meta(
          editor_context &context,
          core::vfs::file_system &files,
          const source_backup &backup,
          undo_payload *source,
          const core::error &metaFailure,
          bool &unchanged
        ) {
            const std::string &filePath = backup.filePath;
            const core::result<void> returned = return_undo_file(context, files, filePath, source);
            const core::result<void> putBack = returned.has_value() ? put_back_content(files, backup) : returned;
            if (!putBack.has_value()) {
                return io_error(std::format(
                  "cannot write the .meta of '{}': {}; the asset could not be put back: {}{}",
                  filePath,
                  metaFailure.message(),
                  putBack.get_error().message(),
                  backup.aside_note()
                ));
            }
            note_put_back(context, files, backup);
            unchanged = true;
            return io_error(std::format("cannot write the .meta of '{}': {}", filePath, metaFailure.message()));
        }

        core::result<assets::asset_id> register_and_import(
          editor_context &context,
          assets::asset_database &database,
          const std::string &assetPath,
          bool registerBesideMissing = false
        ) {
            std::optional<assets::asset_id> id = database.find_by_path(assetPath);
            if (!id.has_value() || registerBesideMissing) {
                core::result<assets::asset_id> added = database.add_file(assetPath);
                if (!added.has_value()) {
                    return wrap(added.get_error());
                }
                id = added.value();
            }
            CONJURE_TRY(take_up_returned_source(database, *id));
            // A file no importer reads (its .meta names none) has nothing to cook: it is back, and that is all.
            const std::optional<assets::asset_record> record = database.find(*id);
            if (record.has_value() && record->importerId.empty()) {
                return *id;
            }
            CONJURE_TRY(import_now(context, database, *id));
            refresh_imported_asset(context, *id);
            return *id;
        }

        /// <summary>
        /// args.importer of asset.import and asset.reimport: makes the named importer the one the asset's .meta
        /// names before the import ("import as"), for a file an importer reads without claiming its extension
        /// (a .glb as collision geometry). Absent, the meta is left alone. INVALID_ARGS for a value that is not
        /// the id of a registered importer.
        /// </summary>
        core::result<void> apply_importer_argument(
          assets::asset_database &database,
          const assets::asset_id &id,
          const core::json::value &args
        ) {
            if (!args.contains("importer")) {
                return core::result<void>::success();
            }
            const std::string_view importer = args["importer"].as_string("");
            if (importer.empty()) {
                return invalid_args("args.importer: expected the id of a registered importer");
            }
            const core::result<void> switched = database.set_importer(id, importer);
            if (!switched.has_value()) {
                if (switched.get_error().is(assets::assets_error::NO_IMPORTER)) {
                    return invalid_args(std::format("args.importer: {}", switched.get_error().message()));
                }
                return wrap(switched.get_error());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// "assets://<relative>" when an absolute path names an existing file under the project's assets
        /// directory, "" otherwise. Both sides go through canonical_path, which resolves links and answers the
        /// on-disk spelling (drive letter and directory case on Windows), and containment is tested per component.
        /// </summary>
        std::string in_project_asset_path(editor_context &context, const std::filesystem::path &source) {
            if (context.project() == nullptr) {
                return "";
            }
            std::error_code sourceError = {};
            const std::filesystem::path canonicalSource = core::canonical_path(source, sourceError);
            std::error_code assetsError = {};
            const std::filesystem::path canonicalAssets =
              core::canonical_path(context.project()->assets_directory(), assetsError);
            if (sourceError || assetsError) {
                return "";
            }
            const std::filesystem::path relative = canonicalSource.lexically_relative(canonicalAssets);
            if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..") {
                return "";
            }
            const std::string candidate = "assets://" + shown_path(relative);
            return context.filesystem().exists(candidate) ? candidate : std::string();
        }

        /// <summary>
        /// The whole content of a source file outside the project. PATH_NOT_FOUND when nothing exists at the path,
        /// IO_ERROR when something does but is not a readable regular file (a directory opens on POSIX) or the
        /// read comes up short.
        /// </summary>
        core::result<std::string> read_source_file(const std::filesystem::path &source) {
            std::error_code error = {};
            if (!std::filesystem::is_regular_file(core::native_path(source), error)) {
                return unusable_path(source, "not a regular file");
            }
            const std::uintmax_t size = std::filesystem::file_size(core::native_path(source), error);
            if (error) {
                return unusable_path(source, core::system_error_message(error));
            }
            std::ifstream input(core::native_path(source), std::ios::binary);
            if (!input.is_open()) {
                return unusable_path(source, "the file cannot be opened");
            }
            // A sized, checked read: streaming rdbuf() into a stringstream reports a read error as end of file.
            std::string content(static_cast<usize>(size), '\0');
            input.read(content.data(), static_cast<std::streamsize>(size));
            if (input.gcount() != static_cast<std::streamsize>(size)) {
                return io_error(std::format("cannot read '{}': the read stopped early", shown_path(source)));
            }
            return content;
        }

        /// <summary>
        /// The asset path of the project's startup scene ("assets://scenes/main.scene.json"), "" when the project
        /// names none. Spelled the way the engine resolves it at startup: a scheme-qualified path as given,
        /// anything else relative to the assets root.
        /// </summary>
        std::string startup_scene_asset_path(editor_context &context) {
            const engine::project *project = context.project();
            if (project == nullptr || project->description().startupScene.empty()) {
                return "";
            }
            return engine::detail::startup_scene_asset_path(project->description().startupScene);
        }

        /// <summary>
        /// Fails unless the source file of a registered asset is there and opens for reading: PATH_NOT_FOUND when
        /// it vanished behind the database's back, IO_ERROR when something is there that cannot be read (code
        /// sweep F656). For a command that hands the asset to the importer, whose own report of a failed read
        /// carries no code and would come out as INVALID_ARGS.
        /// </summary>
        core::result<void> require_source_file(assets::asset_database &database, const assets::asset_id &id) {
            const std::optional<std::string> filePath = database.file_path_of(id);
            if (!filePath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the asset has no source file");
            }
            const core::result<std::unique_ptr<core::vfs::file>> opened =
              source_files(database, id).open_read(*filePath);
            if (!opened.has_value()) {
                return read_failure(*filePath, opened.get_error());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// The guard of asset.delete for the file behind the open scene (code sweep F656): refused unless the
        /// client passes closeOpenScene: true, and then only where closing a scene is possible. Closing clears the
        /// undo history, which a batch, an open transaction and an undo or redo step are in the middle of using,
        /// and scene.close is an editing-state command.
        /// </summary>
        core::result<void> check_open_scene_delete(command_invocation &invocation, std::string_view path) {
            editor_context &context = invocation.context;
            if (!bool_or(invocation.args, "closeOpenScene", false)) {
                return invalid_args(std::format(
                  "'{}' is the open scene: pass closeOpenScene: true to close it ({}) and delete it, or run "
                  "scene.close first",
                  path,
                  absent(context.filesystem(), path) ?
                    "its file is gone, so what is open is the only copy: scene.save writes it back" :
                    "unsaved changes are dropped"
                ));
            }
            const bool historyInUse = context.dispatcher().in_batch() || context.dispatcher().replaying() ||
              !support::require_no_transaction(invocation, "asset.delete").has_value();
            if (historyInUse) {
                return invalid_args(std::format(
                  "'{}' is the open scene: closing it clears the undo history, so closeOpenScene is refused inside "
                  "a batch, an open transaction and an undo or redo step",
                  path
                ));
            }
            if (!context.play().is_editing()) {
                invocation.errorDetails.set("state", to_string(context.play().state()));
                return core::make_error(
                  protocol_error_code::WRONG_PLAY_STATE,
                  std::format("'{}' is the open scene: stop playing before deleting it", path)
                );
            }
            if (!invocation.mayDiscard && context.scene_dirty()) {
                invocation.errorDetails.set("unsaved", true);
                return invalid_args(std::format(
                  "'{}' is the open scene, and it was changed while the request waited: save it, or ask the person "
                  "and send the request again",
                  path
                ));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Closes the open scene after asset.delete removed its file. Through the dispatcher, so the close is the
        /// same scene.close {discard: true} a client would send: it clears the undo history and the selection, and
        /// the delete becomes the history's first entry when its handler returns. check_open_scene_delete() has
        /// made sure the close is allowed; should it fail all the same, the file is put back from 'restore', so the
        /// failed command leaves the scene open over the file it was opened from (D4).
        /// </summary>
        core::result<void> close_deleted_scene(command_invocation &invocation, const command_inverse &restore) {
            command_dispatcher &dispatcher = invocation.context.dispatcher();
            command_request close = {};
            close.name = "scene.close";
            close.args = core::json::object({{"discard", true}});
            close.clientId = invocation.clientId;
            const bool wasDirty = invocation.context.scene_dirty();
            const core::result<core::json::document> closed = dispatcher.execute(close);
            if (closed.has_value()) {
                return core::result<void>::success();
            }
            // As an undo step would: nothing is recorded and no revision announced for a command that failed.
            const core::result<void> restored = dispatcher.dispatch_inverses(
              std::span<const command_inverse>(&restore, 1),
              invocation.clientId
            );
            invocation.context.set_scene_dirty(wasDirty);
            if (!restored.has_value()) {
                return internal(std::format(
                  "{}; the deleted file could not be put back: {}",
                  closed.get_error().message(),
                  restored.get_error().message()
                ));
            }
            return core::error(closed.get_error());
        }

        /*-------------------------------------------------------------------*/
        // Handlers

        /// <summary>
        /// A source without an importer has no cook to update its record. write_meta returns the record and
        /// its children to NO_IMPORTER. Preserve even non-canonical source-control formatting on disk.
        /// </summary>
        [[nodiscard]] core::result<void> restore_unassigned(
          assets::asset_database &database,
          const assets::asset_meta &settings,
          std::string_view metaPath,
          std::span<const std::byte> bytes
        ) {
            const auto recorded = database.write_meta(settings.id, settings);
            if (!recorded.has_value()) {
                return wrap(recorded.get_error());
            }
            const std::string canonical = assets::serialize_asset_meta(settings);
            if (!std::ranges::equal(std::as_bytes(std::span(canonical)), bytes)) {
                const auto written = database.vfs().write_file_atomic(metaPath, bytes);
                if (!written.has_value()) {
                    return io_error(std::format("cannot write '{}': {}", metaPath, written.get_error().message()));
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Puts back only the settings and recooks the current source. Preserve the original command error even
        /// when recovery also fails, with a note explaining what could not be recovered.
        /// </summary>
        [[nodiscard]] core::error roll_back_metadata(
          editor_context &context,
          assets::asset_database &database,
          const assets::asset_id &id,
          std::string_view metaPath,
          std::span<const std::byte> previous,
          const core::error &failure,
          bool *outUnchanged = nullptr
        ) {
            const auto settings = parse_metadata(previous);
            const bool unassigned = settings.has_value() && settings.value().importerId.empty();
            const auto restored = unassigned ? restore_unassigned(database, settings.value(), metaPath, previous) :
              database.vfs().write_file_atomic(metaPath, previous);
            if (outUnchanged != nullptr) {
                // History restores settings. Even a broken source can have its exact settings back on disk.
                *outUnchanged = restored.has_value();
            }
            if (!restored.has_value()) {
                return with_note(
                  failure,
                  std::format("cannot restore '{}': {}", metaPath, restored.get_error().message())
                );
            }
            if (unassigned) {
                return failure;
            }
            const auto recooked = import_now(context, database, id);
            if (!recooked.has_value()) {
                return with_note(
                  failure,
                  std::format("restored metadata but could not recook: {}", recooked.get_error().message())
                );
            }
            refresh_imported_asset(context, id);
            return failure;
        }

        [[nodiscard]] bool accepts_import_value(const core::json::value &field, const core::json::value &value) {
            if (value.is_null()) {
                return true;    // JSON Merge Patch removes a member, so the importer's default takes over.
            }
            const auto kind = field["kind"].as_string();
            if (kind == "spriteSheet") {
                return value.is_object();
            }
            if (kind == "switch") {
                return value.is_bool();
            }
            for (const auto choice : field["choices"]) {
                const auto preset = choice["value"];
                // A number may have a special preset outside its range (sample rate 0 means "As in the file").
                if (value == preset ||
                  (value.is_number() && preset.is_number() && value.as_f64() == preset.as_f64())) {
                    return true;
                }
            }
            if ((kind != "integer" && kind != "number") || !value.is_number()) {
                return false;
            }
            const f64 number = value.as_f64();
            if (!std::isfinite(number) || (kind == "integer" && std::trunc(number) != number)) {
                return false;
            }
            return (!field["min"].is_number() || number >= field["min"].as_f64()) &&
              (!field["max"].is_number() || number <= field["max"].as_f64());
        }

        /// <summary>
        /// Only the supplied patch is checked. A sidecar may carry keys written by another version of an importer.
        /// An importer that supplies no description still checks its own settings as before.
        /// </summary>
        [[nodiscard]] core::result<void> check_import_options(
          const assets::asset_importer *importer,
          const core::json::value &options,
          const core::json::value &current,
          core::json::document *afterSwitch = nullptr
        ) {
            if (importer == nullptr || options.size() == 0) {
                return core::status::success();
            }
            const auto fields = importer->describe_settings();
            if (fields.root().size() == 0) {
                return core::status::success();
            }
            for (const auto [key, value] : options.members()) {
                const auto field = std::find_if(fields.root().begin(), fields.root().end(), [key](const auto &item) {
                    return item["key"].as_string() == key;
                });
                if (field == fields.root().end()) {
                    // A previous importer may have left this setting behind. A typo in a reset is still an error.
                    if (value.is_null() && current.contains(key)) {
                        if (afterSwitch != nullptr) {
                            // set_importer replaces the settings with defaults, fulfilling this reset.
                            (void) afterSwitch->erase(key);
                        }
                        continue;
                    }
                    return invalid_args(std::format("args.options.{}: unknown setting for '{}'", key, importer->id()));
                }
                if (!accepts_import_value(*field, value)) {
                    return invalid_args(std::format(
                      "args.options.{}: invalid value for '{}' (see asset.importers for choices and limits)",
                      key,
                      importer->id()
                    ));
                }
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (importer->id() == renderer::TEXTURE_IMPORTER_ID && options["spriteSheet"].is_object()) {
                // Merge before validation. A change of columns can invalidate previously saved names or clips.
                auto merged = afterSwitch == nullptr && current.is_object() ?
                  core::json::document::from_value(current) : core::json::document::object();
                if (!merged.merge_patch(options)) {
                    return invalid_args("args.options.spriteSheet: could not merge the cut");
                }
                const auto sheet = renderer::sprite_sheet::from_json(merged.root()["spriteSheet"]);
                if (!sheet.has_value()) {
                    return invalid_args(sheet.get_error().message());
                }
            }
#endif
            return core::status::success();
        }

        /// <summary>
        /// Check before copying, registering a new file or switching importers. The .meta on disk can be newer
        /// than the record. Properties binds its pending edits to a uuid and importer, never to the path alone.
        /// </summary>
        [[nodiscard]] core::result<void> check_import_target(
          assets::asset_database &database,
          std::string_view path,
          const core::json::value &args
        ) {
            const auto options = args["options"];
            const bool guarded = args.contains("expectedUuid") || args.contains("expectedImporter");
            if (!guarded && options.size() == 0) {
                return core::status::success();
            }
            CONJURE_TRY_ASSIGN(const auto filePath, file_path_for(database, path));
            const auto meta = assets::read_asset_meta(database.vfs(), assets::meta_path_of(filePath));
            const auto &registry = database.importers();
            if (guarded) {
                const auto id = database.find_by_path(path);
                if (!id.has_value() || !meta.has_value() || meta.value().id != *id ||
                  (args.contains("expectedUuid") && core::uuid::parse(args["expectedUuid"].as_string()) != id)) {
                    return invalid_args(std::format("args.expectedUuid: '{}' no longer names this asset", path));
                }
                if (args.contains("expectedImporter") &&
                  args["expectedImporter"].as_string() != meta.value().importerId) {
                    return invalid_args(std::format("args.expectedImporter: the importer of '{}' changed", path));
                }
                if (args.contains("expectedImporter") && registry.find(meta.value().importerId) == nullptr) {
                    return invalid_args(std::format("the importer of '{}' is no longer registered", path));
                }
            }
            const auto *importer = meta.has_value() ? registry.find(meta.value().importerId) :
              registry.find_for_path(path);
            if (args.contains("importer")) {
                importer = registry.find(args["importer"].as_string());
            }
            const auto current = meta.has_value() ? meta.value().settings.root() : core::json::value{};
            return check_import_options(importer, options, current);
        }

        /// <summary>
        /// Both import commands choose the importer before cooking. Only asset.import accepts new settings.
        /// </summary>
        [[nodiscard]] core::result<void> cook_with_settings(
          editor_context &context,
          assets::asset_database &database,
          const assets::asset_id &id,
          const core::json::value &args
        ) {
            const auto requested = args["importer"].as_string();
            const auto patch = args["options"];
            std::optional<core::json::document> afterSwitch = std::nullopt;
            if (!requested.empty() && patch.is_object() && patch.size() != 0) {
                const auto previous = database.read_meta(id);
                if (!previous.has_value()) {
                    return wrap(previous.get_error());
                }
                if (requested != previous.value().importerId) {
                    afterSwitch = core::json::document::from_value(patch);
                    CONJURE_TRY(check_import_options(
                      database.importers().find(requested), patch, previous.value().settings.root(), &*afterSwitch
                    ));
                }
            }
            CONJURE_TRY(apply_importer_argument(database, id, args));
            const auto options = afterSwitch ? afterSwitch->root() : patch;
            if (options.is_object()) {
                auto meta = database.read_meta(id);
                if (!meta.has_value()) {
                    return wrap(meta.get_error());
                }
                // An external program can change the sidecar during a copy. Check again against what we merge.
                const auto *importer = database.importers().find(meta.value().importerId);
                CONJURE_TRY(check_import_options(importer, options, meta.value().settings.root()));
                if (!meta.value().settings.merge_patch(options)) {
                    return internal("could not merge the asset import options");
                }
                const auto written = database.write_meta(id, meta.value());
                if (!written.has_value()) {
                    return wrap(written.get_error());
                }
            }
            CONJURE_TRY(import_now(context, database, id));
            refresh_imported_asset(context, id);
            return core::result<void>::success();
        }

        /// <summary>
        /// An external tool may have edited the sidecar since the last scan. Match set_importer by consulting
        /// those bytes. Keep the previous settings for recovery and for undo.
        /// </summary>
        [[nodiscard]] core::result<void> import_existing(
          editor_context &context,
          assets::asset_database &database,
          const assets::asset_id &id,
          const core::json::value &args,
          command_outcome &history
        ) {
            const std::string_view importer = string_or(args, "importer", "");
            const bool hasOptions = args["options"].is_object();
            if (importer.empty() && !hasOptions) {
                return cook_with_settings(context, database, id, args);
            }
            // A sub-asset has no sidecar of its own. set_importer permits the primary's current importer
            // and rejects a switch with the shared-metadata diagnostic, before anything is written.
            const auto record = database.find(id);
            if (record.has_value() && record->is_sub_asset()) {
                return cook_with_settings(context, database, id, args);
            }

            const auto filePath = database.file_path_of(id);
            const auto assetPath = database.asset_path_of(id);
            if (!filePath.has_value() || !assetPath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the asset has no source file");
            }
            const std::string metaPath = assets::meta_path_of(*filePath);
            const auto before = database.vfs().read_file(metaPath);
            if (!before.has_value()) {
                return read_failure(metaPath, before.get_error());
            }
            const auto current = parse_metadata(before.value());
            if (!current.has_value() || current.value().id != id) {
                return invalid_args(std::format("invalid metadata for '{}'", *assetPath));
            }
            const std::string &original = current.value().importerId;
            if (!hasOptions && original == importer) {
                return cook_with_settings(context, database, id, args);
            }

            const auto imported = cook_with_settings(context, database, id, args);
            const auto after = database.vfs().read_file(metaPath);
            if (!after.has_value()) {
                const auto failure = imported.has_value() ? read_failure(metaPath, after.get_error()) :
                  core::error(imported.get_error());
                return roll_back_metadata(context, database, id, metaPath, before.value(), failure);
            }
            if (before.value() == after.value()) {
                return imported;
            }
            if (!imported.has_value()) {
                return roll_back_metadata(context, database, id, metaPath, before.value(), imported.get_error());
            }
            if (!history.skipRecording) {
                history.inverse = restore_metadata(*assetPath, before.value());
                record_settings_edit(*history.inverse, id, *assetPath, current.value(), settings_of(after.value()));
                history.replay = command_request{"asset.restore", restore_metadata(*assetPath, after.value()).args};
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// A scan gives a refused source a transient id that import() skips. Ask for registration again
        /// before applying any settings, taking a backup or reporting success. A reference to an old
        /// primary or part can only follow the same primary, even when a replacement shares its path.
        /// </summary>
        [[nodiscard]] core::result<assets::asset_id> retry_import_source(
          assets::asset_database &database,
          const assets::asset_id &id,
          bool createMissingMeta
        ) {
            using status = assets::asset_record_status;
            const auto state = database.status_of(id);
            const bool retained = !createMissingMeta && state == status::MISSING_SOURCE;
            if (!retained && state != status::META_INVALID && state != status::DUPLICATE_UUID) {
                return id;
            }
            const auto record = database.find(id);
            const auto primary = record.has_value() && record->is_sub_asset() ? record->parentId : id;
            const auto path = database.asset_path_of(primary);
            if (!path.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the asset has no source file");
            }
            if (retained) {
                const auto meta = database.read_meta(primary);
                if (!meta.has_value()) {
                    return invalid_args(std::format("import of '{}' failed: {}", *path, meta.get_error().to_string()));
                }
                if (meta.value().id != primary) {
                    return invalid_args(std::format("'{}' belongs to a different asset", *path));
                }
                if (database.find_by_path(*path) == primary) {
                    const auto present = database.mark_source_present(primary);
                    if (!present.has_value()) {
                        return wrap(present.get_error());
                    }
                    return id;
                }
            }
            const auto policy = createMissingMeta ? assets::meta_policy::CREATE_IF_MISSING
                                                  : assets::meta_policy::REQUIRE_EXISTING;
            const auto added = database.add_file(*path, policy);
            if (!added.has_value()) {
                const auto &failure = added.get_error();
                if (failure.is(assets::assets_error::NOT_FOUND)) {
                    return core::make_error(protocol_error_code::PATH_NOT_FOUND, failure.message());
                }
                if (failure.is(assets::assets_error::META_INVALID) ||
                  failure.is(assets::assets_error::DUPLICATE_UUID)) {
                    return invalid_args(std::format("import of '{}' failed: {}", *path, failure.to_string()));
                }
                return wrap(failure);
            }
            if (retained && added.value() != primary) {
                return invalid_args(std::format("'{}' belongs to a different asset", *path));
            }
            return retained ? id : added.value();
        }

        /// <summary>
        /// Registers a new file if necessary. Copies have their own whole-file backup. In place, the sidecar
        /// may have arrived with the source before the next scan. Its settings need the usual rollback and Undo.
        /// With 'keepUnclaimed', a file whose record names no importer (and no args.importer names one) is left
        /// as that NO_IMPORTER record, as register_and_import leaves one, instead of failing the import.
        /// </summary>
        core::result<assets::asset_record> import_in_place(
          editor_context &context,
          assets::asset_database &database,
          const std::string &assetPath,
          const core::json::value &args,
          command_outcome *history = nullptr,
          bool keepUnclaimed = false
        ) {
            std::optional<assets::asset_id> existing = database.find_by_path(assetPath);
            if (!existing.has_value()) {
                if (history != nullptr && (args.contains("importer") || args["options"].is_object())) {
                    CONJURE_TRY_ASSIGN(const auto file, file_path_for(database, assetPath));
                    const auto metaPath = assets::meta_path_of(file);
                    const auto sidecar = database.vfs().stat(metaPath);
                    if (!sidecar.has_value()) {
                        if (sidecar.get_error().generic_code() != core::error_code::NOT_FOUND) {
                            return read_failure(metaPath, sidecar.get_error());
                        }
                        history = nullptr;    // add_file creates the first settings for this source
                    }
                }
                core::result<assets::asset_id> added = database.add_file(assetPath);
                if (!added.has_value()) {
                    return wrap(added.get_error());
                }
                existing = added.value();
            } else {
                CONJURE_TRY_ASSIGN(existing, retry_import_source(database, *existing, true));
            }
            const assets::asset_id id = *existing;
            CONJURE_TRY(take_up_returned_source(database, id));
            if (keepUnclaimed && !args.contains("importer")) {
                std::optional<assets::asset_record> unclaimed = database.find(id);
                if (unclaimed.has_value() && unclaimed->importerId.empty()) {
                    return std::move(unclaimed).value();
                }
            }
            if (history != nullptr) {
                CONJURE_TRY(import_existing(context, database, id, args, *history));
            } else {
                CONJURE_TRY(cook_with_settings(context, database, id, args));
            }
            std::optional<assets::asset_record> record = database.find(id);
            if (!record.has_value()) {
                return internal("the imported asset vanished from the database");
            }
            return std::move(record).value();
        }

        /// <summary>
        /// The undo file that gets the large file 'backup' has set aside; null for one held in memory. When no undo
        /// file can be written the bytes are read into 'backup' after all, with a WARN. For a file too large for that:
        /// UNDO_TOO_LARGE, or null with the file still aside when the request allows it (keeps_undo_record).
        /// </summary>
        [[nodiscard]] core::result<std::shared_ptr<undo_payload>> keep_replaced(
          command_invocation &invocation,
          core::vfs::file_system &files,
          source_backup &backup,
          std::string_view label
        ) {
            editor_context &context = invocation.context;
            if (!backup.large) {
                drop_aside(files, backup);
                return std::shared_ptr<undo_payload>();
            }
            std::shared_ptr<undo_payload> payload =
              context.undo_payloads().reserve(undo_payload_use::UNDO, backup.filePath);
            const core::result<void> kept = keep_aside(context, files, backup, *payload);
            if (kept.has_value()) {
                return payload;
            }
            const core::result<core::vfs::file_stat> status = files.stat(backup.aside);
            CONJURE_TRY(admit_in_memory(
              invocation, status.has_value() ? status.value().size : 0, label, kept.get_error()
            ));
            if (needs_asset_history(invocation) && !keeps_undo_record(invocation)) {
                return std::shared_ptr<undo_payload>();
            }
            CONJURE_TRY_ASSIGN(backup.content, current_contents(files, backup.aside));
            if (!backup.content.has_value()) {
                return io_error(std::format("cannot read '{}' for undo", backup.aside));
            }
            warn_kept_in_memory(backup.filePath, kept.get_error());
            backup.large = false;
            drop_aside(files, backup);
            return std::shared_ptr<undo_payload>();
        }

        /// <summary>
        /// The undo and the redo of a command that put a file at 'assetPath' (asset.import, asset.restore), whose
        /// contents are 'written'. The new file takes no room now: the undo moves it into the undo file the redo takes
        /// it from. A large file it replaced goes into an undo file here. Neither is set when that file can be kept
        /// nowhere and the request allows it (keeps_undo_record).
        /// </summary>
        [[nodiscard]] core::result<void> record_placed_file(
          command_invocation &invocation,
          assets::asset_database &database,
          const assets::asset_id &id,
          std::string_view assetPath,
          file_stamp written,
          source_backup &backup,
          command_outcome &outcome
        ) {
            editor_context &context = invocation.context;
            undo_payload_store &store = context.undo_payloads();
            std::shared_ptr<undo_payload> added = {};
            if (store.available()) {
                added = store.reserve(undo_payload_use::REDO, assetPath);
                added->set_contents(written.contents);
                if (written.size <= undo_payload_store::REMEMBERED_FILE_LIMIT) {
                    auto bytes = database.vfs().read_file(database.file_path_of(id).value_or(""));
                    if (bytes.has_value()) {
                        store.remember(added, std::move(bytes).value());
                    }
                }
            }
            // The replay carries the .meta the import wrote, so a redo keeps the uuid.
            CONJURE_TRY_ASSIGN(
              command_inverse replay,
              restore_inverse_for(context, database, id, false, {}, added)
            );
            CONJURE_TRY_ASSIGN(
              const std::shared_ptr<undo_payload> replaced,
              keep_replaced(invocation, database.vfs(), backup, outcome.label)
            );
            if (!keeps_undo_record(invocation)) {
                return core::result<void>::success();
            }
            if (backup.has_file()) {
                outcome.inverse = restore_request_of(backup, assetPath, replaced);
                keep_in(*outcome.inverse, added);
            } else {
                outcome.inverse = removal_of(backup, id, added);
            }
            keep_in(replay, replaced);
            if (backup.has_file() && replaced == nullptr) {
                replay.args.set("replaces", true);
            }
            guard_file(context, outcome, id, assetPath, std::move(written), backup);
            outcome.replay = command_request{std::move(replay.name), std::move(replay.args)};
            outcome.replay->payloads = std::move(replay.payloads);
            return core::result<void>::success();
        }

        /// <summary>
        /// Copies a source from outside the assets root to 'assetPath' and imports it (code sweep F090, D10). A file
        /// already there is refused unless args.overwrite is true; one that is replaced is kept, so the import's undo
        /// writes it back, and a copy whose import fails puts it back (or removes the copy) before answering. With
        /// args.keepUnclaimed a copy no importer reads stays as a NO_IMPORTER record (import_in_place). The asset's
        /// record; 'outBackup' gets what was at 'assetPath' before.
        /// </summary>
        core::result<assets::asset_record> copy_in_and_import(
          command_invocation &invocation,
          assets::asset_database &database,
          const std::filesystem::path &source,
          const std::string &assetPath,
          source_backup &outBackup,
          file_stamp &outWritten
        ) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(database, assetPath));
            if (context.filesystem().exists(assetPath) && !bool_or(invocation.args, "overwrite", false)) {
                return invalid_args(std::format(
                  "'{}' already exists: pass overwrite: true to replace it (undo puts it back)",
                  assetPath
                ));
            }
            CONJURE_TRY(reserve_undo_of_file(
              invocation, database.vfs(), filePath, std::format("Import '{}'", assetPath)
            ));
            CONJURE_TRY_ASSIGN(const std::string content, read_source_file(source));
            CONJURE_TRY(keep_prefab_names(
              database.vfs(), filePath, assetPath, content, "the file you're importing"
            ));
            if (const auto known = database.find_by_path(assetPath)) {
                // A refused sidecar must leave even a large destination at its original name.
                CONJURE_TRY(retry_import_source(database, *known, true));
            }
            CONJURE_TRY_ASSIGN(outBackup, back_up_replaced(context, database, filePath));
            const std::span<const std::byte> bytes = std::as_bytes(std::span(content));
            const core::result<void> written = outBackup.large ? replace_source(database.vfs(), outBackup, bytes) :
              context.filesystem().write_file_atomic(assetPath, bytes);
            if (!written.has_value()) {
                return refused_write(context, database.vfs(), assetPath, outBackup, written.get_error());
            }
            if (keeps_undo_record(invocation)) {
                // Before the import, which takes long: what another program writes meanwhile is not ours.
                outWritten = stamp(bytes);
                context.undo_payloads().note_placed(database.vfs(), filePath, outWritten.contents);
            }
            core::result<assets::asset_record> imported = import_in_place(
              context,
              database,
              assetPath,
              invocation.args,
              nullptr,
              bool_or(invocation.args, "keepUnclaimed", false)
            );
            if (!imported.has_value()) {
                return roll_back_source(context, database, outBackup, imported.get_error());
            }
            return std::move(imported).value();
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        void update_model_prefab(
          command_invocation &invocation,
          assets::asset_database &database,
          const assets::asset_record &record,
          std::string_view path,
          bool copied,
          command_outcome &outcome
        );
#endif

        core::result<command_outcome> asset_import(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view sourceText, require_string(invocation.args, "source"));
            if (sourceText.empty()) {
                return invalid_args("args.source: a file or asset path is required");
            }
            const std::string_view destination = string_or(invocation.args, "destination", "");
            std::string assetPath = "";
            const bool absoluteSource = sourceText.find("://") == std::string_view::npos &&
              path_from(sourceText).is_absolute();
            if (absoluteSource) {
                // An absolute path that already lies under the project's assets directory is that asset, not a
                // file to copy in as a duplicate, unless the caller asked for a copy at args.destination.
                if (destination.empty()) {
                    assetPath = in_project_asset_path(context, path_from(sourceText));
                }
            } else {
                // Already inside the project: an asset path, or a path relative to assets://.
                CONJURE_TRY_ASSIGN(const std::string candidate, checked_asset_path(sourceText));
                if (context.filesystem().exists(candidate)) {
                    assetPath = candidate;
                }
            }
            file_stamp copied = {};
            const bool copiedIn = assetPath.empty();
            const bool guarded =
              invocation.args.contains("expectedUuid") || invocation.args.contains("expectedImporter");
            if (guarded && copiedIn) {
                return path_not_found(std::format("no source file at '{}'", sourceText));
            }
            if (!copiedIn) {
                CONJURE_TRY(prepare_asset_write(context, assetPath));
                CONJURE_TRY(check_import_target(*database, assetPath, invocation.args));
            }
            source_backup backup = {};
            assets::asset_record record = {};
            command_outcome outcome = {};
            outcome.skipRecording = !needs_asset_history(invocation);
            if (copiedIn) {
                // A file outside the assets root: copy it in. A relative source that is no asset names a file
                // under the project root, never one in the editor's working directory (decision D24, code sweep
                // F187). The destination is checked before anything is read or written.
                const std::filesystem::path source = project_relative_path(context, sourceText);
                const std::string fileName = shown_path(source.filename());
                CONJURE_TRY_ASSIGN(assetPath, checked_asset_path(destination.empty() ? fileName : destination));
                if (assetPath.find('#') != std::string::npos) {
                    // Copied, it could never be registered: '#' starts a sub-asset's name in an asset path.
                    return invalid_args(std::format(
                      "'{}' cannot be an asset: '#' in a file or folder name separates a sub-asset's name; rename it",
                      assetPath
                    ));
                }
                CONJURE_TRY(prepare_asset_write(context, assetPath));
                CONJURE_TRY(check_import_target(*database, assetPath, invocation.args));
                CONJURE_TRY_ASSIGN(record, copy_in_and_import(
                  invocation, *database, source, assetPath, backup, copied
                ));
            } else {
                CONJURE_TRY_ASSIGN(record, import_in_place(
                  context,
                  *database,
                  assetPath,
                  invocation.args,
                  &outcome,
                  bool_or(invocation.args, "keepUnclaimed", false)
                ));
            }
            const assets::asset_id id = record.id;
            const bool replaced = copiedIn && backup.has_file();
            outcome.label = std::format("Import '{}'", assetPath);
            if (copiedIn && keeps_undo_record(invocation)) {
                const core::result<void> recorded = record_placed_file(
                  invocation, *database, id, assetPath, std::move(copied), backup, outcome
                );
                if (!recorded.has_value()) {
                    return roll_back_source(context, *database, backup, recorded.get_error());
                }
            }
            drop_aside(database->vfs(), backup);
            if (needs_asset_history(invocation) && !keeps_undo_record(invocation)) {
                mark_unrecorded(invocation, outcome);
            } else {
                outcome.skipRecording = outcome.skipRecording || !outcome.inverse.has_value();
            }
            core::json::document result = describe_record(*database, record);
            result.set("subAssets", sub_assets_of(*database, id));
            context.events().emit(
              editor_event::ASSET_IMPORTED,
              core::json::object({{"uuid", id.to_string()}, {"path", assetPath}})
            );
            // In place the options change the asset's settings: the step says so, since undoing it takes no file away.
            // An audio clip given a kind alone has the words of its menu (#383).
            const core::json::value options = invocation.args["options"];
            if (!copiedIn && options.size() > 0) {
                const std::string_view kind = options["kind"].as_string();
                const bool kindAlone = !guarded && options.size() == 1 && (kind == "music" || kind == "sound");
                const std::string_view name = core::vfs::path_utils::filename(assetPath);
                outcome.label = kindAlone ? std::format("Change '{}' to {}", name, kind) :
                  std::format("Change import settings of '{}'", name);
            }
            outcome.result = std::move(result);
            outcome.result.set("copied", copiedIn);
            outcome.result.set("replaced", replaced);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            update_model_prefab(invocation, *database, record, assetPath, copiedIn, outcome);
#endif
            return outcome;
        }

        /// <summary>
        /// The registry includes array elements and nested fields. Read the uuid that leads each asset_ref
        /// (05_assets.md 2.3) without rebinding missing assets or stamping the component as changed.
        /// </summary>
        void collect_column_asset_ids(
          const ecs::archetype &owner,
          const ecs::component_info &info,
          std::unordered_set<assets::asset_id> &ids
        ) {
            for (u32 chunk = 0; chunk < owner.chunk_count(); ++chunk) {
                const auto *column = static_cast<const std::byte *>(owner.chunk_column(chunk, info.id));
                if (column == nullptr) {
                    continue;
                }
                const u32 count = owner.chunk_entity_count(chunk);
                for (const u32 offset : info.assetRefFieldOffsets) {
                    if (offset + sizeof(assets::asset_id) > info.size) {
                        continue;
                    }
                    for (u32 row = 0; row < count; ++row) {
                        assets::asset_id id = {};
                        std::memcpy(&id, column + row * info.size + offset, sizeof(id));
                        if (!id.is_null()) {
                            ids.insert(id);
                        }
                    }
                }
            }
        }

        void collect_script_value(const core::json::value &value, std::unordered_set<assets::asset_id> &ids) {
            const auto add = [&ids](const core::json::value &item) {
                const auto id = core::uuid::parse(item.as_string());
                if (id.has_value() && !id->is_null()) {
                    ids.insert(*id);
                }
            };
            if (value.is_array()) {
                for (const core::json::value element : value) {
                    add(element);
                }
            } else {
                add(value);
            }
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// Script fields live outside the reflected column. Use the same schema and defaults as
        /// write_field_value so a UUID in an ordinary string does not make a texture resident.
        /// </summary>
        void collect_script_asset_ids(
          const scripting::script_entry &entry,
          const scripting::script_class_registry &classes,
          std::unordered_set<assets::asset_id> &ids
        ) {
            const auto *schema = classes.find(entry.classHash);
            if (schema == nullptr) {
                // A missing class keeps its source fields. Without a type, preserve possible asset
                // references in scalar and list fields until the assembly is available again.
                for (const core::json::member field : entry.fields.root().members()) {
                    collect_script_value(field.item, ids);
                }
                return;
            }

            using kind = scripting::script_field_kind;
            for (const scripting::script_field_info &field : schema->fields) {
                if (field.kind != kind::ASSET && !(field.kind == kind::LIST && field.elementKind == kind::ASSET)) {
                    continue;
                }
                const auto value = scripting::field_value(field, entry.fields.root()[field.name]);
                if (scripting::is_value_compatible(field.kind, field.elementKind, value)) {
                    collect_script_value(value, ids);
                }
            }
        }

        void collect_script_set_assets(
          const scripting::script_component &component,
          const scripting::script_runtime &runtime,
          std::unordered_set<assets::asset_id> &ids,
          std::unordered_set<u64> *classes = nullptr
        ) {
            const auto *set = runtime.store().find(component.setHandle);
            if (set != nullptr) {
                for (const scripting::script_entry &entry : set->entries) {
                    if (classes != nullptr) {
                        classes->insert(entry.classHash);
                    }
                    collect_script_asset_ids(entry, runtime.classes(), ids);
                }
            }
        }

        /// <summary>
        /// Only the edit world's script components count. The same store also holds copies of
        /// sets in archives, and an entry in the edit world has no live managed instance.
        /// </summary>
        void collect_script_column_asset_ids(
          const ecs::archetype &owner,
          const scripting::script_runtime &runtime,
          std::unordered_set<assets::asset_id> &ids
        ) {
            for (u32 chunk = 0; chunk < owner.chunk_count(); ++chunk) {
                const auto *scripts = static_cast<const scripting::script_component *>(
                  owner.chunk_column(chunk, runtime.script_component_id())
                );
                if (scripts == nullptr) {
                    continue;
                }
                const u32 count = owner.chunk_entity_count(chunk);
                for (u32 row = 0; row < count; ++row) {
                    collect_script_set_assets(scripts[row], runtime, ids);
                }
            }
        }
#endif

        /// <summary>
        /// Lets go of what edits brought into the scene and the scene names no longer, and unloads every asset nothing
        /// holds. Returns how many were unloaded.
        /// </summary>
        u32 unload_unreferenced(editor_context &context, assets::asset_manager &manager) {
            // What edits brought into the scene is held (scene_assets) until the scene names it no longer, which is
            // found out here. Script fields and what play left behind are kept alive for this collection only.
            // Existing pins stay untouched.
            const ecs::world &world = context.world();
            std::unordered_set<assets::asset_id> referenced = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            const scripting::script_runtime *runtime = context.scripting();
#endif
            for (const ecs::archetype *owner : world.archetypes()) {
                if (owner->entity_count() == 0) {
                    continue;
                }
                for (const ecs::component_id component : owner->layout().components) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (runtime != nullptr && runtime->world() == &world &&
                        component == runtime->script_component_id()) {
                        collect_script_column_asset_ids(*owner, *runtime, referenced);
                        continue;
                    }
#endif
                    const ecs::component_info &info = world.registry().info(component);
                    if (!info.assetRefFieldOffsets.empty()) {
                        collect_column_asset_ids(*owner, info, referenced);
                    }
                }
            }
            context.assets_of_scene().keep_only(referenced);
            std::vector<assets::asset_handle> keepAlive = {};
            keepAlive.reserve(referenced.size());
            for (const assets::asset_id &id : referenced) {
                if (manager.state_of(id) == assets::asset_state::LOADED) {
                    keepAlive.push_back(manager.make_handle(id));
                }
            }
            return manager.collect();
        }

        core::result<command_outcome> asset_unload_unused(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            if (database->has_open_batch()) {
                return core::make_error(protocol_error_code::BUSY, "Finish importing assets before unloading them.");
            }
            assets::asset_manager *manager = context.assets();
            if (manager == nullptr) {
                return not_available("the asset manager is not available");
            }
            const u32 unloaded = unload_unreferenced(context, *manager);
            return command_outcome{.result = core::json::object({{"unloaded", unloaded}})};
        }

        core::result<command_outcome> asset_list(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(invocation.context));
            const std::string_view filter = string_or(invocation.args, "filter", "");
            const std::string_view typeFilter = string_or(invocation.args, "type", "");
            const bool includeSubAssets = bool_or(invocation.args, "subAssets", false);
            core::json::document list = core::json::document::array();
            for (const assets::asset_record &record : database->records()) {
                if (!includeSubAssets && record.is_sub_asset()) {
                    continue;
                }
                const std::optional<std::string> path = database->asset_path_of(record.id);
                if (!filter.empty() && (!path.has_value() || path->find(filter) == std::string::npos)) {
                    continue;
                }
                if (!typeFilter.empty()) {
                    const assets::asset_type_desc *type = database->types().find(record.type);
                    if (type == nullptr || type->name != typeFilter) {
                        continue;
                    }
                }
                list.push_back(describe_record(*database, record));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"assets", list}, {"count", list.root().size()}});
            return outcome;
        }

        core::result<command_outcome> asset_importers(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(invocation.context));
            core::json::document list = core::json::document::array();
            for (const auto *importer : database->importers().importers()) {
                core::json::document extensions = core::json::document::array();
                for (const auto extension : importer->extensions()) {
                    extensions.push_back(extension);
                }
                list.push_back(core::json::object({
                  {"id", importer->id()},
                  {"version", importer->version()},
                  {"extensions", extensions},
                  {"defaults", importer->default_settings()},
                  {"settings", describe_import_settings(*importer)},
                }));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"importers", list}, {"count", list.root().size()}});
            return outcome;
        }

        /// <summary>
        /// asset.info is synchronous, including inside a batch. Give a worker a chance to take the read before
        /// helping it. If all workers are busy the main thread takes the job and skips the file instead.
        /// </summary>
        [[nodiscard]] core::json::document asset_info_facts(
          core::jobs::job_system *jobs,
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            core::json::document list = core::json::document::array();
            const auto *cache = database.cache();
            const auto *importer = database.importers().find(record.importerId);
            if (cache == nullptr || importer == nullptr || record.payloadHash == 0 || jobs == nullptr ||
              jobs->worker_count() == 0) {
                return list;
            }
            const auto labels = importer->describe_cooked(nullptr, 0, 0);
            if (!labels.has_value() || labels.value().empty()) {
                return list;
            }
            const auto reader = database.importers().fact_reader(record.importerId);
            std::binary_semaphore started(0);
            std::vector<assets::import_fact> facts = {};
            const auto job = jobs->schedule([&] {
                started.release();
                auto read = read_import_facts(*cache, reader, record.id, record.payloadHash);
                if (read.has_value()) {
                    facts = std::move(read).value();
                }
            }, core::jobs::job_priority::LOW);
            // Bound the wait for a free worker: even a job waiting for this command must not block its reply.
            constexpr auto QUEUE_BUDGET = std::chrono::milliseconds(100);
            (void) started.try_acquire_for(QUEUE_BUDGET);
            // Only help this job. wait() could run an unrelated task inside a protocol request.
            (void) jobs->wait_until(job, std::chrono::steady_clock::time_point::max());
            for (const auto &fact : facts) {
                list.push_back(core::json::object({
                  {"key", fact.key},
                  {"label", fact.label},
                  {"text", fact.text},
                  {"tooltip", import_fact_help(record.importerId, fact.key)},
                }));
            }
            return list;
        }

        core::result<command_outcome> asset_info(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(invocation.context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "asset"));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, resolve_asset(*database, reference));
            const std::optional<assets::asset_record> record = database->find(id);
            if (!record.has_value()) {
                return core::make_error(
                  protocol_error_code::ASSET_NOT_FOUND,
                  std::format("no asset {}", id.to_string())
                );
            }
            core::json::document result = describe_record(*database, *record);
            result.set("sourceSize", record->sourceSize);
            result.set("sourceWriteTime", record->sourceWriteTime);
            result.set("facts", asset_info_facts(invocation.context.engine_context().jobs, *database, *record));
            const auto diagnostics = database->last_import(id);
            result.set("lastFailure", diagnostics.failure);
            core::json::document warnings = core::json::document::array();
            for (const auto &warning : diagnostics.warnings) {
                warnings.push_back(warning);
            }
            result.set("warnings", warnings);
            core::json::document dependencies = core::json::document::array();
            for (const assets::asset_id &dependency : database->dependencies_of(id)) {
                dependencies.push_back(dependency.to_string());
            }
            result.set("dependencies", dependencies);
            result.set("subAssets", sub_assets_of(*database, id));
            const core::result<assets::asset_meta> meta = database->read_meta(id);
            if (meta.has_value()) {
                result.set("settings", meta.value().settings);
            }
            if (invocation.context.assets() != nullptr) {
                result.set("state", assets::to_string(invocation.context.assets()->state_of(id)));
            }
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
        }

        core::result<command_outcome> asset_create_folder(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(std::string path, checked_asset_path(pathText));
            CONJURE_TRY(prepare_asset_write(context, path, asset_write_target::NEW_FOLDER));
            const core::result<void> created = context.filesystem().create_directories(path);
            if (!created.has_value()) {
                return io_error(std::format("cannot create '{}': {}", path, created.get_error().message()));
            }
            command_outcome outcome = {};
            context.note_asset_folders_changed();
            outcome.label = std::format("Create folder '{}'", path);
            outcome.result = core::json::object({{"path", path}});
            outcome.inverse = command_inverse{"asset.delete", core::json::object({{"asset", path}})};
            auto &edit = append_file(*outcome.inverse);
            edit.path = path;
            edit.folder = true;
            return outcome;
        }

        [[nodiscard]] bool is_reference_document(const assets::asset_record &record) noexcept {
            return !record.is_sub_asset() &&
              (record.importerId == scene::SCENE_IMPORTER_ID || record.importerId == scene::PREFAB_IMPORTER_ID);
        }

        // The archive keeps the component under its saved name even in builds without scripting.
        constexpr std::string_view SAVED_SCRIPT_COMPONENT = "conjure.scripting.script_component";
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        static_assert(SAVED_SCRIPT_COMPONENT == scripting::SCRIPT_COMPONENT_NAME);
#endif

        /// <summary>
        /// Without a runtime a scalar or list field may name an asset. Fields explicitly saved as
        /// entity links cannot. Both saved documents and unresolved components use this layout.
        /// </summary>
        void collect_saved_script_assets(
          const core::json::value &component,
          std::unordered_set<assets::asset_id> &ids,
          std::unordered_set<u64> *classes
        ) {
            for (const auto script : component["scripts"]) {
                if (classes != nullptr) {
                    const auto name = script["class"].as_string();
                    classes->insert(script["hash"].as_u64(core::hash::fnv1a64(name)));
                }
                const auto names = script["entityFields"];
                for (const auto field : script["fields"].members()) {
                    const bool entity = std::any_of(names.begin(), names.end(), [&](const auto name) {
                        return name.as_string() == field.key;
                    });
                    if (!entity) {
                        collect_script_value(field.item, ids);
                    }
                }
            }
        }

        /// <summary>
        /// The same for a version 2 file, which holds its scripts on its own parts and in what it says about the
        /// parts of a copy: a whole script component it sets or adds, an entry a list row adds, and the fields a
        /// list row sets on an entry of the prefab inside.
        /// </summary>
        void collect_nested_script_assets(
          const core::json::value &root,
          std::unordered_set<assets::asset_id> &ids,
          std::unordered_set<u64> *classes
        ) {
            for (const auto entity : root["entities"]) {
                collect_saved_script_assets(entity["components"][SAVED_SCRIPT_COMPONENT], ids, classes);
            }
            for (const auto change : root["changes"]) {
                const auto edit = change["components"][SAVED_SCRIPT_COMPONENT];
                collect_saved_script_assets(edit["set"], ids, classes);
                collect_saved_script_assets(edit["add"], ids, classes);
                for (const auto row : edit["list"]) {
                    const bool added = row["add"].is_object();
                    const auto script = added ? row["add"] : row;
                    if (classes != nullptr && script["hash"].is_number()) {
                        classes->insert(script["hash"].as_u64());
                    }
                    const auto names = script["entityFields"];
                    for (const auto field : script[added ? "fields" : "set"].members()) {
                        const bool entity = std::any_of(names.begin(), names.end(), [&](const auto name) {
                            return name.as_string() == field.key;
                        });
                        if (!entity) {
                            collect_script_value(field.item, ids);
                        }
                    }
                }
            }
        }

        void collect_unresolved_script_assets(
          const ecs::unresolved_components &unknown,
          std::unordered_set<assets::asset_id> &ids,
          std::unordered_set<u64> *classes
        ) {
            for (const auto &entry : unknown.entries) {
                if (entry.name != SAVED_SCRIPT_COMPONENT) {
                    continue;
                }
                const auto parsed = core::json::document::parse(entry.json);
                if (parsed.has_value()) {
                    collect_saved_script_assets(parsed.value().root(), ids, classes);
                }
            }
        }

        /// <summary>
        /// Read typed asset_ref fields, including elements of arrays, and script fields. A name,
        /// tag or entity guid that happens to spell a missing uuid is not a reference to the asset.
        /// </summary>
        [[nodiscard]] std::unordered_set<assets::asset_id> document_asset_ids(
          [[maybe_unused]] editor_context &context,
          const ecs::entity_archive &archive,
          std::unordered_set<u64> *classes = nullptr
        ) {
            std::unordered_set<assets::asset_id> ids = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            const auto *runtime = context.scripting();
#endif
            const auto unresolved = archive.registry().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
            for (const auto &entry : archive.entries()) {
                for (const auto &component : entry.components) {
                    if (component.id == unresolved && component.bytes.size() == sizeof(ecs::unresolved_components)) {
                        const auto *unknown = reinterpret_cast<const ecs::unresolved_components *>(
                          component.bytes.data()
                        );
                        collect_unresolved_script_assets(*unknown, ids, classes);
                        continue;
                    }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (runtime != nullptr && component.id == runtime->script_component_id() &&
                      component.bytes.size() == sizeof(scripting::script_component)) {
                        scripting::script_component scripts = {};
                        std::memcpy(&scripts, component.bytes.data(), sizeof(scripts));
                        collect_script_set_assets(scripts, *runtime, ids, classes);
                        continue;
                    }
#endif
                    const auto &info = archive.registry().info(component.id);
                    for (const u32 offset : info.assetRefFieldOffsets) {
                        assets::asset_id id = {};
                        if (offset + sizeof(id) > component.bytes.size()) {
                            continue;
                        }
                        std::memcpy(&id, component.bytes.data() + offset, sizeof(id));
                        if (!id.is_null()) {
                            ids.insert(id);
                        }
                    }
                }
            }
            return ids;
        }

        /// <summary>
        /// A save can precede its watcher pass. Return true to replace the cooked edges only when a
        /// changed source could be read. A current file can add references but never hide a cooked
        /// dependency of a module that is no longer loaded.
        /// </summary>
        [[nodiscard]] bool collect_file_references(
          editor_context &context,
          const assets::asset_database &database,
          const assets::asset_record &record,
          std::unordered_set<assets::asset_id> &ids,
          std::unordered_set<u64> *classes = nullptr
        ) {
            const auto file = database.file_path_of(record.id);
            if (!file.has_value()) {
                return false;
            }
            auto &files = *database.mounts()[record.mountIndex].fileSystem;
            const auto status = files.stat(*file);
            if (!status.has_value() || !status.value().isRegular) {
                return false;
            }
            const bool current = record.status == assets::asset_record_status::OK &&
              record.sourceSize == status.value().size &&
              record.sourceWriteTime == static_cast<i64>(status.value().writeTimeNanoseconds) &&
              !database.is_stale(record.id);
            // Script fields are absent from the cooked dependency list (05_assets.md 3.8), even when
            // the editor has no runtime and preserves the component as unresolved JSON.
            const auto text = files.read_text_file(*file);
            if (!text.has_value()) {
                return false;
            }
            if (current && text.value().find(SAVED_SCRIPT_COMPONENT) == std::string::npos) {
                // A JSON Unicode escape can spell any character of the component name.
                if (text.value().find("\\u") == std::string::npos) {
                    return false;
                }
            }
            const auto json = core::json::document::parse(text.value());
            if (!json.has_value()) {
                return false;
            }
            const auto version = scene::read_file_version(json.value().root());
            if (version.has_value() && version.value() == scene::NESTED_FORMAT_VERSION) {
                // Nothing is decoded: the file's own typed fields and prefabs are read from its text, as its importer
                // reads them, and a script field counts when it holds an id, with or without class information.
                const auto nested = scene::read_prefab_file(json.value().root(), *file);
                if (!nested.has_value()) {
                    return false;
                }
                if (!current) {
                    const auto named = scene::file_asset_ids(nested.value(), context.components());
                    ids.insert(named.begin(), named.end());
                }
                collect_nested_script_assets(json.value().root(), ids, classes);
                return !current;
            }
            if (current && context.scripting() == nullptr) {
                // No class information to consult. Reading the fields directly avoids the warnings
                // an archive reader would issue for every unknown component in every document.
                for (const auto entity : json.value().root()["archive"]["entities"]) {
                    // The archive preserves every occurrence of an unresolved component.
                    for (const auto component : entity["components"].members()) {
                        if (component.key == SAVED_SCRIPT_COMPONENT) {
                            collect_saved_script_assets(component.item, ids, classes);
                        }
                    }
                }
                return false;
            }
            std::shared_ptr<const ecs::entity_archive> archive = {};
            if (record.importerId == scene::SCENE_IMPORTER_ID) {
                const auto parsed = scene::scene_serializer::parse_document(json.value().root(), context.components());
                if (parsed.has_value()) {
                    archive = parsed.value().archive;
                }
            } else {
                const auto parsed = scene::scene_serializer::parse_prefab(json.value().root(), context.components());
                if (parsed.has_value()) {
                    archive = parsed.value().archive;
                }
            }
            if (archive == nullptr) {
                return false;
            }
            ids = document_asset_ids(context, *archive, classes);
            return !current;
        }

        /// <summary>
        /// A file that is gone uses nothing any more. The open scene does, also without its file.
        /// </summary>
        [[nodiscard]] bool can_use(editor_context &context, const assets::asset_id &user) {
            return has_source(context, user) || context.is_open_scene(user);
        }

        /// <summary>
        /// 'missing' contains primary and child uuids. Reuse the records already read for the deletion.
        /// Replace both added and removed edges for fresh documents before walking the reverse graph.
        /// </summary>
        [[nodiscard]] std::vector<std::string> missing_asset_references(
          editor_context &context,
          const assets::asset_database &database,
          std::span<const assets::asset_record> records,
          std::span<const assets::asset_id> missing,
          const std::unordered_set<assets::asset_id> &selected,
          std::string &outSource
        ) {
            std::unordered_set<assets::asset_id> changed = {};
            std::unordered_map<assets::asset_id, std::vector<assets::asset_id>> newUsers = {};
            for (const auto &record : records) {
                if (!is_reference_document(record)) {
                    continue;
                }
                std::unordered_set<assets::asset_id> ids = {};
                if (collect_file_references(context, database, record, ids)) {
                    changed.insert(record.id);
                }
                for (const auto &id : ids) {
                    newUsers[id].push_back(record.id);
                }
            }

            std::vector<assets::asset_id> pending(missing.begin(), missing.end());
            // Remember which missing primary led to each user. The first selected file may be unused.
            std::unordered_map<assets::asset_id, assets::asset_id> reached = {};
            for (const auto &id : missing) {
                const auto record = database.find(id);
                reached.emplace(id, record.has_value() && record->is_sub_asset() ? record->parentId : id);
            }
            for (usize index = 0; index < pending.size(); ++index) {
                const auto target = pending[index];
                const auto source = reached.find(target)->second;
                for (const auto &user : database.dependents_of(target)) {
                    if (!changed.contains(user) && !reached.contains(user) && can_use(context, user)) {
                        reached.emplace(user, source);
                        pending.push_back(user);
                    }
                }
                const auto fresh = newUsers.find(target);
                if (fresh != newUsers.end()) {
                    for (const auto &user : fresh->second) {
                        if (reached.try_emplace(user, source).second) {
                            pending.push_back(user);
                        }
                    }
                }
            }

            std::vector<std::string> paths = {};
            const auto note = [&](const assets::asset_id &id, std::string name) {
                const auto user = database.find_by_path(name);
                if (user.has_value() && selected.contains(*user)) {
                    return;
                }
                if (paths.empty()) {
                    const auto source = reached.find(id)->second;
                    outSource = database.asset_path_of(source).value_or(source.to_string());
                }
                paths.push_back(std::move(name));
            };
            for (usize index = missing.size(); index < pending.size(); ++index) {
                const auto record = database.find(pending[index]);
                if (record.has_value() && is_reference_document(*record)) {
                    if (auto path = database.asset_path_of(record->id); path.has_value()) {
                        note(record->id, std::move(*path));
                    }
                }
            }
            // An unsaved addition counts as well as what is still in the saved file. During play it is in the snapshot,
            // which play.stop puts back.
            if (context.has_scene() && (context.scene_dirty() || !context.play().is_editing())) {
                std::optional<core::result<scene::scene_snapshot>> captured = {};
                const scene::scene_snapshot *edited = context.play().snapshot();
                if (edited == nullptr) {
                    captured.emplace(scene::capture(context.scene()));
                    edited = captured->has_value() ? &captured->value() : nullptr;
                }
                if (edited != nullptr) {
                    for (const auto &id : document_asset_ids(context, edited->archive)) {
                        if (reached.contains(id)) {
                            note(id, context.scene_path().empty() ?
                              std::string(context.scene().name()) : context.scene_path());
                            break;
                        }
                    }
                }
            }
            std::sort(paths.begin(), paths.end());
            paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
            return paths;
        }

        [[nodiscard]] core::result<void> check_missing_references(
          command_invocation &invocation,
          const assets::asset_database &database,
          std::span<const assets::asset_record> records,
          std::span<const assets::asset_id> ids,
          const std::unordered_set<assets::asset_id> &selected
        ) {
            if (bool_or(invocation.args, "force", false)) {
                return core::result<void>::success();
            }
            std::string path = {};
            auto references = missing_asset_references(invocation.context, database, records, ids, selected, path);
            if (references.empty()) {
                return core::result<void>::success();
            }
            const usize count = references.size();
            references.resize(std::min<usize>(count, 20));
            invocation.errorDetails.set("missingSource", true);
            invocation.errorDetails.set("path", path);
            invocation.errorDetails.set("count", count);
            invocation.errorDetails.set("references", string_array(references));
            return invalid_args(std::format(
              "missing asset '{}' is still referenced by {} scene(s) or prefab(s). Use force to forget it",
              path,
              count
            ));
        }

        [[nodiscard]] core::result<command_inverse> missing_inverse(
          const assets::asset_database &database,
          const assets::asset_id &id,
          std::string_view path
        ) {
            const auto family = database.capture_missing_asset(id);
            if (!family.has_value()) {
                return wrap(family.get_error());
            }
            auto edit = std::make_shared<asset_edit>();
            edit->id = id;
            edit->path = path;
            edit->removal = true;
            edit->missing = true;
            edit->recordOnly = database.is_shadowed(id);
            edit->written = stamp(family.value());
            command_inverse inverse = {};
            inverse.name = "asset.restore";
            inverse.args = core::json::object({
              {"path", path}, {"missingUuid", id.to_string()}, {"missingBase64", base64_encode(family.value())}
            });
            if (edit->recordOnly) {
                inverse.args.set("recordOnly", true);
            }
            inverse.fileEdit = std::move(edit);
            return inverse;
        }

        core::result<command_outcome> delete_folder(
          editor_context &context,
          std::string_view reference,
          const core::error &reason
        ) {
            // Not an asset: an empty folder inside the mount may be deleted.
            CONJURE_TRY_ASSIGN(const std::string path, checked_asset_path(reference));
            CONJURE_TRY(require_writable(context, path));
            const core::result<core::vfs::file_stat> stat = context.filesystem().stat(path);
            if (!stat.has_value() || !stat.value().isDirectory) {
                return core::error(reason);
            }
            const core::result<void> removed = context.filesystem().remove(path);
            if (!removed.has_value()) {
                return io_error(std::format("cannot remove '{}': {}", path, removed.get_error().message()));
            }
            command_outcome outcome = {};
            context.note_asset_folders_changed();
            outcome.label = std::format("Delete folder '{}'", path);
            outcome.result = core::json::object({{"path", path}, {"folder", true}});
            outcome.inverse = command_inverse{"asset.create_folder", core::json::object({{"path", path}})};
            auto &edit = append_file(*outcome.inverse);
            edit.path = path;
            edit.folder = true;
            return outcome;
        }

        void warn_deleted_startup(editor_context &context, std::string_view shownPath) {
            // Allowed, because the project may be about to get another startup scene, but never silent: the
            // next start of the project finds no scene to load. The event reaches protocol clients, and the
            // same words at WARN reach the Console, where someone who deleted the file in the window looks.
            const std::string message = std::format(
              "'{}' was the project's startup scene: {} still names it, so the project starts "
              "without a scene until project.set_settings names another or the file is restored",
              shownPath, context.project()->file_name()
            );
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
            context.events().emit(
              editor_event::WARNING,
              core::json::object({
                {"code", "STARTUP_SCENE_DELETED"},
                {"message", message},
                {"path", shownPath},
              })
            );
        }

        struct delete_target {
            assets::asset_id id = {};
            std::string path = {};
            bool missing = false;
            bool open = false;
            bool startup = false;
            std::vector<assets::sub_asset_entry> children = {};
        };

        /// <summary>
        /// Whether the next file of a deletion goes into an undo file: those the request holds pass the inline limit
        /// with it. 'inlineBytes' counts the others.
        /// </summary>
        [[nodiscard]] bool passes_inline_limit(u64 bytes, u64 &inlineBytes) noexcept {
            if (inlineBytes + bytes > undo_payload_store::INLINE_LIMIT) {
                return true;
            }
            inlineBytes += bytes;
            return false;
        }

        [[nodiscard]] u64 source_size(assets::asset_database &database, const assets::asset_id &id) {
            const auto status = source_files(database, id).stat(database.file_path_of(id).value_or(""));
            return status.has_value() ? status.value().size : 0;
        }

        /// <summary>
        /// The room the files of a deletion take in its undo step, split as deletion_inverse() splits them.
        /// </summary>
        [[nodiscard]] undo_size deletion_size(
          editor_context &context,
          assets::asset_database &database,
          std::span<const delete_target> targets
        ) {
            undo_size size = {};
            u64 inlineBytes = 0;
            for (const delete_target &target : targets) {
                const u64 bytes = target.missing ? 0 : source_size(database, target.id);
                if (context.undo_payloads().available() && passes_inline_limit(bytes, inlineBytes)) {
                    size.disk += bytes;
                } else {
                    size.memory += static_cast<usize>(base64_size(bytes));
                }
            }
            return size;
        }

        /// <summary>
        /// Build every inverse before any removal. One history guard checks all destinations together. The files that
        /// pass the inline limit together get undo files, which 'keeper' fills as the deletion takes them away; with
        /// 'inMemory' none does.
        /// </summary>
        [[nodiscard]] core::result<command_inverse> deletion_inverse(
          editor_context &context,
          assets::asset_database &database,
          std::span<const delete_target> targets,
          bool group,
          undo_file_keeper &keeper,
          bool inMemory
        ) {
            undo_payload_store &store = context.undo_payloads();
            std::vector<command_inverse> restores = {};
            restores.reserve(targets.size());
            u64 inlineBytes = 0;
            const auto contents_of = [&](const delete_target &target) {
                std::shared_ptr<undo_payload> payload = keeper.payload_of(target.id);
                if (payload != nullptr || inMemory || !store.available()) {
                    return payload;
                }
                if (!passes_inline_limit(source_size(database, target.id), inlineBytes)) {
                    return payload;
                }
                payload = store.reserve(undo_payload_use::UNDO, target.path);
                keeper.expect(target.id, payload);
                return payload;
            };
            for (const delete_target &target : targets) {
                auto restore = target.missing ? missing_inverse(database, target.id, target.path) :
                  restore_inverse_for(context, database, target.id, true, target.children, contents_of(target));
                if (!restore.has_value()) {
                    return core::error(restore.get_error());
                }
                restores.push_back(std::move(restore).value());
            }
            if (!group) {
                return std::move(restores.front());
            }
            command_inverse inverse = {};
            inverse.name = "asset.restore";
            inverse.fileEdit = std::move(restores.front().fileEdit);
            auto members = core::json::document::array();
            inverse.payloads = keeper.payloads();
            for (auto &restore : restores) {
                if (restore.fileEdit) {
                    inverse.fileEdit->together.push_back(std::move(*restore.fileEdit));
                }
                if (has_contents(restore.args.root())) {
                    restore.args.set("deferImport", true);
                }
                members.push_back(core::json::object({{"cmd", restore.name}, {"args", restore.args}}));
            }
            inverse.args = core::json::object({{"path", targets.front().path}, {"deleted", members}});
            return inverse;
        }

        core::result<command_outcome> asset_delete(command_invocation &invocation) {
            if (const auto *edit = invocation.files.edit; edit && edit->resolution) {
                return resolving::replay(invocation, *edit->resolution);
            }
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            if (!invocation.takingBack && invocation.args.contains("previous")) {
                return invalid_args("only history may supply previous file state");
            }
            // In a batch a later step may fail and need the files back, those kept for a redo as well.
            undo_file_keeper keeper(context, needs_asset_history(invocation));
            if (invocation.args.contains("keepFiles")) {
                if (!invocation.takingBack) {
                    return invalid_args("only history may name undo files");
                }
                CONJURE_TRY(keeper.expect_named(context, invocation.args["keepFiles"]));
            }
            const bool group = invocation.args.contains("assets");
            if (invocation.args["dryRun"].as_bool() && invocation.args.contains("previous")) {
                return invalid_args("History cannot preview a deletion.");
            }
            std::vector<std::string_view> references = {};
            if (group) {
                const auto listed = invocation.args["assets"];
                if (invocation.args.contains("asset") || invocation.args.contains("previous") ||
                  !listed.is_array() || listed.size() == 0) {
                    return invalid_args("provide either one asset or a non-empty assets array");
                }
                for (const auto member : listed) {
                    if (!member.is_string() || member.as_string().empty()) {
                        return invalid_args("assets must be non-empty asset references");
                    }
                    references.push_back(member.as_string());
                }
            } else {
                CONJURE_TRY_ASSIGN(const auto name, require_string(invocation.args, "asset"));
                references.push_back(name);
            }

            std::vector<delete_target> targets = {};
            std::vector<assets::asset_id> ids = {};
            std::unordered_set<assets::asset_id> selected = {};
            std::unordered_set<assets::asset_id> missing = {};
            const std::string startup = startup_scene_asset_path(context);
            std::vector<assets::asset_id> missingIds = {};
            bool closeScene = false;
            for (std::string_view reference : references) {
                const auto resolved = resolve_asset(*database, reference);
                if (!resolved.has_value()) {
                    if (group) {
                        return core::error(resolved.get_error());
                    }
                    if (invocation.args["dryRun"].as_bool() || invocation.args.contains("resolutions")) {
                        return resolved.get_error();
                    }
                    return delete_folder(context, reference, resolved.get_error());
                }
                const auto id = resolved.value();
                if (!selected.insert(id).second) {
                    return invalid_args("each asset may occur only once");
                }
                const auto record = database->find(id);
                if (!record.has_value() || record->is_sub_asset()) {
                    return invalid_args("only primary assets can be deleted");
                }
                const auto path = database->asset_path_of(id).value_or(id.to_string());
                CONJURE_TRY(require_writable(context, path));
                const bool open = context.is_open_scene(id);
                if (open) {
                    CONJURE_TRY(check_open_scene_delete(invocation, path));
                    closeScene = true;
                }
                const bool gone = presence_of(context, id) != source_presence::THERE;
                // A group must be able to register every restored member before any import. A scan's
                // temporary id for damaged or duplicate metadata cannot be registered by add_file.
                if (group && !gone && (record->status == assets::asset_record_status::META_INVALID ||
                  record->status == assets::asset_record_status::DUPLICATE_UUID)) {
                    return invalid_args(std::format(
                      "Repair the invalid or duplicate .meta of '{}' before deleting this selection.", path
                    ));
                }
                if (gone) {
                    missing.insert(id);
                    missingIds.push_back(id);
                }
                ids.push_back(id);
                targets.push_back({id, path, gone, open, context.names_asset(startup, id)});
            }
            // Share the one record snapshot between cancellation and all reference checks.
            const auto records = database->records();
            std::unordered_map<assets::asset_id, usize> targetIndex = {};
            for (usize index = 0; index < targets.size(); ++index) {
                targetIndex.emplace(targets[index].id, index);
            }
            std::vector<assets::asset_id> removedIds = ids;
            for (const auto &candidate : records) {
                const auto parent = targetIndex.find(candidate.parentId);
                if (parent != targetIndex.end()) {
                    targets[parent->second].children.push_back({candidate.subPath, candidate.id});
                    removedIds.push_back(candidate.id);
                    if (missing.contains(candidate.parentId)) {
                        missingIds.push_back(candidate.id);
                    }
                }
            }
            if (!invocation.takingBack &&
                (invocation.args.contains("resolutions") || invocation.args["dryRun"].as_bool())) {
                command_outcome result = {};
                CONJURE_TRY_ASSIGN(auto foundUses, resolving::inspect(context, removedIds));
                CONJURE_TRY_ASSIGN(auto work, resolving::preview(invocation, result, std::move(foundUses), {}, {}));
                if (invocation.args["dryRun"].as_bool()) {
                    return result;
                }
                return resolving::execute(invocation, std::move(result), work);
            }
            if (!invocation.takingBack && !missing.empty() && !invocation.args.contains("previous")) {
                CONJURE_TRY(check_missing_references(
                  invocation, *database, records, missingIds, selected
                ));
            }
            auto users = core::json::document::array();
            if (!invocation.takingBack) {
                std::vector<std::string> owners = {};
                if (const auto *snapshot = context.play().snapshot(); snapshot && !closeScene) {
                    const auto edited = document_asset_ids(context, snapshot->archive);
                    if (std::ranges::any_of(removedIds, [&](const auto &id) { return edited.contains(id); })) {
                        owners.push_back(context.scene_path().empty() ?
                          std::string(context.scene().name()) : context.scene_path());
                    }
                }
                CONJURE_TRY_ASSIGN(const auto foundUses, resolving::inspect(context, removedIds));
                users = resolving::broken_users(foundUses, owners);
            }
            const std::string label = group ? std::format("Delete {} assets", targets.size()) :
              std::format("Delete '{}'", targets.front().path);
            const undo_size files = deletion_size(context, *database, targets);
            if (needs_asset_history(invocation)) {
                CONJURE_TRY(context.dispatcher().reserve_undo(invocation, label, files));
            }
            command_inverse restore = {};
            command_request replay = {};
            // Closing the open scene can fail, and then its file has to come back, also without an undo record.
            const auto prepare = [&](bool inMemory) -> core::result<void> {
                if (!keeps_undo_record(invocation) && !closeScene) {
                    return core::result<void>::success();
                }
                CONJURE_TRY_ASSIGN(
                  restore, deletion_inverse(context, *database, targets, group, keeper, inMemory)
                );
                // The redo moves the same files into the same places, where the undo finds them again.
                replay = {"asset.delete", core::json::document::from_value(invocation.args)};
                if (!keeper.empty()) {
                    replay.args.set("keepFiles", keeper.named());
                    replay.payloads = keeper.payloads();
                }
                if (keeps_undo_record(invocation)) {
                    // Now with every .meta. After the deletion it would be too late for the open scene.
                    undo_size size = undo_stack::size_of(label, replay, restore);
                    size.disk = inMemory ? 0 : files.disk;
                    CONJURE_TRY(context.dispatcher().reserve_undo(invocation, label, size));
                }
                return core::result<void>::success();
            };
            bool rollbackComplete = true;
            const auto remove = [&]() -> core::result<void> {
                for (const delete_target &target : targets) {
                    // A payload of history has the number of the time before, or none.
                    const std::shared_ptr<undo_payload> kept = keeper.payload_of(target.id);
                    if (kept != nullptr && !target.missing) {
                        kept->set_contents(contents_before(
                          context,
                          source_files(*database, target.id),
                          database->file_path_of(target.id).value_or(""),
                          true
                        ));
                    }
                }
                if (!group) {
                    return remove_asset(invocation, *database, ids.front(), keeper, rollbackComplete);
                }
                const auto deleted = database->delete_assets(ids, &keeper, &rollbackComplete);
                if (!deleted.has_value()) {
                    return wrap(deleted.get_error());
                }
                return core::result<void>::success();
            };
            // After a refused deletion: whether every file is in its place again. An undo file that may be the only one
            // there is stays, and is rescued with the last handle.
            const auto took_back = [&]() {
                // Only the database knows if a sidecar was lost. Still rescue any surviving undo files.
                bool all = rollbackComplete;
                for (const delete_target &target : targets) {
                    if (target.missing) {
                        continue;
                    }
                    const std::shared_ptr<undo_payload> kept = keeper.payload_of(target.id);
                    if (kept == nullptr || !kept->stored()) {
                        all = all && presence_of(context, target.id) == source_presence::THERE;
                        continue;
                    }
                    all = discard_if_redundant(
                      *kept, source_files(*database, target.id), database->file_path_of(target.id).value_or("")
                    ) && all;
                }
                return all;
            };
            CONJURE_TRY(prepare(false));
            core::result<void> removed = remove();
            const auto refused_by = [&](const core::error &failure, bool unchanged) {
                tell_history(invocation, unchanged);
                return failure;
            };
            if (!removed.has_value()) {
                const bool unchanged = took_back();
                // A deletion does not fail because the undo folder cannot be written, nor does the undo of an import.
                // The redo of a deletion does: its undo counts on the undo files.
                const bool refused = !keeper.failure().has_value() || (invocation.takingBack && keeper.undo_failed());
                if (refused || !unchanged) {
                    return refused_by(removed.get_error(), unchanged);
                }
                const core::error cause = *keeper.failure();
                if (keeps_undo_record(invocation)) {
                    CONJURE_TRY(admit_in_memory(invocation, files.disk, label, cause));
                }
                if (keeps_undo_record(invocation)) {
                    warn_kept_in_memory(targets.front().path, cause);
                }
                keeper = undo_file_keeper(context, true);
                CONJURE_TRY(prepare(true));
                removed = remove();
                if (!removed.has_value()) {
                    return refused_by(removed.get_error(), took_back());
                }
            }
            const asset_edit *original = invocation.files.edit;
            if (!group && restore.fileEdit && original != nullptr && (original->generated || model_pair(*original))) {
                // Undo of a re-dropped folder leaves the old missing record and any former sidecar.
                // Rollback of this child must recognize exactly what remove_asset put back.
                restore.fileEdit->registered = original->registered;
                restore.fileEdit->previousMeta = original->previousMeta;
            }
            if (context.assets() != nullptr) {
                for (const auto &removedId : removedIds) {
                    context.assets_of_scene().give_up(removedId);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (auto *scripts = context.scripting(); scripts != nullptr && scripts->give_up.is_bound()) {
                        scripts->give_up(removedId);
                    }
#endif
                    context.assets()->cancel_load(removedId);
                }
            }
            // A refused file removal must never cost an open scene its unsaved changes (D4).
            if (closeScene) {
                CONJURE_TRY(close_deleted_scene(invocation, restore));
                if (!keeps_undo_record(invocation)) {
                    // The person agreed that it goes for good. Only a scene that could not be closed needed it.
                    for (const std::shared_ptr<undo_payload> &payload : keeper.payloads()) {
                        payload->expire();
                    }
                }
            }
            command_outcome outcome = {};
            auto results = core::json::document::array();
            for (const auto &target : targets) {
                if (target.startup) {
                    warn_deleted_startup(context, target.path);
                }
                auto result = core::json::object({
                  {"uuid", target.id.to_string()},
                  {"path", target.path},
                  {"closedScene", target.open},
                  {"startupScene", target.startup},
                });
                if (group) {
                    results.push_back(result);
                } else {
                    outcome.result = std::move(result);
                }
            }
            if (group) {
                outcome.result = core::json::object({{"assets", results}, {"count", targets.size()}});
            }
            outcome.result.set("brokenReferences", users);
            outcome.label = label;
            if (!needs_asset_history(invocation)) {
                outcome.skipRecording = true;
            } else if (keeps_undo_record(invocation)) {
                outcome.inverse = std::move(restore);
                outcome.replay = std::move(replay);
            } else {
                mark_unrecorded(invocation, outcome);
            }
            return outcome;
        }

        struct folder_listing {
            std::vector<std::string> facts = {};
            std::unordered_set<std::string> files = {};
            std::unordered_set<std::string> linkNames = {};
            std::unordered_map<u64, std::vector<std::string>> classes = {};
            u64 bytes = 0;
            usize sidecars = 0;
            usize links = 0;
        };

        [[nodiscard]] std::string folder_text(const std::filesystem::path &path) {
            const auto text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        [[nodiscard]] bool supported_folder_name(const std::filesystem::path &name) {
            return CONJURE_PLATFORM_WINDOWS == 0 || core::vfs::path_utils::is_portable_name(folder_text(name));
        }

        // Check the same route as staging and removal, including mounts between the trusted
        // project root and a selected directory. No name is reserved or written by CHECK.
        [[nodiscard]] core::result<void> check_folder_route(
          const std::filesystem::path &root,
          const std::filesystem::path &relative
        ) {
            const auto beside = relative.parent_path() / core::uuid::generate().to_string();
            const auto check = core::vfs::move_native_entry_below(
              root, relative, beside, core::vfs::native_move::CHECK
            );
            if (!check.has_value()) {
                if (check.get_error().generic_code() == core::error_code::INVALID_ARGUMENT) {
                    return invalid_args(check.get_error().message());
                }
                if (check.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return invalid_args(std::format("Cannot find the folder '{}'", folder_text(relative)));
                }
                return io_error(check.get_error().message());
            }
            return core::status::success();
        }

        // The project chose the spelling of the mount. Below it require exact names even on a
        // case-insensitive volume, so a short name or alias cannot leave the actual records behind.
        [[nodiscard]] core::result<core::vfs::native_entry> folder_entry(
          const std::filesystem::path &root,
          const std::filesystem::path &mount,
          const std::filesystem::path &relative
        ) {
            using kind = core::vfs::native_entry_kind;
            for (const auto &name : relative) {
                if (!supported_folder_name(name)) {
                    return invalid_args(std::format("Windows cannot use '{}'. Rename it first.", folder_text(name)));
                }
            }
            CONJURE_TRY(check_folder_route(root, relative));
            core::vfs::native_entry found = {root, kind::DIRECTORY};
            auto prefix = mount.begin();
            for (const auto &name : relative) {
                if (found.kind != kind::DIRECTORY || name.empty() || name == "." || name == "..") {
                    return invalid_args(std::format("Cannot traverse '{}'", folder_text(found.path)));
                }
                if (prefix != mount.end()) {
                    if (name != *prefix) {
                        return invalid_args("This folder is outside the assets folder");
                    }
                    ++prefix;
                    found.path /= name;
                    CONJURE_TRY_ASSIGN(const auto type, core::vfs::native_kind_of(found.path));
                    if (type != kind::DIRECTORY) {
                        return invalid_args(std::format("Cannot traverse '{}'", folder_text(found.path)));
                    }
                    continue;
                }
                const auto list = core::vfs::list_native_directory(found.path);
                if (!list.has_value()) {
                    return io_error(list.get_error().message());
                }
                const auto entry = std::ranges::find_if(list.value(), [&](const auto &candidate) {
                    return candidate.path.filename() == name;
                });
                if (entry == list.value().end()) {
                    return invalid_args(std::format("Cannot find the folder '{}'", folder_text(relative)));
                }
                found = *entry;
            }
            if (found.kind != kind::DIRECTORY && found.kind != kind::LINK) {
                return invalid_args(std::format("'{}' is not a folder", folder_text(relative)));
            }
            return found;
        }

        // The question needs names, sizes and dates, never the contents of imported files. A C# file
        // is special: its class names, rather than its asset id, are what an object's script saves.
        [[nodiscard]] core::result<folder_listing> list_folder(
          const core::vfs::native_file_system &files,
          std::string_view mount,
          std::string_view file,
          std::string_view path
        ) {
            using kind = core::vfs::native_entry_kind;
            const auto &root = files.root();
            const std::filesystem::path relative(std::u8string(file.begin(), file.end()));
            const std::filesystem::path prefix(std::u8string(mount.begin(), mount.end()));
            CONJURE_TRY_ASSIGN(const auto first, folder_entry(root, prefix, relative));
            folder_listing listing = {};
            std::vector<core::vfs::native_entry> pending = {first};
            while (!pending.empty()) {
                const auto entry = std::move(pending.back());
                pending.pop_back();
                const auto name = folder_text(entry.path.lexically_relative(first.path));
                const auto shown = name == "." ? std::string(path) : std::format("{}/{}", path, name);
                if (!supported_folder_name(entry.path.filename())) {
                    return invalid_args(std::format("Windows cannot use '{}' here. Rename it first.", shown));
                }
                if (entry.kind == kind::LINK) {
                    // Neither stat nor last_write_time is safe here. Both would read the target.
                    ++listing.links;
                    listing.linkNames.insert(shown);
                    listing.facts.push_back(std::format("link {}", name));
                    continue;
                }
                const auto native = core::native_path(entry.path);
                std::error_code error = {};
                if (entry.kind != kind::DIRECTORY) {
                    const auto written = std::filesystem::last_write_time(native, error);
                    if (error) {
                        return io_error(std::format(
                          "Cannot inspect '{}': {}", shown, core::system_error_message(error)
                        ));
                    }
                    listing.facts.push_back(std::format("time {} {}", written.time_since_epoch().count(), name));
                }
                u64 size = 0;
                if (entry.kind == kind::DIRECTORY) {
                    // The first entry was checked before looking up its spelling.
                    if (entry.path != first.path) {
                        CONJURE_TRY(check_folder_route(root, entry.path.lexically_relative(root)));
                    }
                    CONJURE_TRY_ASSIGN(auto children, core::vfs::list_native_directory(entry.path));
                    for (auto &child : children) {
                        pending.push_back(std::move(child));
                    }
                } else {
                    listing.files.insert(shown);
                    if (core::str::iends_with(name, ".meta")) {
                        ++listing.sidecars;
                    }
                    if (entry.kind == kind::REGULAR_FILE) {
                        size = std::filesystem::file_size(native, error);
                        if (error || size > std::numeric_limits<u64>::max() - listing.bytes) {
                            return io_error(std::format("Cannot measure '{}'", shown));
                        }
                        listing.bytes += size;
                        if (core::str::iends_with(name, ".cs")) {
                            CONJURE_TRY_ASSIGN(const auto text, read_source_file(entry.path));
                            for (const auto &type : csharp::read_source(text).classes) {
                                if (!type.isFileLocal) {
                                    listing.classes[core::hash::fnv1a64(type.fullName)].push_back(shown);
                                }
                            }
                        }
                    }
                }
                listing.facts.push_back(std::format("{} {} {}", static_cast<u32>(entry.kind), size, name));
            }
            return listing;
        }

        struct folder_uses {
            std::vector<std::string> used = {};
            std::vector<std::string> references = {};
            std::vector<std::string> scripts = {};
            std::vector<assets::asset_id> removed = {};
            core::json::document assets = core::json::document::array();
            std::string startup = "";
        };

        // One pass over registered documents per question, independent of how many files the folder
        // contains. A reference to a part uses the source, and references within the tree go with it.
        [[nodiscard]] core::result<folder_uses> uses_of_folder(
          editor_context &context,
          const assets::asset_database &database,
          const std::string &path,
          folder_listing &listing
        ) {
            folder_uses uses = {};
            const auto records = database.records();
            const auto prefix = path + "/";
            const auto inside = [&](const std::string &name) { return name == path || name.starts_with(prefix); };
            const auto startup = startup_scene_asset_path(context);
            const auto note = [&](const std::string &name, const std::string &user) {
                uses.used.push_back(name);
                uses.references.push_back(user);
                listing.facts.push_back(std::format("use {} {}{}", name.size(), name, user));
            };
            std::unordered_map<assets::asset_id, std::string> sources = {};
            if (context.has_scene() && inside(context.scene_path())) {
                return invalid_args(std::format("Close '{}' before deleting its folder", context.scene_path()));
            }
            // Properties lists full asset paths separated by ", ". A file name itself may contain a comma.
            const auto pending = context.pending_import_files();
            if (pending.starts_with(prefix) || pending.find(", " + prefix) != std::string::npos) {
                return invalid_args(std::format("Apply or revert the changes in Properties first: {}", pending));
            }
            for (const auto &record : records) {
                if (database.mounts()[record.mountIndex].name != "assets") {
                    continue;
                }
                const auto source = assets::make_asset_path("assets", record.relativePath);
                if (!inside(source)) {
                    continue;
                }
                if (source == path && listing.linkNames.contains(path)) {
                    return invalid_args(std::format("'{}' is a registered file. Use asset.delete instead.", path));
                }
                // Detaching the records also forgets missing sources and every part. A link has
                // a name and users even though none of its target's bytes go with the folder.
                uses.removed.push_back(record.id);
                sources.emplace(record.id, source);
                if (record.is_sub_asset()) {
                    continue;
                }
                const bool sceneFile = record.importerId == scene::SCENE_IMPORTER_ID && listing.files.contains(source);
                if (sceneFile && context.is_open_scene(record.id)) {
                    return invalid_args(std::format("Close '{}' before deleting its folder", source));
                }
                const bool starts = startup == source || (sceneFile && context.names_asset(startup, record.id));
                if (starts) {
                    uses.startup = source;
                }
                uses.assets.push_back(core::json::object({
                  {"uuid", record.id.to_string()}, {"path", source}, {"closedScene", false}, {"startupScene", starts}
                }));
            }
            if (listing.files.contains(startup) || listing.linkNames.contains(startup)) {
                uses.startup = startup;
            }
            if (!uses.startup.empty()) {
                note(uses.startup, context.project()->file_name());
            }
            const auto collectOwners = [&](const std::string &file) {
                for (const auto &owner : database.owners_of_side_file(file)) {
                    const auto name = database.asset_path_of(owner);
                    if (name.has_value() && !inside(*name) && has_source(context, owner)) {
                        note(file, *name);
                    }
                }
            };
            std::ranges::for_each(listing.files, collectOwners);
            std::ranges::for_each(listing.linkNames, collectOwners);
            resolving::other_spellings spellings = {.assets = context.project()->assets_directory()};
            std::ranges::for_each(listing.files, [&](const auto &file) { spellings.add(file); });
            std::ranges::for_each(listing.linkNames, [&](const auto &file) { spellings.add(file); });
            for (const auto &record : records) {
                const auto name = record.is_sub_asset() ? std::nullopt : database.asset_path_of(record.id);
                if (!name.has_value() || inside(*name)) {
                    continue;
                }
                for (const auto &side : database.side_files_of(record.id)) {
                    const bool exact = listing.files.contains(side) || listing.linkNames.contains(side);
                    const auto file = exact ? std::string{} : spellings.find(side);
                    if (!file.empty() && has_source(context, record.id)) {
                        note(file, *name);
                    }
                }
            }
            const auto collect = [&](
              const std::string &user,
              const std::unordered_set<assets::asset_id> &ids,
              const std::unordered_set<u64> &classes
            ) {
                for (const auto &id : ids) {
                    const auto found = sources.find(id);
                    if (found != sources.end()) {
                        note(found->second, user);
                    }
                }
                for (const auto hash : classes) {
                    const auto found = listing.classes.find(hash);
                    if (found != listing.classes.end()) {
                        for (const auto &script : found->second) {
                            uses.scripts.push_back(script);
                            note(script, user);
                        }
                    }
                }
            };
            if (!sources.empty() || !listing.classes.empty()) {
                for (const auto &record : records) {
                    const auto name = database.asset_path_of(record.id);
                    if (!name.has_value() || inside(*name)) {
                        continue;
                    }
                    std::unordered_set<assets::asset_id> ids = {};
                    std::unordered_set<u64> classes = {};
                    const bool changed = is_reference_document(record) &&
                      collect_file_references(context, database, record, ids, &classes);
                    if (!changed && !sources.empty()) {
                        for (const auto &id : database.dependencies_of(record.id)) {
                            if (sources.contains(id) && can_use(context, record.id)) {
                                ids.insert(id);
                            }
                        }
                    }
                    collect(*name, ids, classes);
                }
                if (context.has_scene() && (context.scene_dirty() || !context.play().is_editing())) {
                    std::optional<scene::scene_snapshot> saved = {};
                    const auto *edited = context.play().snapshot();
                    if (edited == nullptr) {
                        CONJURE_TRY_ASSIGN(auto snapshot, scene::capture(context.scene()));
                        saved.emplace(std::move(snapshot));
                        edited = &*saved;
                    }
                    std::unordered_set<u64> classes = {};
                    const auto ids = document_asset_ids(context, edited->archive, &classes);
                    const auto user = context.scene_path().empty() ?
                      std::string(context.scene().name()) : context.scene_path();
                    collect(user, ids, classes);
                }
            }
            const auto distinct = [](std::vector<std::string> &names) {
                std::sort(names.begin(), names.end());
                names.erase(std::unique(names.begin(), names.end()), names.end());
            };
            distinct(uses.used);
            distinct(uses.references);
            distinct(uses.scripts);
            distinct(listing.facts);
            return uses;
        }

        [[nodiscard]] std::string folder_token(
          const std::string &path, const folder_listing &listing, bool confirmation
        ) {
            u64 value = core::hash::fnv1a64(path);
            for (const auto &fact : listing.facts) {
                // Earlier history steps can rewrite a sidecar. Keep the independent check of who uses it.
                if (!confirmation && fact.starts_with("time ")) {
                    continue;
                }
                value = core::hash::fnv1a64(std::string_view("\0", 1), value);
                value = core::hash::fnv1a64(fact, value);
            }
            return std::format("{:016x}", value);
        }

        [[nodiscard]] core::result<command_outcome> asset_delete_folder(command_invocation &invocation) {
            if (const auto *edit = invocation.files.edit; edit && edit->resolution) {
                return resolving::replay(invocation, *edit->resolution);
            }
            auto &context = invocation.context;
            // Every refusal precedes the single rename. A failure to purge after that is a warning.
            tell_history(invocation, true);
            CONJURE_TRY_ASSIGN(auto *database, require_database(context));
            CONJURE_TRY_ASSIGN(const auto text, require_string(invocation.args, "path"));
            if (const auto reason = folder_delete_restriction(context, text); !reason.empty()) {
                return invalid_args(reason);
            }
            CONJURE_TRY_ASSIGN(const auto path, checked_asset_path(text));
            CONJURE_TRY(require_writable(context, path));
            const auto *files = dynamic_cast<const core::vfs::native_file_system *>(&database->vfs());
            auto normalised = normalise_asset_path(text);
            if (normalised.ends_with('/')) {
                normalised.pop_back();
            }
            if (files == nullptr || files->is_read_only() || !path.starts_with("assets://") ||
              path.find('#') != std::string::npos || path != normalised ||
                text != core::str::trim(text) ||
                text.starts_with('/') || text.starts_with('\\') || text.find('\0') != std::string_view::npos) {
                return invalid_args("Choose a writable folder below assets:// without redirects or dot segments");
            }
            if (context.imports().running() || database->has_open_batch() ||
                database->deferred_imports().remaining != 0) {
                return core::make_error(protocol_error_code::BUSY, "Wait for asset imports to finish");
            }
            CONJURE_TRY_ASSIGN(const auto file, file_path_for(*database, path));
            auto &store = context.undo_payloads();
            command_outcome outcome = {};
            outcome.label = std::format("Delete folder '{}'", path);
            outcome.skipRecording = invocation.takingBack;
            const auto *history = invocation.files.edit;
            const auto *previous = history == nullptr ? nullptr : history->tree.get();
            if (invocation.takingBack && (previous == nullptr || history->path != path || !previous->slot)) {
                return invalid_args("The original folder is not available in Undo");
            }
            std::error_code rootError = {};
            const bool projectRoot = context.project() != nullptr && std::filesystem::equivalent(
              core::native_path(files->root()), core::native_path(context.project()->root_directory()), rootError
            );
            if (rootError || context.project() == nullptr || (previous != nullptr && !projectRoot)) {
                return io_error("Cannot verify the assets folder for Undo");
            }
            if (previous != nullptr && invocation.files.undo) {
                // Nothing at the old name may be replaced, even an empty directory or a dangling link.
                const auto restored = database->move_folder(previous->records, true, [&]() {
                    return store.move_folder(*previous->slot, file, previous->bytes, true);
                });
                if (!restored.has_value()) {
                    if (restored.get_error().generic_code() == core::error_code::ALREADY_EXISTS) {
                        return core::make_error(
                          protocol_error_code::BUSY,
                          std::format("Free the path '{}' before restoring the folder", path)
                        );
                    }
                    return io_error(std::format("Cannot restore '{}': {}", path, restored.get_error().message()));
                }
                context.note_asset_folders_changed();
                outcome.result = core::json::object({{"path", path}, {"folder", true}});
                return outcome;
            }

            const bool dry = bool_or(invocation.args, "dryRun", false);
            const auto args = core::json::object({{"path", path}});
            const kept_folder *tree = previous;
            if (tree == nullptr) {
                outcome.inverse = command_inverse{"asset.delete_folder", args};
                outcome.replay = command_request{"asset.delete_folder", args};
                auto &edit = append_file(*outcome.inverse);
                edit.path = path;
                edit.tree = std::make_unique<kept_folder>();
                auto captured = database->capture_folder(path);
                if (!captured.has_value()) {
                    return invalid_args(captured.get_error().message());
                }
                edit.tree->records = std::move(captured).value();
                tree = edit.tree.get();
            }
            const auto mounts = database->mounts();
            const auto assetsRoot = std::ranges::find(mounts, "assets", &assets::asset_mount::name);
            if (assetsRoot == mounts.end()) {
                return invalid_args("The project has no assets folder");
            }
            CONJURE_TRY_ASSIGN(auto listing, list_folder(*files, assetsRoot->rootPath, file, path));
            CONJURE_TRY_ASSIGN(const auto uses, uses_of_folder(context, *database, path, listing));
            const auto token = folder_token(path, listing, true);
            const auto expected = string_or(invocation.args, "expected", "");
            if ((previous != nullptr && previous->expected != folder_token(path, listing, false)) ||
                (!invocation.args.contains("resolutions") && invocation.args.contains("expected") &&
                  expected != token)) {
                return core::make_error(
                  protocol_error_code::STALE_STATE, std::format("'{}' or its uses changed. Check it again.", path)
                );
            }

            std::string reason = "";
            if (previous == nullptr) {
                auto &saved = *outcome.inverse->fileEdit->tree;
                saved.expected = folder_token(path, listing, false);
                saved.bytes = listing.bytes;
                auto size = undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse);
                size.disk = saved.bytes;
                if (!projectRoot) {
                    reason = "The assets folder is outside the project, so Undo can't keep this folder.";
                } else {
                    const auto checked = store.check_folder(file);
                    if (!checked.has_value()) {
                        reason = checked.get_error().message();
                    } else if (!context.undo().fits(size)) {
                        reason = "This folder exceeds the Undo size limit.";
                    }
                }
            }
            const bool missingInUse = std::ranges::any_of(uses.used, [&](const std::string &name) {
                return !listing.files.contains(name) && !listing.linkNames.contains(name);
            });
            outcome.result = core::json::object({
              {"path", path}, {"folder", true}, {"dryRun", dry}, {"expected", token},
                {"missingInUse", missingInUse},
              {"assets", uses.assets}, {"count", uses.assets.root().size()},
              {"fileCount", listing.files.size() - listing.sidecars}, {"fileCountWithMeta", listing.files.size()},
              {"links", listing.links}, {"bytes", listing.bytes}, {"usedCount", uses.used.size()},
              {"used", string_array(uses.used)}, {"references", string_array(uses.references)},
              {"missingScripts", string_array(uses.scripts)}, {"startupScene", !uses.startup.empty()},
              {"permanent", !reason.empty()}, {"reason", reason}
            });
            if (previous == nullptr && invocation.args.contains("referenceRevision") &&
                !invocation.args.contains("resolutions")) {
                CONJURE_TRY_ASSIGN(const auto fresh, resolving::inspect(
                  context, uses.removed, std::set<std::string>(listing.files.begin(), listing.files.end())
                ));
                if (resolving::broken_users(fresh).root().size()) {
                    return core::make_error(protocol_error_code::STALE_STATE, "New references need resolving.");
                }
            }
            if (previous == nullptr && invocation.args.contains("resolutions")) {
                outcome.result.set("listingExpected", token);
                const std::set<std::string> names(listing.files.begin(), listing.files.end());
                CONJURE_TRY_ASSIGN(auto foundUses, resolving::inspect(context, uses.removed, names));
                CONJURE_TRY_ASSIGN(auto work, resolving::preview(
                  invocation, outcome, std::move(foundUses), path, token
                ));
                if (!dry) {
                    return resolving::execute(invocation, std::move(outcome), work);
                }
            }
            const bool link = listing.linkNames.contains(path);
            const auto failure = [&](const core::error &error) {
                if (link && error.generic_code() == core::error_code::UNSUPPORTED) {
                    return io_error(std::format(
                      "This linked folder '{}' can't be deleted here because the drive can't move links safely. "
                      "Remove it in the file manager.", path
                    ));
                }
                return io_error(std::format("Cannot delete '{}': {}", path, error.message()));
            };
            if (dry) {
                // The local prompt must show the exact list behind its token, including unrecognised files.
                // Never walk the folder again to populate the disclosure or put these names on the wire.
                if (invocation.clientId == 0) {
                    std::vector<std::string> names = {};
                    for (const auto &entry : listing.files) {
                        if (entry.size() > path.size() && !core::str::iends_with(entry, ".meta")) {
                            names.push_back(entry.substr(path.size() + 1));
                        }
                    }
                    std::ranges::sort(names);
                    outcome.result.set("files", string_array(names));
                }
                if (link && reason.empty()) {
                    outcome.result.set("reason", "Undo can restore this link only if the drive can move links safely.");
                }
                outcome.inverse.reset();
                outcome.replay.reset();
                outcome.skipRecording = true;
                return outcome;
            }
            if (!invocation.takingBack) {
                const std::set<std::string> names(listing.files.begin(), listing.files.end());
                CONJURE_TRY_ASSIGN(const auto foundUses, resolving::inspect(context, uses.removed, names));
                outcome.result.set("brokenReferences", resolving::broken_users(foundUses, uses.references));
            }
            if (previous == nullptr && !uses.used.empty() && !bool_or(invocation.args, "force", false)) {
                invocation.errorDetails = outcome.result;
                return invalid_args(std::format("Files in '{}' are in use. Check the references before force.", path));
            }
            if (previous == nullptr && reason.empty()) {
                const auto ready = store.prepare_folder();
                if (!ready.has_value()) {
                    reason = ready.get_error().message();
                    outcome.result.set("permanent", true);
                    outcome.result.set("reason", reason);
                } else {
                    auto &saved = *outcome.inverse->fileEdit->tree;
                    saved.slot = store.reserve(undo_payload_use::UNDO, path);
                    outcome.inverse->payloads.push_back(saved.slot);
                }
            }
            if (!reason.empty()) {
                if (!invocation.allowUnrecorded) {
                    invocation.errorDetails = outcome.result;
                    return core::make_error(
                      protocol_error_code::UNDO_TOO_LARGE,
                      std::format("Deleting '{}' would be permanent. {} Confirm with allowUnrecorded.", path, reason)
                    );
                }
                const auto discarded = database->discard_folder(tree->records);
                if (!discarded.has_value()) {
                    return failure(discarded.get_error());
                }
                if (!discarded.value().empty()) {
                    outcome.result.set("warning", discarded.value());
                    CONJURE_LOG_WARN(LOG_EDITOR, "{}", discarded.value());
                }
                invocation.unrecordedReason = reason;
                mark_unrecorded(invocation, outcome);
            } else {
                const auto moved = database->move_folder(tree->records, false, [&]() {
                    return store.move_folder(*tree->slot, file, tree->bytes, false);
                });
                if (!moved.has_value()) {
                    return failure(moved.get_error());
                }
            }
            if (context.assets() != nullptr) {
                for (const auto &id : uses.removed) {
                    context.assets_of_scene().give_up(id);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (auto *scripts = context.scripting(); scripts != nullptr && scripts->give_up.is_bound()) {
                        scripts->give_up(id);
                    }
#endif
                    context.assets()->cancel_load(id);
                }
            }
            context.note_asset_folders_changed();
            if (!uses.startup.empty()) {
                warn_deleted_startup(context, uses.startup);
            }
            return outcome;
        }

        core::result<command_outcome> asset_reimport(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "asset"));
            CONJURE_TRY_ASSIGN(const assets::asset_id requested, resolve_asset(*database, reference));
            const auto path = database->asset_path_of(requested);
            if (invocation.args.contains("importer")) {
                CONJURE_TRY(require_writable(context, path.value_or("")));
            }
            // Before the importer is switched: a reimport that cannot read its source changes nothing.
            CONJURE_TRY(require_source_file(*database, requested));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, retry_import_source(*database, requested, false));
            command_outcome outcome = {};
            outcome.skipRecording = !needs_asset_history(invocation);
            CONJURE_TRY(import_existing(context, *database, id, invocation.args, outcome));
            const std::optional<assets::asset_record> record = database->find(id);
            outcome.skipRecording = !outcome.inverse.has_value();
            outcome.label = std::format("Reimport '{}'", path.has_value() ? std::string_view(*path) : reference);
            outcome.result = record.has_value() ? describe_record(*database, *record) : core::json::document::object();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (record.has_value() && path.has_value()) {
                update_model_prefab(invocation, *database, *record, *path, false, outcome);
            }
#endif
            return outcome;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The user saw a particular cooked part. Never substitute a part of a later export with the same name.
        [[nodiscard]] core::result<renderer::material_desc> copy_model_material(
          const assets::asset_database &database,
          const core::json::value &copy,
          std::string_view destination
        ) {
            const auto id = core::uuid::parse(copy["uuid"].as_string());
            const auto parent = core::uuid::parse(copy["parent"].as_string());
            const auto model = copy["model"].as_string();
            if (!id || !parent || model.empty() || copy["payload"].as_string().empty() ||
              core::vfs::path_utils::parent(model) != core::vfs::path_utils::parent(destination)) {
                return invalid_args("args.copyFrom: specify a model, parent, part, and payload beside the new file");
            }
            const auto part = database.find(*id);
            const auto owner = database.find(*parent);
            const auto *cache = database.cache();
            if (!part || !owner || !part->is_sub_asset() || part->parentId != *parent ||
              part->type != assets::asset_type_traits<renderer::material_asset>::id() || owner->is_sub_asset() ||
              owner->importerId != renderer::GLTF_IMPORTER_ID || database.asset_path_of(*parent) != model ||
              owner->status != assets::asset_record_status::OK || part->status != assets::asset_record_status::OK ||
              database.is_import_deferred(*parent) || cache == nullptr) {
                return invalid_args("The model or its material is unavailable. Choose the material again.");
            }
            const auto file = database.file_path_of(*parent);
            const auto meta = database.read_meta(*parent);
            const auto *entry = meta.has_value() ? meta->find_sub_asset(part->subPath) : nullptr;
            if (!file || !entry || entry->id != *id || meta->id != *parent || meta->importerId != owner->importerId) {
                return invalid_args("The model's metadata changed. Reimport it before making a copy.");
            }
            const auto stat = database.mounts()[owner->mountIndex].fileSystem->stat(*file);
            if (!stat.has_value() || stat->size != owner->sourceSize ||
              static_cast<i64>(stat->writeTimeNanoseconds) != owner->sourceWriteTime) {
                return invalid_args("The model file changed. Reimport it before making a copy.");
            }
            const auto blob = cache->read(*id);
            if (!blob.has_value() || blob->header.id != *id || blob->header.type != part->type ||
              blob->header.payloadHash != part->payloadHash ||
              copy["payload"].as_string() != std::to_string(part->payloadHash)) {
                return invalid_args("The material has changed or is unavailable. Choose it again.");
            }
            CONJURE_TRY_ASSIGN(const auto material, renderer::material_asset::parse_blob(blob->payload));
            return material.desc();
        }
#endif

        core::json::document base_color_names() {
            return core::json::array({"baseColor", "baseColourFactor"});
        }

        core::result<command_outcome> asset_create_material(command_invocation &invocation) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(std::string path, checked_asset_path(pathText));
            if (!core::str::iends_with(path, ".cmat")) {
                path += ".cmat";
            }
            CONJURE_TRY(prepare_asset_write(context, path, asset_write_target::NEW_SOURCE));
            renderer::material_desc desc = {};
            if (invocation.args.contains("baseColor") && invocation.args.contains("baseColourFactor")) {
                return invalid_args("Supply either baseColor or baseColourFactor.");
            }
            const std::string_view colourName =
              invocation.args.contains("baseColourFactor") ? "baseColourFactor" : "baseColor";
            if (invocation.args.contains(colourName)) {
                const core::json::value colour = invocation.args[colourName];
                if (!colour.is_array() || (colour.size() != 3 && colour.size() != 4)) {
                    return invalid_args(std::format("args.{}: expected [r, g, b] or [r, g, b, a]", colourName));
                }
                // as_f32 answers its fallback for a number outside the f32 range: a NaN fallback refuses it
                // instead of storing 0.
                math::vec4 factor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                for (usize index = 0; index < colour.size(); ++index) {
                    const f32 component = colour[index].as_f32(std::numeric_limits<f32>::quiet_NaN());
                    if (!std::isfinite(component)) {
                        return invalid_args(std::format(
                          "args.{}: expected finite numbers within the f32 range", colourName
                        ));
                    }
                    factor[static_cast<glm::length_t>(index)] = component;
                }
                desc.baseColourFactor = factor;
            }
            // New paint starts non-metallic. Keep the glTF defaults for imported and handwritten materials.
            CONJURE_TRY_ASSIGN(desc.metallicFactor, f32_or(invocation.args, "metallic", 0.0f));
            CONJURE_TRY_ASSIGN(desc.roughnessFactor, f32_or(invocation.args, "roughness", 0.5f));
            if (invocation.args.contains("emissive")) {
                CONJURE_TRY_ASSIGN(desc.emissiveFactor, read_vec3(invocation.args["emissive"], "args.emissive"));
            }
            const core::json::value textures = invocation.args["textures"];
            if (textures.is_object()) {
                const std::array<std::pair<std::string_view, renderer::material_texture>, 5> slots = {
                    std::pair{"albedo", renderer::material_texture::BASE_COLOUR},
                    std::pair{"metallicRoughness", renderer::material_texture::METALLIC_ROUGHNESS},
                    std::pair{"normal", renderer::material_texture::NORMAL},
                    std::pair{"occlusion", renderer::material_texture::OCCLUSION},
                    std::pair{"emissive", renderer::material_texture::EMISSIVE},
                };
                for (const auto &[key, slot] : slots) {
                    if (!textures.contains(key)) {
                        continue;
                    }
                    CONJURE_TRY_ASSIGN(
                      const assets::asset_id texture,
                      resolve_asset(*database, textures[key].as_string())
                    );
                    desc.textures[static_cast<usize>(slot)] = assets::asset_ref<renderer::texture_asset>(texture);
                }
            }
            if (invocation.args.contains("copyFrom")) {
                if (invocation.args.size() != 2) {
                    return invalid_args("Give path and copyFrom alone when copying a material.");
                }
                CONJURE_TRY_ASSIGN(desc, copy_model_material(*database, invocation.args["copyFrom"], path));
            }
            const renderer::material_asset material(desc, std::string(core::vfs::path_utils::stem(path)));
            const std::string text = material.to_json();
            core::result<assets::asset_id> created = database->create_asset(
              path,
              renderer::MATERIAL_IMPORTER_ID,
              std::span<const std::byte>(reinterpret_cast<const std::byte *>(text.data()), text.size())
            );
            if (!created.has_value()) {
                return wrap(created.get_error());
            }
            const assets::asset_id id = created.value();
            note_asset_write(context, path, std::as_bytes(std::span(text)));
            CONJURE_TRY(import_now(context, *database, id));
            command_outcome outcome = {};
            outcome.skipRecording = !needs_asset_history(invocation);
            if (!outcome.skipRecording) {
                CONJURE_TRY_ASSIGN(command_inverse restore, restore_inverse_for(context, *database, id));
                outcome.inverse = command_inverse{"asset.delete", core::json::object({{"asset", id.to_string()}})};
                guard_file(context, outcome, id, path, stamp(std::as_bytes(std::span(text))), {});
                outcome.replay = command_request{std::move(restore.name), std::move(restore.args)};
            }
            context.events().emit(
              editor_event::ASSET_IMPORTED,
              core::json::object({{"uuid", id.to_string()}, {"path", path}})
            );
            outcome.label = std::format("Create material '{}'", path);
            outcome.result = core::json::object({
              {"uuid", id.to_string()}, {"path", path}, {"baseColorNames", base_color_names()},
            });
            return outcome;
#else
            (void) invocation;
            return not_available("asset.create_material needs the renderer, which this build lacks");
#endif
        }

        /// <summary>
        /// The RFC 6901 pointer of a property path in a JSON asset (code sweep F507, D11): the path is written as
        /// component paths are (reflection_path::parse: dotted names, "[i]" for an array element), each name a member
        /// and each index an element. Names hold identifier characters only, so none needs the pointer's '~' escapes.
        /// INVALID_ARGS for a malformed path.
        /// </summary>
        [[nodiscard]] core::result<std::string> json_pointer_of(std::string_view pathText) {
            core::result<reflection_path> parsed = reflection_path::parse(pathText);
            if (!parsed.has_value()) {
                return invalid_args(std::format("args.path: {}", parsed.get_error().message()));
            }
            std::string pointer = "";
            for (const path_segment &segment : parsed.value().segments()) {
                pointer += '/';
                pointer += segment.name;
                if (segment.index.has_value()) {
                    pointer += std::format("/{}", *segment.index);
                }
            }
            return pointer;
        }

        /// <summary>
        /// Moves large contents of the asset.restore 'inverse' from its args to an undo file. A copy, unlike everywhere
        /// else: asset.set changes the file where it is, and its redo sets the value anew. Without an undo file they
        /// stay in the args, with a WARN, or are too large for that (admit_in_memory). 'contents' is their number.
        /// </summary>
        [[nodiscard]] core::result<void> copy_contents_to_disk(
          command_invocation &invocation,
          command_inverse &inverse,
          std::string_view label,
          u64 contents
        ) {
            undo_payload_store &store = invocation.context.undo_payloads();
            const core::json::value args = inverse.args.root();
            const std::string_view encoded = args["contentBase64"].as_string();
            if (!store.available() || encoded.size() / 4 * 3 <= undo_payload_store::INLINE_LIMIT) {
                return core::result<void>::success();
            }
            CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, base64_decode(encoded));
            std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::COPY, args["path"].as_string());
            const core::result<void> stored = store.store(*payload, bytes);
            if (!stored.has_value()) {
                CONJURE_TRY(admit_in_memory(invocation, bytes.size(), label, stored.get_error()));
                if (keeps_undo_record(invocation)) {
                    warn_kept_in_memory(args["path"].as_string(), stored.get_error());
                }
                return core::result<void>::success();
            }
            payload->set_contents(contents);
            inverse.args.set("contentFile", payload->name());
            (void) inverse.args.erase("contentBase64");
            inverse.payloads.push_back(std::move(payload));
            return core::result<void>::success();
        }

        core::result<command_outcome> asset_set(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "asset"));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            const core::json::value value = invocation.args["value"];
            if (!value.is_valid()) {
                return invalid_args("args.value: a value is required");
            }
            CONJURE_TRY_ASSIGN(std::string pointer, json_pointer_of(pathText));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, resolve_asset(*database, reference));
            CONJURE_TRY(require_writable(context, database->asset_path_of(id).value_or("")));
            const std::optional<std::string> filePath = database->file_path_of(id);
            if (!filePath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the asset has no source file");
            }
            const bool guarded = invocation.args.contains("materialEdit");
            if (guarded) {
                CONJURE_TRY(check_material_target(*database, id, *filePath, invocation.args));
            }
            core::result<std::string> text = database->vfs().read_text_file(*filePath);
            if (!text.has_value()) {
                return read_failure(*filePath, text.get_error());
            }
            core::result<core::json::document> parsed = core::json::document::parse(text.value());
            if (!parsed.has_value()) {
                return invalid_args(std::format(
                  "'{}' is not a JSON asset; asset.set edits JSON assets only",
                  *filePath
                ));
            }
            bool material = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const auto record = database->find(id);
            material = record && !record->is_sub_asset() && record->importerId == renderer::MATERIAL_IMPORTER_ID;
            // Never redirect an existing member of the JSON file. Only the root factor and its channels
            // have an alias. Preserve the requested spelling in the reply, history, and diagnostics.
            if (material && !parsed->root().contains("baseColor") &&
                (pathText == "baseColor" || pathText.starts_with("baseColor["))) {
                pointer.replace(0, std::string_view("/baseColor").size(), "/baseColourFactor");
            }
#endif
            const core::json::value previousValue = parsed.value().at_pointer(pointer);
            if (!guarded && !previousValue.is_valid()) {
                return core::make_error(
                  protocol_error_code::PATH_NOT_FOUND,
                  std::format("path '{}' does not exist in the asset", pathText)
                );
            }
            const core::json::document previous = core::json::document::from_value(previousValue);
            command_outcome outcome = {};
            outcome.skipRecording = !needs_asset_history(invocation);
            outcome.label = std::format("Set {} on asset", pathText);
            CONJURE_TRY(reserve_undo_of_file(invocation, database->vfs(), *filePath, outcome.label));
            if (!guarded && keeps_undo_record(invocation)) {
                // The undo puts the file back byte for byte. Re-serialising would change its formatting.
                CONJURE_TRY_ASSIGN(outcome.inverse, restore_inverse_for(context, *database, id));
            }
            std::string updated = {};
            if (guarded) {
                CONJURE_TRY_ASSIGN(updated, edit_material(*database, parsed->root(), *text, invocation.args));
            } else if (!parsed.value().set_pointer(pointer, value)) {
                return core::make_error(
                  protocol_error_code::PATH_NOT_FOUND,
                  std::format("path '{}' cannot be set in the asset", pathText)
                );
            }
            // A value the asset's importer refuses is found only by the import after the write: the source and its
            // .meta then get these bytes back and the asset is cooked from them again (D4).
            CONJURE_TRY_ASSIGN(const source_backup backup, back_up_source(context, *database, *filePath));
            if (guarded) {
                if (!backup.content || !backup.meta ||
                  !std::ranges::equal(*backup.content, std::as_bytes(std::span(*text)))) {
                    return invalid_args("The material changed before it could be saved");
                }
                if (keeps_undo_record(invocation)) {
                    const auto path = invocation.args["materialEdit"]["path"].as_string();
                    outcome.inverse = restore_request_of(backup, path, {});
                }
            } else {
                updated = parsed.value().to_string(true);
                if (core::str::iends_with(*filePath, ".prefab.json")) {
                    if (!backup.content || !std::ranges::equal(*backup.content, std::as_bytes(std::span(*text)))) {
                        return invalid_args("The prefab changed before it could be saved");
                    }
                    CONJURE_TRY(model_base::record_edit(context, id, *text, updated));
                }
            }
            if (outcome.inverse.has_value()) {
                CONJURE_TRY(copy_contents_to_disk(invocation, *outcome.inverse, outcome.label, backup.contents));
            }
            // The copy for undo is no use while the file still has the same contents.
            const auto drop_copy = [&outcome]() {
                if (outcome.inverse.has_value()) {
                    for (const std::shared_ptr<undo_payload> &copy : outcome.inverse->payloads) {
                        copy->discard();
                    }
                }
            };
            // A large undo copy can take time. Check both files again before replacing either version.
            const auto still_ours = [&](std::string_view expected) {
                const auto bytes = database->vfs().read_file(*filePath);
                const auto meta = database->vfs().read_file(assets::meta_path_of(*filePath));
                return bytes.has_value() && std::ranges::equal(*bytes, std::as_bytes(std::span(expected))) &&
                  meta.has_value() && *meta == *backup.meta;
            };
            if (guarded && (!still_ours(*text) ||
              !check_material_target(*database, id, *filePath, invocation.args).has_value())) {
                drop_copy();
                return invalid_args("The material changed before it could be saved");
            }
            const auto written = database->vfs().write_file_atomic(*filePath, std::as_bytes(std::span(updated)));
            if (!written.has_value()) {
                drop_copy();
                return io_error(std::format("cannot write '{}': {}", *filePath, written.get_error().message()));
            }
            context.undo_payloads().note_placed(
              database->vfs(), *filePath, stamp(std::as_bytes(std::span(updated))).contents
            );
            const core::result<void> imported = import_now(context, *database, id);
            if (!imported.has_value()) {
                if (guarded && !still_ours(updated)) {
                    return with_note(imported.get_error(), std::format(
                      "'{}' or its sidecar changed again. Left both files alone.", *filePath
                    ));
                }
                bool putBack = false;
                core::error failure = roll_back_source(context, *database, backup, imported.get_error(), &putBack);
                if (putBack) {
                    drop_copy();
                }
                return failure;
            }
            refresh_imported_asset(context, id);
            outcome.result = core::json::object({{"uuid", id.to_string()}, {"path", pathText}, {"previous", previous}});
            if (material) {
                outcome.result.set("baseColorNames", base_color_names());
            }
            if (needs_asset_history(invocation) && !keeps_undo_record(invocation)) {
                mark_unrecorded(invocation, outcome);
            }
            if (outcome.inverse.has_value()) {
                guard_asset_write(
                  context,
                  *outcome.inverse,
                  database->find_by_file_path(*filePath).value_or(id),
                  outcome.inverse->args.root()["path"].as_string(),
                  updated,
                  text.value()
                );
                auto &edit = *outcome.inverse->fileEdit;
                edit.sourceOnly = true;
                if (backup.content.has_value()) {
                    // read_text_file strips a UTF-8 BOM. Undo restores the original bytes, including that marker.
                    edit.previous = stamp(*backup.content);
                    edit.previous->contents = backup.contents;
                }
            }
            return outcome;
        }

        /// <summary>
        /// Keep the current id for every live sub-path, including replacements from an external edit.
        /// Both tables come from parse_asset_meta, sorted by sub-path. Keep the original bytes if possible.
        /// </summary>
        [[nodiscard]] bool keep_sub_assets(assets::asset_meta &snapshot, const assets::asset_meta &current) {
            const auto byPath = [](const assets::sub_asset_entry &a, const assets::sub_asset_entry &b) {
                return a.subPath < b.subPath;
            };
            const auto &saved = snapshot.subAssets;
            const auto &live = current.subAssets;
            if (live.empty() || live == saved) {
                return false;
            }
            std::unordered_set<assets::asset_id> liveIds = {};
            liveIds.reserve(live.size());
            for (const auto &entry : live) {
                liveIds.insert(entry.id);
            }
            // A checkout can move a mesh to another slot. Restoring its old path as well would
            // make two meshes write to the same cooked asset on the next export.
            auto merged = live;
            for (const auto &entry : saved) {
                if (!liveIds.contains(entry.id) && !std::binary_search(live.begin(), live.end(), entry, byPath)) {
                    merged.push_back(entry);
                }
            }
            std::sort(merged.begin(), merged.end(), byPath);
            if (merged == saved) {
                return false;
            }
            snapshot.subAssets = std::move(merged);
            return true;
        }

        /// <summary>
        /// Recooks the current source with the supplied metadata. Neither success nor rollback writes the source.
        /// </summary>
        [[nodiscard]] core::result<command_outcome> restore_import_settings(
          const command_invocation &invocation,
          assets::asset_database &database,
          const std::string &assetPath,
          const std::string &filePath,
          std::span<const std::byte> meta,
          bool &unchanged
        ) {
            editor_context &context = invocation.context;
            const auto id = database.find_by_path(assetPath);
            if (!id.has_value()) {
                return path_not_found(std::format("no registered source at '{}'", assetPath));
            }
            if (database.find_by_file_path(filePath) != id) {
                return invalid_args("asset.restore requires the primary asset's path for a metadata restore");
            }
            CONJURE_TRY(require_source_file(database, *id));
            auto parsed = parse_metadata(meta);
            if (!parsed.has_value() || parsed.value().id != *id) {
                return invalid_args("args.metaBase64: expected valid metadata with the source's uuid");
            }
            const std::string metaPath = assets::meta_path_of(filePath);
            core::vfs::file_system &files = database.vfs();
            const auto previous = files.read_file(metaPath);
            if (!previous.has_value()) {
                return read_failure(metaPath, previous.get_error());
            }
            const auto current = parse_metadata(previous.value());
            if (!current.has_value() || current.value().id != *id) {
                return invalid_args(std::format("invalid metadata for '{}'", assetPath));
            }
            std::string merged = {};
            if (keep_sub_assets(parsed.value(), current.value())) {
                merged = assets::serialize_asset_meta(parsed.value());
                meta = std::as_bytes(std::span(merged));
            }
            // The watcher may have seen the deletion but not the return. Import skips a missing record.
            const auto present = database.mark_source_present(*id);
            if (!present.has_value()) {
                return wrap(present.get_error());
            }
            if (parsed.value().importerId.empty()) {
                const auto restored = restore_unassigned(database, parsed.value(), metaPath, meta);
                if (!restored.has_value()) {
                    const auto now = files.read_file(metaPath);
                    if (now.has_value() && now.value() == previous.value()) {
                        return core::error(restored.get_error());
                    }
                    return roll_back_metadata(
                      context, database, *id, metaPath, previous.value(), restored.get_error(), &unchanged
                    );
                }
            } else {
                const auto written = files.write_file_atomic(metaPath, meta);
                if (!written.has_value()) {
                    return io_error(std::format("cannot write '{}': {}", metaPath, written.get_error().message()));
                }
                const auto imported = import_now(context, database, *id);
                if (!imported.has_value()) {
                    return roll_back_metadata(
                      context, database, *id, metaPath, previous.value(), imported.get_error(), &unchanged
                    );
                }
                refresh_imported_asset(context, *id);
            }
            command_outcome outcome = {};
            outcome.label = std::format("Restore metadata for '{}'", assetPath);
            outcome.result = core::json::object({{"uuid", id->to_string()}, {"path", assetPath}});
            outcome.skipRecording = !needs_asset_history(invocation);
            if (!outcome.skipRecording) {
                outcome.inverse = restore_metadata(assetPath, previous.value());
                record_settings_edit(*outcome.inverse, *id, assetPath, current.value(), settings_of(parsed.value()));
            }
            context.events().emit(editor_event::ASSET_IMPORTED, outcome.result);
            return outcome;
        }

        /// <summary>
        /// The undo files the args of an asset.restore name: where the file comes from, and where the one it replaces
        /// goes. 'unchanged' tells after a failure whether another try can find the file.
        /// </summary>
        struct restore_undo_files {
            std::shared_ptr<undo_payload> source = {};      // args.contentFile
            std::shared_ptr<undo_payload> keep = {};        // args.keepFile
        };

        [[nodiscard]] core::result<restore_undo_files> restore_undo_files_of(
          const command_invocation &invocation,
          bool &unchanged
        ) {
            const core::json::value args = invocation.args;
            restore_undo_files files = {};
            if (args.contains("contentBase64") && args.contains("contentFile")) {
                return invalid_args("args: give contentBase64 or contentFile, not both");
            }
            if (!invocation.takingBack &&
              (args.contains("contentFile") || args.contains("keepFile") || args.contains("replaces"))) {
                return invalid_args("only history may name undo files");
            }
            if (args.contains("contentFile")) {
                CONJURE_TRY_ASSIGN(
                  files.source, undo_file(invocation.context, args["contentFile"].as_string(), args["path"].as_string())
                );
                CONJURE_TRY(check_undo_file(invocation.context, *files.source, unchanged));
                unchanged = true;       // until the file is moved, which takes the only copy out of the step
            }
            if (args.contains("keepFile")) {
                CONJURE_TRY_ASSIGN(
                  files.keep, undo_file(invocation.context, args["keepFile"].as_string(), args["path"].as_string())
                );
            }
            return files;
        }

        /// <summary>
        /// The end of an asset.restore that is an undo or a redo: the replaced file goes into the undo file the step
        /// has for it, where the other direction finds it again. One only a redo needs is let go with a WARN when it
        /// cannot be kept; one an undo needs is an error. In a batch ('outOutcome') a later child may still fail: the
        /// inverse then takes both files back.
        /// </summary>
        [[nodiscard]] core::result<void> keep_for_history(
          command_invocation &invocation,
          assets::asset_database &database,
          const assets::asset_id &id,
          std::string_view assetPath,
          const restore_undo_files &undoFiles,
          std::span<const std::byte> placed,
          source_backup &backup,
          command_outcome *outOutcome
        ) {
            editor_context &context = invocation.context;
            core::vfs::file_system &files = database.vfs();
            std::shared_ptr<undo_payload> replaced = {};
            if (undoFiles.keep != nullptr && backup.has_file()) {
                const core::result<void> kept = backup.aside.empty() ?
                  context.undo_payloads().store(*undoFiles.keep, *backup.content) :
                  keep_aside(context, files, backup, *undoFiles.keep);
                if (kept.has_value()) {
                    if (backup.content.has_value()) {
                        undoFiles.keep->set_contents(backup.contents);
                    }
                    replaced = undoFiles.keep;
                } else if (undoFiles.keep->use() == undo_payload_use::REDO) {
                    if (!undoFiles.keep->holds_contents()) {
                        CONJURE_LOG_WARN(
                          LOG_EDITOR, "'{}' cannot be redone: {}.", assetPath, kept.get_error().message()
                        );
                    }
                } else {
                    return kept;
                }
            }
            if (outOutcome == nullptr) {
                drop_aside(files, backup);
                return core::result<void>::success();
            }
            if (replaced == nullptr) {
                CONJURE_TRY_ASSIGN(replaced, keep_replaced(invocation, files, backup, assetPath));
            }
            if (backup.has_file()) {
                outOutcome->inverse = restore_request_of(backup, assetPath, replaced);
                keep_in(*outOutcome->inverse, undoFiles.source);
                if (undoFiles.source == nullptr) {
                    outOutcome->inverse->args.set("replaces", true);
                }
            } else {
                outOutcome->inverse = removal_of(backup, id, undoFiles.source);
            }
            if (undoFiles.source == nullptr) {
                guard_file(context, *outOutcome, id, assetPath, stamp(placed), backup);
            }
            return core::result<void>::success();
        }

        [[nodiscard]] core::result<command_outcome> restore_files(
          command_invocation &invocation,
          bool &unchanged,
          const model_prefab_write *generated = nullptr
        ) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(std::string assetPath, checked_asset_path(pathText));
            CONJURE_TRY(prepare_asset_write(context, assetPath));
            CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(*database, assetPath));
            if (invocation.args.contains("missingBase64")) {
                const auto id = core::uuid::parse(string_or(invocation.args, "missingUuid", ""));
                if (!invocation.takingBack || !id.has_value() || invocation.args.contains("contentBase64") ||
                  invocation.args.contains("metaBase64")) {
                    return invalid_args("only history can restore a missing asset record");
                }
                CONJURE_TRY_ASSIGN(const auto bytes, base64_decode(string_or(invocation.args, "missingBase64", "")));
                const auto restored = database->restore_missing_asset(*id, assetPath, bytes);
                if (!restored.has_value()) {
                    invocation.errorDetails.set("unchanged", true);
                    return wrap(restored.get_error());
                }
                command_outcome outcome = {};
                outcome.label = std::format("Restore missing asset '{}'", assetPath);
                outcome.result = core::json::object({{"uuid", id->to_string()}, {"path", assetPath}});
                outcome.inverse = command_inverse{
                  "asset.delete", core::json::object({{"asset", id->to_string()}, {"force", true}})
                };
                return outcome;
            }
            const auto *history = invocation.files.edit;
            const bool rollBackNew = generated != nullptr ||
              (history != nullptr && (history->generated || model_pair(*history)));
            const bool deferImport = bool_or(invocation.args, "deferImport", false);
            if (deferImport && (!invocation.takingBack || !context.dispatcher().in_batch())) {
                return invalid_args("only a history batch may defer import");
            }
            // Both payloads are decoded before anything is written, so a malformed .meta changes no file.
            std::optional<std::vector<std::byte>> meta = std::nullopt;
            if (invocation.args.contains("metaBase64")) {
                CONJURE_TRY_ASSIGN(meta, base64_decode(string_or(invocation.args, "metaBase64", "")));
            }
            CONJURE_TRY_ASSIGN(const restore_undo_files undoFiles, restore_undo_files_of(invocation, unchanged));
            const std::shared_ptr<undo_payload> &source = undoFiles.source;
            if (!has_contents(invocation.args)) {
                if (!meta.has_value()) {
                    return invalid_args("asset.restore requires contentBase64 or metaBase64");
                }
                return restore_import_settings(invocation, *database, assetPath, filePath, *meta, unchanged);
            }
            std::vector<std::byte> content = {};       // stays empty for a file that comes from an undo file
            if (source == nullptr) {
                CONJURE_TRY_ASSIGN(const auto contentText, require_string(invocation.args, "contentBase64"));
                CONJURE_TRY_ASSIGN(content, base64_decode(contentText));
                // A step of history puts back what stood there. Any other writer, a model that renews its prefab
                // among them, asks first whether the file would lose the prefabs it names.
                if (!invocation.takingBack) {
                    const std::string_view text(reinterpret_cast<const char *>(content.data()), content.size());
                    CONJURE_TRY(keep_prefab_names(
                      database->vfs(), filePath, assetPath, text, "what would replace it"
                    ));
                }
            }
            // What the asset and its .meta hold now: should the .meta be refused once the asset was replaced, or the
            // import fail after both were written over a file that was there, they get these bytes back (D4, code
            // sweep F090; failed_restore).
            const std::string label = std::format("Restore '{}'", assetPath);
            if (generated == nullptr) {
                // A generated prefab is one step with its model, whose size the dispatcher measures as a whole.
                CONJURE_TRY(reserve_undo_of_file(invocation, database->vfs(), filePath, label));
            }
            const bool recorded = keeps_undo_record(invocation);
            if (rollBackNew) {
                CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, assetPath));
                if (blocked) {
                    return invalid_args("the destination or its sidecar is no longer a regular file or a free name");
                }
            }
            CONJURE_TRY_ASSIGN(
              source_backup backup, back_up_replaced(context, *database, filePath, invocation.takingBack)
            );
            if (generated != nullptr) {
                std::optional<std::vector<std::byte>> large = std::nullopt;
                if (backup.large) {
                    CONJURE_TRY_ASSIGN(large, current_contents(database->vfs(), filePath));
                }
                if (assetPath != generated->path || backup.meta != generated->previousMeta ||
                  (backup.large ? large : backup.content) != generated->previous) {
                    return invalid_args("the prefab or its sidecar changed during conversion");
                }
            }
            // A step that brings a file back knows what is in its place: nothing, or a file it keeps or can write anew.
            const bool mayReplace = undoFiles.keep != nullptr || bool_or(invocation.args, "replaces", false) ||
              (source != nullptr && source->use() == undo_payload_use::COPY);
            if ((source != nullptr || deferImport) && backup.has_file() && !mayReplace) {
                unchanged = true;
                return io_error(std::format("cannot put '{}' back: another file has its place", assetPath));
            }
            // A lost .meta can leave the former owner waiting at this path. Restore the saved uuid
            // beside it. A batch rollback must remove the new record, not mark that one missing too.
            bool registerBesideMissing = false;
            if (invocation.takingBack && backup.registered && !backup.has_file() &&
              !backup.meta.has_value() && meta.has_value()) {
                const auto prior = database->find_by_path(assetPath);
                if (prior.has_value() && database->status_of(*prior) == assets::asset_record_status::MISSING_SOURCE) {
                    const auto saved = parse_metadata(*meta);
                    registerBesideMissing = saved.has_value() && saved.value().id != *prior;
                    backup.registered = !registerBesideMissing;
                }
            }
            // An export or another checkout may have given a mesh a new id since this snapshot.
            // Only merge metadata for the same primary. Keep the exact saved bytes when nothing changed.
            if (meta.has_value() && backup.meta.has_value()) {
                auto saved = parse_metadata(*meta);
                const auto live = parse_metadata(*backup.meta);
                if (saved.has_value() && live.has_value() && saved.value().id == live.value().id &&
                  keep_sub_assets(saved.value(), live.value())) {
                    const std::string merged = assets::serialize_asset_meta(saved.value());
                    const auto bytes = std::as_bytes(std::span(merged));
                    meta->assign(bytes.begin(), bytes.end());
                }
            }
            const core::result<void> written = source != nullptr
              ? replace_source(context, database->vfs(), backup, *source)
              : replace_source(database->vfs(), backup, content);
            if (!written.has_value()) {
                unchanged = true;
                return refused_write(context, database->vfs(), filePath, backup, written.get_error());
            }
            unchanged = false;
            const file_stamp placed = stamp(content);
            if (source == nullptr) {
                // Before the import, which takes long: what another program writes meanwhile is not ours.
                context.undo_payloads().note_placed(database->vfs(), filePath, placed.contents);
            }
            if (meta.has_value()) {
                const core::result<void> metaWritten = database->vfs().write_file_atomic(
                  assets::meta_path_of(filePath),
                  *meta
                );
                if (!metaWritten.has_value()) {
                    return refused_meta(
                      context, database->vfs(), backup, source.get(), metaWritten.get_error(), unchanged
                    );
                }
            }
            if (deferImport) {
                // F090. Restore every selected file before cooking any of them. If a cook fails,
                // the files remain available even when the history step has to be dropped.
                const auto added = database->add_file(assetPath);
                if (!added.has_value()) {
                    const auto returned = return_undo_file(context, database->vfs(), filePath, source.get());
                    const auto rolledBack = returned.has_value() ? put_back_source(database->vfs(), backup) : returned;
                    if (!rolledBack.has_value()) {
                        return io_error(std::format(
                          "cannot undo registration of '{}': {}", assetPath, rolledBack.get_error().message()
                        ));
                    }
                    note_put_back(context, database->vfs(), backup);
                    unchanged = source == nullptr || source->stored();
                    return wrap(added.get_error());
                }
                command_outcome staged = {};
                staged.result = core::json::object({{"uuid", added.value().to_string()}, {"path", assetPath}});
                staged.inverse = removal_of(backup, added.value(), source);
                if (source == nullptr) {
                    guard_file(context, staged, added.value(), assetPath, placed, backup);
                }
                return staged;
            }
            const auto imported = register_and_import(context, *database, assetPath, registerBesideMissing);
            const auto failed = [&](const core::error &failure) {
                if (source != nullptr && (backup.has_file() || rollBackNew)) {
                    // What was there comes back, so the step can be tried again with the file it brought.
                    const auto returned = return_undo_file(context, database->vfs(), filePath, source.get());
                    if (!returned.has_value()) {
                        // Neither is lost: this one stays in the project, the other one beside it.
                        return with_note(failure, std::format(
                          "'{}' has the file undo brought back, which could not be returned: {}{}",
                          filePath,
                          returned.get_error().message(),
                          backup.aside_note()
                        ));
                    }
                    unchanged = source->stored();
                }
                return rollBackNew ? roll_back_source(context, *database, backup, failure) :
                  failed_restore(context, *database, backup, failure);
            };
            if (!imported.has_value()) {
                return failed(imported.get_error());
            }
            const assets::asset_id id = imported.value();
            command_outcome outcome = {};
            outcome.label = label;
            outcome.skipRecording = !needs_asset_history(invocation);
            if (invocation.takingBack) {
                const core::result<void> kept = keep_for_history(
                  invocation, *database, id, assetPath, undoFiles, content, backup, recorded ? &outcome : nullptr
                );
                if (!kept.has_value()) {
                    const core::error answer = failed(kept.get_error());
                    unchanged = source == nullptr || source->stored();
                    return answer;
                }
            } else if (recorded) {
                const core::result<void> kept = record_placed_file(
                  invocation, *database, id, assetPath, placed, backup, outcome
                );
                if (!kept.has_value()) {
                    return failed(kept.get_error());
                }
            }
            if (needs_asset_history(invocation) && !keeps_undo_record(invocation)) {
                drop_aside(database->vfs(), backup);
                mark_unrecorded(invocation, outcome);
            }
            context.events().emit(
              editor_event::ASSET_IMPORTED,
              core::json::object({{"uuid", id.to_string()}, {"path", assetPath}})
            );
            outcome.result = core::json::object({{"uuid", id.to_string()}, {"path", assetPath}});
            return outcome;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        /// <summary>
        /// Use the same atomic replacement, cook, history and notification path as a full restore.
        /// A failed generated file can be removed because the imported model is still available.
        /// </summary>
        [[nodiscard]] core::result<command_outcome> write_model_prefab(
          command_invocation &invocation,
          const model_prefab_write &write
        ) {
            const auto args = core::json::object({
              {"path", write.path},
              {"contentBase64", base64_encode(std::as_bytes(std::span(write.text)))},
              {"metaBase64", base64_encode(std::as_bytes(std::span(write.meta)))},
            });
            const auto root = args.root();
            command_invocation restore{invocation.context, root, invocation.clientId};
            restore.allowUnrecorded = invocation.allowUnrecorded;
            restore.unrecordedReason = invocation.unrecordedReason;
            bool unchanged = false;
            auto restored = restore_files(restore, unchanged, &write);
            if (!restored.has_value()) {
                // UNDO_TOO_LARGE tells a client to send its request again. Here the model's import goes on.
                const auto reason = restore.errorDetails.root()["reason"].as_string("");
                return reason.empty() ? core::error(restored.get_error()) : io_error(std::string(reason));
            }
            command_outcome saved = std::move(restored).value();
            if (saved.inverse.has_value()) {
                auto &edit = *saved.inverse->fileEdit;
                edit.generated = true;
                edit.written = prefab_stamp(write.text);
                if (write.previous.has_value()) {
                    const auto &bytes = *write.previous;
                    edit.previous = prefab_stamp({reinterpret_cast<const char *>(bytes.data()), bytes.size()});
                }
            }
            return saved;
        }

        /// <summary>
        /// One atomic command pair per model, including inside a drop or transaction. Check both files
        /// before the first child. Undo the prefab first and restore the model first when replaying.
        /// Without a record of one there is none of the other: half a step cannot be undone.
        /// </summary>
        void pair_model_prefab(command_outcome &model, command_outcome prefab) {
            model.skipRecording = false;
            if (model.unrecorded || prefab.unrecorded) {
                expire_undo_files(model);
                expire_undo_files(prefab);
                if (!model.unrecorded) {
                    model.unrecordedReason = std::move(prefab.unrecordedReason);
                }
                model.unrecorded = true;
                model.inverse.reset();
                model.replay.reset();
                return;
            }
            if (!model.inverse.has_value()) {
                model.inverse = std::move(prefab.inverse);
                model.replay = std::move(prefab.replay);
                return;
            }
            auto guard = std::move(model.inverse->fileEdit);
            guard->together.push_back(std::move(*prefab.inverse->fileEdit));
            // The batch names the undo files of both children, so it is the one that has to hold them.
            auto undoFiles = std::move(model.inverse->payloads);
            undoFiles.insert(undoFiles.end(), prefab.inverse->payloads.begin(), prefab.inverse->payloads.end());
            auto redoFiles = std::move(model.replay->payloads);
            redoFiles.insert(redoFiles.end(), prefab.replay->payloads.begin(), prefab.replay->payloads.end());
            const std::array undo = {std::move(*prefab.inverse), std::move(*model.inverse)};
            const std::array redo = {
              command_inverse{std::move(model.replay->name), std::move(model.replay->args)},
              command_inverse{std::move(prefab.replay->name), std::move(prefab.replay->args)}
            };
            model.inverse = command_inverse{"editor.batch", batch_args(undo, "Undo model import"), std::move(guard)};
            model.inverse->payloads = std::move(undoFiles);
            model.replay = command_request{"editor.batch", batch_args(redo, model.label)};
            model.replay->payloads = std::move(redoFiles);
        }

        void update_model_prefab(
          command_invocation &invocation,
          assets::asset_database &database,
          const assets::asset_record &record,
          std::string_view path,
          bool copied,
          command_outcome &outcome
        ) {
            if (invocation.takingBack || record.is_sub_asset() || record.importerId != renderer::GLTF_IMPORTER_ID ||
              record.status != assets::asset_record_status::OK ||
              (!core::str::iends_with(path, ".gltf") && !core::str::iends_with(path, ".glb"))) {
                return;
            }
            // A direct import has no background report reader. Show one line with all the reasons
            // for this model, even when there is no prefab to renew.
            const auto report = [&](std::string note = {}) {
                auto messages = database.last_import(record.id);
                if (!note.empty()) {
                    messages.warnings.push_back(std::move(note));
                }
                if (!messages.warnings.empty()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "Imported '{}'. {}", path, core::str::join(messages.warnings, " "));
                }
            };
            std::string sibling = model_prefab_path(path);
            if (!copied) {
                const auto existing = find_model_prefab(invocation.context, database, record.id);
                if (!existing.has_value()) {
                    report(std::format("Left its prefab alone. {}", existing.get_error().message()));
                    return;
                }
                if (existing.value().has_value()) {
                    const auto asset = database.asset_path_of(*existing.value());
                    if (!asset.has_value()) {
                        report("Its generated prefab has no path.");
                        return;
                    }
                    sibling = *asset;
                }
            }
            const auto warn = [&](const core::error &error) {
                outcome.result.set("prefabProblem", std::string_view(error.message()));
                report(std::format("Left '{}' alone. {}", sibling, error.message()));
            };
            const auto plan = prepare_model_prefab(
              invocation.context, database, record, path, sibling,
              copied ? model_prefab_action::COPY : model_prefab_action::RENEW
            );
            if (!plan.has_value()) {
                warn(plan.get_error());
                return;
            }
            if (!plan.value().has_value()) {
                // A sidecar remembers removed parts too. Only count a live second part of this source.
                const auto meta = database.read_meta(record.id);
                if (meta.has_value() && std::ranges::any_of(meta->subAssets, [&](const auto &part) {
                    if (!part.subPath.starts_with("mesh/") || !part.subPath.ends_with("/part/2")) {
                        return false;
                    }
                    const auto live = database.find(part.id);
                    return live && live->parentId == record.id && live->subPath == part.subPath;
                })) {
                    database.add_import_warning(
                      record.id, database.last_import(record.id).attempt,
                      "A mesh needs more than eight material slots. Using the whole mesh alone can show the wrong "
                      "material. Choose Create Prefab in Assets to use all its parts."
                    );
                }
                report();
                return;
            }
            // The older files that hold the prefab are written as files of today first, as they look with the
            // prefab of before. So the model's new version reaches them as it reaches the files of today, and they
            // do not keep the old look for good.
            filing::older_files older = {};
            filing::inside_step holders = {};
            const std::optional<assets::asset_id> renewed =
              plan.value()->previous.has_value() ? database.find_by_path(sibling) : std::nullopt;
            if (renewed.has_value()) {
                older = filing::older_files_around(invocation.context, database, *renewed);
            }
            if (!older.files.empty()) {
                auto converted = filing::convert_inside(
                  invocation, std::move(older.files), std::format("Renew '{}'", sibling)
                );
                if (!converted.has_value()) {
                    // The import itself went through: what the step would tell History is not about it.
                    (void) invocation.errorDetails.erase("unchanged");
                    warn(converted.get_error());
                    return;
                }
                holders = std::move(converted).value();
            }
            auto saved = write_model_prefab(invocation, *plan.value());
            if (!saved.has_value()) {
                filing::take_back_inside(invocation, holders);
                (void) invocation.errorDetails.erase("unchanged");
                warn(saved.get_error());
                return;
            }
            filing::keep_inside(holders, saved.value().inverse.has_value() ? &*saved.value().inverse : nullptr);
            if (renewed.has_value()) {
                filing::say_converted(std::format("Renewed '{}' from its model.", older.name), older);
            }
            const auto &write = *plan.value();
            if (write.conflicts != 0) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "'{}' kept applied changes to {} conflicting {}.",
                  write.path, write.conflicts, write.conflicts == 1 ? "property" : "properties"
                );
            }
            const auto summary = [](const model_part_names &parts) {
                auto names = core::str::join(parts.first, ", ");
                if (parts.count > parts.first.size()) {
                    names += std::format(" and {} more", parts.count - parts.first.size());
                }
                return names;
            };
            if (write.moved.count != 0) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "'{}' moved {} to surviving parents, keeping their positions.",
                  write.path, summary(write.moved)
                );
            }
            if (write.lost.count != 0) {
                report(std::format(
                  "'{}' could not match {} node(s) from the previous prefab ({}). Check their instance overrides.",
                  write.path, write.lost.count, summary(write.lost)
                ));
            } else {
                report();
            }
            pair_model_prefab(outcome, std::move(saved).value());
        }
#endif

        /// <summary>
        /// The members of a deleted group that can be restored. An undo file is empty when the asset was gone already
        /// as the deletion was redone, and somebody may have deleted or changed one since: that member is left out with
        /// a WARN, and the others come back. An error, with nothing done, when the undo folder cannot be reached.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> members_with_files(
          command_invocation &invocation,
          const core::json::value &deleted
        ) {
            core::json::document members = core::json::document::array();
            for (const core::json::value member : deleted) {
                const core::json::value args = member["args"];
                if (args.contains("contentFile")) {
                    const std::string_view path = args["path"].as_string();
                    const auto payload = undo_file(invocation.context, args["contentFile"].as_string(), path);
                    bool unchanged = false;
                    const core::result<void> usable = payload.has_value() ?
                      check_undo_file(invocation.context, *payload.value(), unchanged) :
                      core::result<void>(payload.get_error());
                    if (unchanged) {
                        invocation.errorDetails.set("unchanged", true);
                        return core::error(usable.get_error());
                    }
                    if (!usable.has_value()) {
                        CONJURE_LOG_WARN(
                          LOG_EDITOR, "Undo cannot restore '{}': {}.", path, usable.get_error().message()
                        );
                        continue;
                    }
                }
                members.push_back(member);
            }
            return members;
        }

        /// <summary>
        /// The shared guard checked every destination before dispatch. Run the restores as an atomic batch
        /// so a later refusal rolls earlier members back. Keep the backups for retry on an unchanged failure.
        /// </summary>
        [[nodiscard]] core::result<command_outcome> restore_deleted(command_invocation &invocation) {
            const auto deleted = invocation.args["deleted"];
            if (!invocation.takingBack || !deleted.is_array() || deleted.size() == 0) {
                return invalid_args("only history can restore a deleted group");
            }
            for (const auto member : deleted) {
                const auto args = member["args"];
                if (member["cmd"].as_string() != "asset.restore" || !args["path"].is_string() ||
                  args.contains("deleted") || (!args.contains("missingBase64") && !has_contents(args))) {
                    return invalid_args("expected a deleted asset");
                }
            }
            auto &context = invocation.context;
            CONJURE_TRY_ASSIGN(const core::json::document present, members_with_files(invocation, deleted));
            const auto members = present.root();
            if (members.size() == 0) {
                return io_error("the undo copies of the deleted assets are gone");
            }
            CONJURE_TRY_ASSIGN(auto *database, require_database(context));
            const auto restored = context.dispatcher().run_batch(
              members,
              "Restore deleted assets",
              true,
              invocation.clientId,
              invocation.errorDetails
            );
            if (!restored.has_value()) {
                bool unchanged = true;
                for (const auto member : members) {
                    if (member["args"]["recordOnly"].as_bool()) {
                        // What is at its path was never this member's.
                        const auto id = core::uuid::parse(member["args"]["missingUuid"].as_string());
                        unchanged = unchanged && !(id.has_value() && database->contains(*id));
                        continue;
                    }
                    const auto path = member["args"]["path"].as_string();
                    const auto owner = database->find_by_path(path);
                    const bool waiting = owner.has_value() &&
                      database->status_of(*owner) == assets::asset_record_status::MISSING_SOURCE &&
                      member["args"]["missingUuid"].as_string() != owner->to_string();
                    if ((owner.has_value() && !waiting) || !absent(context.filesystem(), path) ||
                      !absent(context.filesystem(), assets::meta_path_of(path))) {
                        unchanged = false;
                        break;
                    }
                }
                invocation.errorDetails.set("unchanged", unchanged);
                return core::error(restored.get_error());
            }
            std::optional<core::error> firstFailure = {};
            for (const auto member : members) {
                const auto args = member["args"];
                if (args.contains("missingBase64")) {
                    continue;
                }
                const std::string path(args["path"].as_string());
                const auto cooked = register_and_import(context, *database, path);
                if (cooked.has_value()) {
                    context.events().emit(
                      editor_event::ASSET_IMPORTED,
                      core::json::object({{"uuid", cooked.value().to_string()}, {"path", path}})
                    );
                } else if (!firstFailure.has_value()) {
                    firstFailure = cooked.get_error();
                }
            }
            if (firstFailure.has_value()) {
                return core::error(*firstFailure);
            }
            command_outcome outcome = {};
            outcome.label = "Restore deleted assets";
            outcome.result = core::json::object({{"count", members.size()}});
            outcome.skipRecording = true;
            return outcome;
        }

        core::result<command_outcome> asset_restore(command_invocation &invocation) {
            if (invocation.args.contains("deleted")) {
                return restore_deleted(invocation);
            }
            // Metadata preflight and failed atomic writes leave the file intact. After a write, only
            // rollback can confirm the previous settings. Full content restores have a different contract.
            bool unchanged = invocation.args.contains("metaBase64") && !has_contents(invocation.args);
            // A model's prefab took the older files that hold it along when it was renewed. Redo writes them
            // first and the prefab last, Undo the prefab first: at no moment an older file stands beside a newer
            // version of the prefab it holds.
            const asset_edit *edit = invocation.takingBack ? invocation.files.edit : nullptr;
            filing::history *holders = filing::held_files(edit);
            const bool holdersUndo =
              edit != nullptr && edit->holdersUndo.has_value() ? *edit->holdersUndo : invocation.files.undo;
            const auto stay_converted = [holders](const core::error &why) {
                // The prefab is the one of before. A converted file reads right beside it.
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "{}: the older files it converted stay converted. They look as before. {}",
                  holders->label,
                  why.message()
                );
            };
            if (holders != nullptr && !holdersUndo) {
                CONJURE_TRY(filing::replay(invocation, *holders, false));
            }
            auto restored = restore_files(invocation, unchanged);
            if (!restored.has_value() && holders != nullptr && !holdersUndo) {
                // The prefab could not be written after the older files were: they go back, so that none is left
                // converted behind a step that did not happen.
                const auto back = filing::replay(invocation, *holders, true);
                if (!back.has_value()) {
                    stay_converted(back.get_error());
                    (void) invocation.errorDetails.erase("unchanged");
                    unchanged = false;
                }
            }
            if (!restored.has_value() && unchanged) {
                invocation.errorDetails.set("unchanged", true);
            }
            if (restored.has_value() && holders != nullptr && holdersUndo) {
                const auto back = filing::replay(invocation, *holders, true);
                if (!back.has_value()) {
                    stay_converted(back.get_error());
                }
            }
            if (restored.has_value() && holders != nullptr && restored.value().inverse.has_value()) {
                // A step whose other half fails takes this half back through the record made here. It holds the
                // same older files, and runs them the other way: else they would be left behind the prefab they
                // were written for, as older files beside a newer prefab or the other way round.
                command_inverse &taken = *restored.value().inverse;
                if (taken.fileEdit == nullptr) {
                    taken.fileEdit = std::make_shared<asset_edit>();
                    taken.fileEdit->heldOnly = true;
                }
                taken.fileEdit->holders = edit->holders;
                taken.fileEdit->holdersUndo = !holdersUndo;
            }
            return restored;
        }
    }

    core::result<bool> model_path_blocked(editor_context &context, std::string_view path) {
        const auto parts = assets::split_asset_path(path);
        if (!parts.has_value() || parts->mount != "assets" || context.project() == nullptr) {
            return false;
        }
        const core::vfs::native_file_system files(context.project()->assets_directory(), true);
        const auto blocked = [&](std::string_view relative) -> core::result<bool> {
            const auto file = files.to_native(relative);
            if (!file.has_value()) {
                return cannot_verify(path);
            }
            const auto kind = core::vfs::native_kind_of(file.value());
            if (!kind.has_value()) {
                if (kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return false;
                }
                return cannot_verify(path);
            }
            return kind.value() != core::vfs::native_entry_kind::REGULAR_FILE;
        };
        CONJURE_TRY_ASSIGN(const bool source, blocked(parts->relativePath));
        if (source) {
            return true;
        }
        return blocked(assets::meta_path_of(parts->relativePath));
    }

    core::result<std::optional<file_history_step>> batch_history_member(
      editor_context &context,
      file_history_step files,
      usize index
    ) {
        if (files.edit != nullptr &&
          (files.edit->command == "ui.create" || files.edit->command == "ui.registry.edit")) {
            // UI writes record the optional document, registry and optional project in create
            // order. Undo visits the same members in reverse. An import callback can change a later
            // destination after the group's initial check, even when the restore uses inline bytes.
            const auto &others = files.edit->together;
            if (index > others.size()) {
                return internal("UI creation history has no file for this step");
            }
            const usize position = files.undo ? others.size() - index : index;
            const auto &member = position == 0 ? *files.edit : others[position - 1];
            file_check check = {};
            CONJURE_TRY_ASSIGN(const bool same, matches_edit(context, member, files.undo, check));
            if (!same || check.gone) {
                if (!member.native.empty()) {
                    const auto name = member.native.filename().u8string();
                    return io_error(std::format(
                      "{} changed outside Conjure. 'UI registry' was not saved.", std::string(name.begin(), name.end())
                    ));
                }
                const auto path = check.sidecar ? assets::meta_path_of(member.path) : member.path;
                return io_error(std::format("Kept '{}'. It changed during UI creation history.", path));
            }
            return std::optional<file_history_step>(file_history_step{&member, files.undo});
        }
        if (files.edit == nullptr || !model_pair(*files.edit)) {
            return std::optional<file_history_step>(file_history_step{});
        }
        const bool prefab = files.undo ? index == 0 : index == 1;
        const auto &member = prefab ? files.edit->together.front() : *files.edit;
        file_check check = {};
        CONJURE_TRY_ASSIGN(const bool same, matches_edit(context, member, files.undo, check));
        bool isRight = same;
        if (!same && files.undo && check.moved.empty()) {
            CONJURE_TRY_ASSIGN(isRight, is_place_free(context, member));
        }
        if (!isRight) {
            return io_error(std::format("Kept '{}'. It changed during the model history step.", member.path));
        }
        if (check.gone) {
            return std::optional<file_history_step>{};
        }
        return std::optional<file_history_step>(file_history_step{&member, files.undo});
    }

    std::optional<bool> history_step::model_files_unchanged(
      editor_context &context,
      const std::shared_ptr<asset_edit> &edit,
      bool undo
    ) const {
        if (!edit || (!model_pair(*edit) && !edit->generated)) {
            return std::nullopt;
        }
        const auto unchanged = [&](const asset_edit &member, bool wasGone, bool wasFree) {
            if (wasFree) {
                const auto isFree = is_place_free(context, member);
                return isFree.has_value() && isFree.value();
            }
            file_check check = {};
            const auto matches = matches_edit(context, member, undo, check);
            return matches.has_value() && matches.value() && check.gone == wasGone;
        };
        return edit->generated ? unchanged(*edit, false, false) :
          unchanged(*edit, modelGone, modelFree) && unchanged(edit->together.front(), prefabGone, prefabFree);
    }

    core::result<command_outcome> create_model_prefab(command_invocation &invocation, std::string path) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        auto &context = invocation.context;
        CONJURE_TRY_ASSIGN(auto *database, require_database(context));
        CONJURE_TRY_ASSIGN(const auto text, require_string(invocation.args, "asset"));
        CONJURE_TRY_ASSIGN(const auto id, resolve_asset(*database, text));
        // Clients already wait in the request queue, but a direct command can reach a listed, uncooked model.
        if (context.imports().needs_imports(id)) {
            return core::make_error(protocol_error_code::BUSY, "Import the model first, then create its prefab.");
        }
        const auto record = database->find(id);
        const auto source = database->asset_path_of(id);
        if (!record.has_value() || record->is_sub_asset() || !source.has_value() ||
          record->importerId != renderer::GLTF_IMPORTER_ID) {
            return invalid_args("args.asset must name an imported glTF model");
        }
        if (path.empty()) {
            path = model_prefab_path(*source);
        }
        CONJURE_TRY_ASSIGN(const auto plan, prepare_model_prefab(
          context, *database, *record, *source, std::move(path), model_prefab_action::CREATE
        ));
        if (!plan.has_value()) {
            return invalid_args("the requested prefab already exists");
        }
        CONJURE_TRY_ASSIGN(auto saved, write_model_prefab(invocation, *plan));
        saved.label = std::format("Create prefab '{}'", plan->path);
        return saved;
#else
        (void) invocation;
        (void) path;
        return not_available("model prefabs require the renderer");
#endif
    }

    void note_asset_write(editor_context &context, std::string_view path, std::span<const std::byte> written) {
        assets::asset_database *database = context.asset_database();
        if (database == nullptr) {
            return;
        }
        const core::result<std::string> filePath = file_path_for(*database, path);
        if (filePath.has_value()) {
            context.undo_payloads().note_placed(database->vfs(), filePath.value(), stamp(written).contents);
        }
    }

    void guard_asset_write(
      editor_context &context,
      command_inverse &inverse,
      const assets::asset_id &id,
      std::string_view path,
      std::string_view written,
      std::optional<std::string_view> previous,
      std::unique_ptr<prefab_history> prefab
    ) {
        auto &edit = append_file(inverse);
        edit.id = id;
        edit.path = path;
        edit.written = stamp(std::as_bytes(std::span(written)));
        edit.settings = current_settings(context, path);
        edit.prefab = std::move(prefab);
        if (previous.has_value()) {
            edit.previous = stamp(std::as_bytes(std::span(*previous)));
            edit.previousSettings = edit.settings;
            edit.registered = true;
        }
    }

    void guard_native_file(
      command_inverse &inverse,
      const std::filesystem::path &file,
      std::string_view written,
      std::optional<std::string_view> previous,
      bool removal,
      bool restoreProject
    ) {
        auto &edit = append_file(inverse);
        edit.restoreProject = restoreProject;
        edit.native = file;
        edit.path = shown_path(file);
        std::error_code error = {};
        edit.resolved = core::canonical_path(file, error);
        if (error) {
            edit.resolved = file.lexically_normal();
        }
        edit.written = stamp(std::as_bytes(std::span(written)));
        edit.removal = removal;
        if (previous.has_value()) {
            edit.previous = stamp(std::as_bytes(std::span(*previous)));
        }
    }

    bool restores_script_project(file_history_step files) {
        return files.edit == nullptr || files.edit->restoreProject;
    }

    void note_script_project_removal(const std::shared_ptr<asset_edit> &edit, bool removed) {
        if (edit && edit->command == "script.delete") {
            edit->restoreProject = removed;
        }
    }

    bool drop_held_files(command_inverse &inverse) {
        if (inverse.fileEdit == nullptr) {
            return false;
        }
        std::vector<std::shared_ptr<filing::history>> held = {};
        if (inverse.fileEdit->holders != nullptr) {
            held.push_back(std::exchange(inverse.fileEdit->holders, nullptr));
        }
        for (asset_edit &member : inverse.fileEdit->together) {
            if (member.holders != nullptr) {
                held.push_back(std::exchange(member.holders, nullptr));
            }
        }
        for (const std::shared_ptr<filing::history> &saved : held) {
            for (filing::file &entry : saved->files) {
                for (filing::contents *side : {&entry.before, &entry.after}) {
                    if (side->stored != nullptr) {
                        std::erase(inverse.payloads, side->stored);
                        side->stored->expire();
                        side->stored.reset();
                    }
                }
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{}: undo has no room for the {} older file(s) it converted, so Undo leaves them converted. Earlier "
              "undo steps on those files no longer work.",
              saved->label,
              saved->files.size()
            );
        }
        return !held.empty();
    }

    usize folder_memory(const std::shared_ptr<asset_edit> &edit) noexcept {
        if (edit && edit->resolution) {
            return sizeof(asset_edit) + edit->resolution->memory();
        }
        if (edit && edit->files) {
            return sizeof(asset_edit) + edit->files->memory();
        }
        if (edit && edit->duplication) {
            return sizeof(asset_edit) + edit->duplication->memory();
        }
        if (edit && edit->relocation) {
            return sizeof(asset_edit) + edit->relocation->memory();
        }
        // A Create in a scene whose text names its parts keeps the entries the prefab took from that text, and a
        // model's prefab the older files it took along.
        usize rows = edit && edit->prefab ? edit->prefab->rowsBytes : 0;
        if (edit) {
            rows += edit->holders ? edit->holders->memory() : 0;
            for (const asset_edit &member : edit->together) {
                rows += member.holders ? member.holders->memory() : 0;
            }
        }
        if (!edit || !edit->tree) {
            return rows == 0 ? 0 : sizeof(asset_edit) + rows;
        }
        return sizeof(asset_edit) + edit->path.size() + sizeof(kept_folder) + edit->tree->expected.size() +
          edit->tree->records.memory() + rows;
    }

    bool lacks_redo_files(const undo_entry &entry) {
        return std::ranges::any_of(entry.redo, [](const command_request &replay) {
            const auto isEmpty = [](const std::shared_ptr<undo_payload> &payload) {
                return payload->use() == undo_payload_use::REDO && !payload->holds_contents();
            };
            // A step that history left alone moves no file in either direction.
            return !was_left_alone(replay.fileEdit) && std::ranges::any_of(replay.payloads, isEmpty);
        });
    }

    void name_file_edit(const std::shared_ptr<asset_edit> &edit, std::string_view command) {
        if (edit) {
            edit->command = command;
        }
    }

    void expire_undo_files(const command_outcome &outcome) noexcept {
        const auto expire = [](const auto &request) {
            if (request.has_value()) {
                for (const std::shared_ptr<undo_payload> &payload : request->payloads) {
                    payload->expire();
                }
            }
        };
        expire(outcome.inverse);
        expire(outcome.replay);
    }

    std::string folder_delete_restriction(editor_context &context, std::string_view path) {
        if (path.find('#') != std::string_view::npos) {
            return "A folder with # in its name can't be deleted here. Rename it first.";
        }
        if (context.project() != nullptr) {
            auto assets = context.project()->assets_directory();
            if (!assets.has_filename() && assets.has_relative_path()) {
                assets = assets.parent_path();
            }
            const auto kind = core::vfs::native_kind_of(assets);
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::LINK) {
                return "The assets folder is a link.";
            }
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::DIRECTORY && assets.has_filename()) {
                const auto checked = check_folder_route(assets.parent_path(), assets.filename());
                if (!checked.has_value()) {
                    return std::string(checked.get_error().message());
                }
            }
        }
        return {};
    }

    bool was_left_alone(const std::shared_ptr<asset_edit> &edit) {
        return edit != nullptr && (edit->kept || edit->blockedRestore);
    }

    undo_entry take_blocked_restores(undo_entry &entry) {
        const auto isBlocked = [](const auto &request) {
            return request.fileEdit != nullptr && request.fileEdit->blockedRestore;
        };
        undo_entry blocked = {};
        const auto take = [&isBlocked](auto &from, auto &to) {
            for (auto &request : from) {
                if (isBlocked(request)) {
                    to.push_back(std::move(request));
                    request = {};
                }
            }
        };
        if (std::ranges::none_of(entry.undo, isBlocked)) {
            return blocked;
        }
        blocked.label = entry.label;
        blocked.clientId = entry.clientId;
        blocked.source = entry.source;
        blocked.independent = entry.independent;
        take(entry.undo, blocked.undo);
        take(entry.redo, blocked.redo);
        return blocked;
    }

    bool merge_file_edits(const command_request &first, command_request &next) {
        // Each of the two has undo files of its own. Merged, the step would keep the files of one and lose the other's.
        if (!first.payloads.empty() || !next.payloads.empty()) {
            return false;
        }
        const auto &a = first.fileEdit;
        const auto &b = next.fileEdit;
        if (!a || !b) {
            return !a && !b;
        }
        // A normalized replay (asset.restore) can represent several different original commands.
        // An intervening outside edit also breaks the chain, even for a drag that never changed keys.
        if (a->command != b->command || a->id != b->id || a->path != b->path || a->resolved != b->resolved ||
          a->settingsOnly != b->settingsOnly ||
          a->removal || b->removal || a->kept || a->prefab || b->prefab ||
          !a->together.empty() || !b->together.empty() ||
          b->previous != a->written || (!a->sourceOnly && a->settings != b->previousSettings) ||
          (a->command == "asset.set" &&
            (first.args.root().contains("materialEdit") || next.args.root().contains("materialEdit") ||
              first.args.root()["path"].as_string() != next.args.root()["path"].as_string()))) {
            return false;
        }
        a->written = std::move(b->written);
        a->settings = std::move(b->settings);
        next.fileEdit = a;
        return true;
    }

    namespace {
        [[nodiscard]] core::result<bool> prefab_at(
          core::vfs::file_system &files,
          const std::string &path,
          const assets::asset_id &id
        ) {
            const auto metaPath = assets::meta_path_of(path);
            const auto bytes = files.read_file(metaPath);
            if (!bytes.has_value()) {
                if (bytes.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return false;
                }
                return cannot_verify(metaPath);
            }
            const auto meta = parse_metadata(bytes.value());
            if (!meta.has_value() || meta.value().id != id || meta.value().importerId != scene::PREFAB_IMPORTER_ID) {
                return false;
            }
            const auto source = files.stat(path);
            if (!source.has_value() && source.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return cannot_verify(path);
            }
            return source.has_value() && source.value().isRegular;
        }

        /// <summary>
        /// Whether a step's undo 'args' name an undo file that is still there: the only copy of the file as it was
        /// before the step. Such an undo can be tried again, and nothing may drop it for having been left alone.
        /// </summary>
        [[nodiscard]] bool holds_undo_file(editor_context &context, const core::json::value &args) {
            const auto isHeld = [&context](const core::json::value &member) {
                const std::shared_ptr<undo_payload> payload =
                  context.undo_payloads().find(string_or(member, "contentFile", ""));
                return payload != nullptr && payload->use() != undo_payload_use::REDO && payload->holds_contents();
            };
            // The members of a deletion, or the commands that put a model and its prefab back.
            for (const std::string_view list : {"deleted", "commands"}) {
                for (const core::json::value member : args[list]) {
                    if (isHeld(member["args"])) {
                        return true;
                    }
                }
            }
            return isHeld(args);
        }

        /// <summary>
        /// An outside change protects the files in both directions. Create still has a scene half.
        /// Reattach only if the registered path still belongs to this prefab.
        /// </summary>
        [[nodiscard]] core::result<bool> restore_kept_prefab(
          history_step &step,
          editor_context &context,
          const asset_edit &edit,
          bool undo
        ) {
            if (!edit.prefab || !edit.prefab->create) {
                return false;
            }
            if (!undo) {
                const auto *database = context.asset_database();
                const auto record = database != nullptr ? database->find(edit.id) : std::nullopt;
                if (!record.has_value() || record->importerId != scene::PREFAB_IMPORTER_ID) {
                    return false;
                }
                auto &files = context.filesystem();
                const auto path = database->asset_path_of(edit.id).value_or(edit.path);
                CONJURE_TRY_ASSIGN(const bool present, prefab_at(files, path, edit.id));
                if (!present) {
                    return false;
                }
            }
            if (edit.prefab->restore(context, undo)) {
                step.applied = true;
            }
            return false;
        }

        [[nodiscard]] core::result<bool> prepare_history_request(
          history_step &step,
          editor_context &context,
          const std::shared_ptr<asset_edit> &edit,
          bool undo,
          protocol_request &request,
          std::span<const command_inverse> independent,
          const core::json::value &opposite
        ) {
            // Keep history's comparison and the resulting write under one lock. ui.create also guards
            // project.json, as a sibling of the document it creates.
            if (edit && context.project() != nullptr && !step.isProjectLocked) {
                const auto file = context.project()->file_path();
                if (edit->native == file || std::ranges::find(edit->together, file, &asset_edit::native)
                  != edit->together.end()) {
                    CONJURE_TRY_ASSIGN(step.projectLock, lock_project_settings(context.project()->root_directory()));
                }
            }
            if (!edit || edit->relocation || edit->duplication || edit->resolution || edit->files || edit->heldOnly) {
                // asset.move checks the whole selection before touching a single name.
                return true;
            }
            if (edit->tree) {
                if (!undo) {
                    return !edit->blockedRestore;
                }
                CONJURE_TRY_ASSIGN(auto *database, require_database(context));
                CONJURE_TRY_ASSIGN(const auto file, file_path_for(*database, edit->path));
                const auto *files = dynamic_cast<const core::vfs::native_file_system *>(&database->vfs());
                const auto check = database->check_folder_restore(edit->tree->records);
                const bool taken = !check.has_value() &&
                  check.get_error().generic_code() == core::error_code::ALREADY_EXISTS;
                const std::filesystem::path relative(std::u8string(file.begin(), file.end()));
                // CHECK reaches the leaf without following a redirected parent. A missing or
                // unreadable route still goes through the normal restore and its error handling.
                if (taken || (files != nullptr && check_folder_route(files->root(), relative).has_value())) {
                    edit->blockedRestore = true;
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Undo left '{}' alone. {}. Free the path, then Redo, then Undo to restore the folder.",
                      edit->path,
                      taken ? check.get_error().message() : "The place is taken"
                    );
                    return false;
                }
                return true;
            }
            if (edit->kept || (!undo && edit->blockedRestore)) {
                return restore_kept_prefab(step, context, *edit, undo);
            }
            if (edit->settingsOnly && !model_pair(*edit)) {
                // #341 restores saved settings over a checkout. Report only a settings or importer change,
                // and only after the restore succeeded. Recooking can update sub-asset ids independently.
                const auto metaPath = assets::meta_path_of(edit->path);
                const auto bytes = context.filesystem().read_file(metaPath);
                if (step.applied) {
                    if (!bytes.has_value() && bytes.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return cannot_verify(metaPath);
                    }
                    auto *database = context.asset_database();
                    if (database != nullptr) {
                        const auto source = require_source_file(*database, edit->id);
                        if (!source.has_value() && source.get_error().is(protocol_error_code::IO_ERROR)) {
                            return core::error(source.get_error());
                        }
                    }
                }
                if (bytes.has_value()) {
                    const auto live = settings_of(bytes.value());
                    step.outsideSettings = live.has_value() && live != edit->settings && live != edit->previousSettings;
                }
                return true;
            }
            if (edit->folder) {
                return prepare_folder(context, edit->path, request.command == "asset.create_folder", independent);
            }
            file_check check = {};
            CONJURE_TRY_ASSIGN(const bool matches, matches_edit(context, *edit, undo, check));
            if (!matches && request.command == "project.set_settings" && opposite["settings"].is_object()) {
                // Only a different edit of this same regular file can be combined with ours.
                std::error_code error = {};
                const auto path = core::canonical_path(edit->native, error);
                if (!error && path == edit->resolved && context.project() != nullptr &&
                    context.project()->file_path() == edit->native) {
                    CONJURE_TRY_ASSIGN(
                      const bool ready, prepare_project_settings(*context.project(), opposite, request.args)
                    );
                    edit->kept = !ready;
                    return ready;
                }
            }
            const bool gone = check.gone;
            const bool holdsFile = undo && holds_undo_file(context, request.args.root());
            bool isFree = false;
            bool isPrefabFree = false;
            if (!matches && holdsFile && check.moved.empty()) {
                CONJURE_TRY_ASSIGN(isFree, is_place_free(context, *edit));
            }
            const asset_edit *conflict = matches || isFree ? nullptr : edit.get();
            if (conflict == nullptr) {
                for (const auto &member : edit->together) {
                    CONJURE_TRY_ASSIGN(bool same, matches_edit(context, member, undo, check));
                    if (!same && holdsFile && model_pair(*edit) && check.moved.empty()) {
                        CONJURE_TRY_ASSIGN(isPrefabFree, is_place_free(context, member));
                        same = isPrefabFree;
                    }
                    if (!same || (check.gone && !model_pair(*edit))) {
                        conflict = &member;
                        break;
                    }
                }
            }
            if (conflict == nullptr) {
                edit->blockedRestore = false;
                if (model_pair(*edit)) {
                    // The last check was the sibling's. A previously absent member stays absent on rollback.
                    step.modelGone = gone;
                    step.prefabGone = check.gone;
                    step.modelFree = isFree;
                    step.prefabFree = isPrefabFree;
                }
                if (undo && edit->sourceOnly && request.args.root().contains("metaBase64")) {
                    // asset.set only edited the source. Its saved sidecar is a fallback for a lost uuid.
                    const auto metaPath = assets::meta_path_of(edit->path);
                    CONJURE_TRY_ASSIGN(const bool missing, vacant(context.filesystem(), metaPath));
                    if (!missing) {
                        (void) request.args.erase("metaBase64");
                    }
                }
                if (gone && !model_pair(*edit)) {
                    return restore_kept_prefab(step, context, *edit, undo);
                }
                if (!undo && edit->prefab && !edit->prefab->create && !edit->prefab->duringPlay) {
                    CONJURE_TRY(edit->prefab->check_apply(context));
                }
                return true;
            }
            const usize count = 1 + edit->together.size();
            const auto path = check.sidecar ? assets::meta_path_of(conflict->path) : conflict->path;
            if (undo && edit->removal) {
                // Nothing was restored. Redo has nothing to remove, but another undo can retry the whole selection.
                edit->blockedRestore = true;
                if (check.moved.empty()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Undo left '{}' alone. {} {}. Free the path, then Redo, then Undo to restore the selection.",
                      path,
                      count,
                      count == 1 ? "file stays deleted" : "assets stay deleted"
                    );
                } else {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Undo left '{}' alone because the asset now lives at '{}'. Skipped {} {}. "
                      "Move it back to '{}' to have it where it was.",
                      path,
                      check.moved,
                      count,
                      count == 1 ? "file" : "files",
                      path
                    );
                }
                return false;
            }
            // With the file of before still in the undo folder, a later undo can bring it back.
            edit->kept = !holdsFile;
            edit->blockedRestore = holdsFile;
            const auto reason = check.moved.empty() ? std::format("'{}' changed", path) :
              std::format("'{}' moved to '{}'", path, check.moved);
            std::string advice = "";
            if (holdsFile) {
                std::string first = check.sidecar ? std::format("Move '{}' away", conflict->path) : "Move it away";
                if (!check.moved.empty()) {
                    first = std::format("Move it back to '{}'", path);
                } else if (conflict->settingsOnly) {
                    first = "Put it back as it was";
                }
                advice = std::format(
                  " {}, then Redo, then Undo to bring back the file that was there before.", first
                );
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{} left {} {} alone because {}.{}",
              undo ? "Undo" : "Redo", count, count == 1 ? "file" : "files", reason, advice
            );
            return restore_kept_prefab(step, context, *edit, undo);
        }
    }

    core::result<bool> history_step::prepare(
      editor_context &context,
      const std::shared_ptr<asset_edit> &edit,
      bool undo,
      protocol_request &request,
      std::span<const command_inverse> independent,
      const core::json::value &opposite
    ) {
        projectLock.release();
        outsideSettings = false;
        auto checked = prepare_history_request(*this, context, edit, undo, request, independent, opposite);
        if (checked.has_value() || !applied || !edit || !independent.empty()) {
            return checked;
        }
        // Retrying a partially applied transaction would repeat its successful commands. Keep just
        // the unreadable member out of both directions, leaving subsequent members and redo available.
        // One whose undo brings back a file stays out of the redo alone: nothing else has that file.
        const bool canRetry = undo && (edit->removal || holds_undo_file(context, request.args.root()));
        edit->kept = !canRetry;
        edit->blockedRestore = canRetry;
        edit->prefab.reset();   // A read failure skipped the scene half too.
        CONJURE_LOG_WARN(
          LOG_EDITOR, "{} skipped '{}'. {}{}", undo ? "Undo" : "Redo", edit->path, checked.get_error().message(),
          canRetry ? ". Redo, then Undo to try again" : ""
        );
        return false;
    }

    void history_step::complete(editor_context &context, const std::shared_ptr<asset_edit> &edit, bool undo) {
        projectLock.release();
        applied = true;
        if (!edit) {
            return;
        }
        if (undo && edit->tree) {
            edit->blockedRestore = false;
        }
        if (outsideSettings) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{} replaced outside import settings in '{}'.",
              undo ? "Undo" : "Redo", assets::meta_path_of(edit->path)
            );
        }
        if (edit->prefab) {
            edit->prefab->restore(context, undo);
        }
    }

    void release_unreferenced_assets(editor_context &context) {
        const assets::asset_database *database = context.asset_database();
        assets::asset_manager *manager = context.assets();
        const bool importing = database != nullptr && database->has_open_batch();
        if (manager != nullptr && !importing && context.play().is_editing()) {
            (void) unload_unreferenced(context, *manager);
        }
    }

    void register_asset_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "asset.duplicate",
            "Duplicate Assets",
            "Copy files and folders to free sibling names with new asset IDs. Returns copies (from, to) and files.",
            R"({"type":"object","properties":{"assets":{"type":"array","items":{"type":"string"}}},)"
            R"("required":["assets"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK |
              command_flags::NOT_IN_BATCH | command_flags::ASYNC,
            [](command_invocation &invocation) {
                const auto *edit = invocation.files.edit;
                return duplicating::duplicate(invocation, edit == nullptr ? nullptr : edit->duplication.get());
            }
          )
        );
        add_command(
          registry,
          make_command(
            "asset.move",
            "Rename or Move Asset",
            "Move files or folders under assets:// together with their identities and update supported paths. "
            "A font's glyph list moves along under the font's new name. "
            "Use dryRun to check script references. Send expected from that preview to accept its warnings. "
            "updateScripts also rewrites the paths it lists in the scripts; scriptPaths counts those it can. "
            "uses lists each place with its file and line, and whether updateScripts rewrites it.",
            R"({"type":"object","properties":{"moves":{"type":"array","items":{"type":"object","properties":{)"
            R"("from":{"type":"string"},"to":{"type":"string"},"identity":{"type":"string"}},)"
            R"("required":["from","to"]}},"dryRun":{"type":"boolean"},"expected":{"type":"string"},)"
            R"("updateScripts":{"type":"boolean"}},"required":["moves"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK |
              command_flags::NOT_IN_BATCH,
            [](command_invocation &invocation) {
                const auto *edit = invocation.files.edit;
                return moving::move_assets(invocation, edit == nullptr ? nullptr : edit->relocation.get());
            }
          )
        );
        add_command(
          registry,
          make_command(
            "asset.delete_folder",
            "Delete Folder",
            "Move one folder below assets:// into Undo, including loose files, sidecars and empty folders. "
            "Provide resolutions: [] with dryRun to list referenceRows. Preview choices (asset and action: "
            "keep, move to a folder, replace with a UUID via to, or clear) and send expected to apply them. "
            "Links move without their targets. dryRun lists assets, counts with and without .meta, uses, "
            "Missing Scripts, bytes and whether removal would be permanent. Send expected from that preview "
            "to refuse a changed listing or uses. Without resolutions, used files require force and "
            "brokenReferences lists the users left behind. Permanent deletion also requires "
            "allowUnrecorded. Close the open scene and apply or revert changes in Properties for files inside "
            "the folder first. Cannot run in a batch.",
            R"({"type":"object","properties":{"path":{"type":"string"},"force":{"type":"boolean"},)"
            R"("resolutions":{"type":"array","items":{"type":"object"}},"referenceRevision":{"type":"string"},)"
            R"("dryRun":{"type":"boolean"},"expected":{"type":"string"}},"required":["path"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK |
              command_flags::DELETES | command_flags::NOT_IN_BATCH,
            &asset_delete_folder
          )
        );
        add_command(
          registry,
          make_command(
            "asset.import",
            "Import Asset",
            "Imports a source file (copied under assets:// when outside) and cooks it; options merge into the .meta "
            "settings. A null value removes a key, including an unknown key present in the .meta. For described "
            "settings, other unknown keys and invalid values are refused by name. expectedUuid and expectedImporter "
            "guard an in-place edit against a changed target. "
            "For textures, options.spriteSheet takes mode grid (x and y count columns and rows) or cell "
            "(x and y are pixel dimensions, with optional margin and spacing in pixels), names (one string per "
            "frame), and clips (objects with name, first, last, and fps). Frame numbers start at 1 and include last. "
            "source is an asset path or a file on disk; a relative one that is no asset is looked up "
            "under the project root. A file that comes back for an asset whose source is missing is that asset again, "
            "with its uuid. importer names the importer to use instead of the one chosen by extension "
            "(a .glb as \"conjure.physics.collision_mesh_importer\"); switching resets the settings to that "
            "importer's defaults. A copy onto a file that is already there is refused unless overwrite is true "
            "(result.replaced); a copy whose import fails leaves the destination as it was. With keepUnclaimed, a "
            "copied file no importer reads is kept as a record with no importer (status NO_IMPORTER) instead of "
            "being refused: the caller gets a file no importer reads (a glTF's .bin, a text file); in place, such a "
            "file is registered with no importer, and left so when its record already names none. A name with '#' is "
            "refused: it separates a sub-asset's name. Undo removes a copied file (a .meta that was there without its "
            "file is put back), or writes back the file it replaced. Assigning or changing an importer or its settings "
            "in place records undo only if the .meta changes. Undo and redo use the current source and sub-asset ids. "
            "The saved importer and settings overwrite changes made outside the editor. "
            "Refreshes the asset and changed sub-assets, retrying failed loads. Switching importers can change "
            "the slot's type. A copied glTF model also creates a sibling prefab when the name is free. "
            "Importing in place can renew an unchanged generated sibling. A skipped prefab leaves the model imported.",
            R"({"type":"object","properties":{"source":{"type":"string"},"destination":{"type":"string"},)"
            R"("importer":{"type":"string"},"overwrite":{"type":"boolean"},"keepUnclaimed":{"type":"boolean"},)"
            R"("expectedUuid":{"type":"string"},"expectedImporter":{"type":"string"},)"
            R"("options":{"type":"object","additionalProperties":true}},"required":["source"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_import
          )
        );
        add_command(
          registry,
          make_command(
            "asset.unload_unused",
            "Unload Unused Assets",
            "Unloads unused assets and returns the number unloaded. Keeps pinned assets, assets held by handles "
            "and assets referenced by the edit scene. Stop Play and finish importing first.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"unloaded":{"type":"integer"}},"required":["unloaded"]})",
            command_flags::REQUIRES_PROJECT | command_flags::EDITING_ONLY | command_flags::NOT_IN_BATCH,
            &asset_unload_unused
          )
        );
        add_command(
          registry,
          make_command(
            "asset.list",
            "List Assets",
            "Every asset record, optionally filtered by path substring and type name.",
            R"({"type":"object","properties":{"filter":{"type":"string"},"type":{"type":"string"},)"
            R"("subAssets":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"assets":{"type":"array"},"count":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &asset_list
          )
        );
        add_command(
          registry,
          make_command(
            "asset.importers",
            "List Importers",
            "Registered importers, their extensions, defaults, and ordered settings with labels, help, and limits. "
            "The texture setting spriteSheet takes mode grid (x and y count columns and rows) or cell "
            "(x and y are pixel dimensions, with optional margin and spacing in pixels), names (one string per "
            "frame), and clips (objects with name, first, last, and fps). Frame numbers start at 1 and include last.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"importers":{"type":"array"},"count":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &asset_importers
          )
        );
        add_command(
          registry,
          make_command(
            "asset.info",
            "Get Asset Details",
            "One asset's record, dependencies, sub-assets, settings, sourceSize in bytes, sourceWriteTime, "
            "lastFailure and warnings. The facts describe the last cooked file when a worker can read it.",
            R"({"type":"object","properties":{"asset":{"type":"string"}},"required":["asset"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &asset_info
          )
        );
        add_command(
          registry,
          make_command(
            "asset.create_folder",
            "Create Folder",
            "Creates a directory under assets://.",
            R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_create_folder
          )
        );
        add_command(
          registry,
          make_command(
            "asset.delete",
            "Delete Asset",
            "Pass one asset, or a non-empty assets array of distinct primary assets for a single atomic delete. "
            "For a missing source, removes its record and remaining .meta, or its record alone when another asset has "
            "its path now. If scenes or prefabs reference it, "
            "requires force and reports missingSource, path, count and up to 20 paths in references on refusal. "
            "Deletes an asset (source, .meta and cooked blobs) or an empty folder; undo restores it with the same "
            "uuid. The file behind the open scene is refused unless closeOpenScene is true, which also closes the "
            "scene (unsaved changes are dropped and the undo history cleared; undoing the delete restores the file "
            "without reopening it). When that file is missing, the open scene is the only copy: scene.save writes it "
            "back, and undoing the delete restores the record alone. "
            "dryRun previews references. To resolve them, preview resolutions (asset and action: clear or "
            "replace with a same-type UUID in to), then repeat with expected. deadLinks in a missing source's row "
            "lists the files with a place that can't be cleared. Clear needs force then, and its refusal has the same "
            "details as above. Legacy calls list brokenReferences. "
            "Deleting the project's startup scene succeeds and emits warning "
            "{code: \"STARTUP_SCENE_DELETED\"}. previous is what an import's undo passes: the .meta (metaBase64) and "
            "the record (registered) that were there before the file came, which are left as they were. keepFiles is "
            "history's too: the undo files that get the deleted files.",
            R"({"type":"object","properties":{"asset":{"type":"string"},"closeOpenScene":{"type":"boolean"},)"
            R"("assets":{"type":"array","items":{"type":"string"}},)"
            R"("force":{"type":"boolean","description":"Remove the record of a missing source although files still )"
            R"(name it. With resolutions, clear then leaves the places that can't be cleared as dead links and lists )"
            R"(their files in brokenReferences. A source that exists is never deleted that way."},)"
            R"("resolutions":{"type":"array","items":{"type":"object"}},"referenceRevision":{"type":"string"},)"
            R"("dryRun":{"type":"boolean"},"expected":{"type":"string"},)"
            R"("keepFiles":{"type":"object","additionalProperties":true},)"
            R"("previous":{"type":"object","properties":{"metaBase64":{"type":"string"},)"
            R"("registered":{"type":"boolean"}}}}})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK |
              command_flags::DELETES,
            &asset_delete
          )
        );
        add_command(
          registry,
          make_command(
            "asset.reimport",
            "Reimport Asset",
            "Cooks the asset again. Refreshes it and changed sub-assets, retrying failed loads. The importer argument "
            "assigns a registered importer first. A switch keeps the uuid, resets the settings to the "
            "new importer's defaults and can change the slot's type. If the switch changes the .meta, undo and "
            "redo keep current sub-asset ids but restore the saved importer and settings, overwriting external "
            "changes to those settings. They cook the current source when an importer is assigned. A sub-asset "
            "shares its primary's importer. Reimport renews a model's unchanged generated sibling prefab. "
            "An unchanged reimport records nothing.",
            R"({"type":"object","properties":{"asset":{"type":"string"},"importer":{"type":"string"}},)"
            R"("required":["asset"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_reimport
          )
        );
        add_command(
          registry,
          make_command(
            "asset.create_material",
            "Create Material",
            "Writes and imports a .cmat from factors and textures, or copies a model material beside its source. "
            "Supply one of baseColor and baseColourFactor (RGB or RGBA). baseColorNames lists both spellings.",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("copyFrom":{"type":"object","properties":{"uuid":{"type":"string"},"parent":{"type":"string"},)"
            R"("model":{"type":"string"},"payload":{"type":"string"}},"required":["uuid","parent","model","payload"]},)"
            R"("baseColor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},)"
            R"("baseColourFactor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},)"
            R"("metallic":{"type":"number","minimum":0,"maximum":1},"roughness":{"type":"number","minimum":0,)"
            R"("maximum":1},)"
            R"("emissive":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)"
            R"("textures":{"type":"object","properties":{"albedo":{"type":"string"},"normal":{"type":"string"},)"
            R"("metallicRoughness":{"type":"string"},"occlusion":{"type":"string"},"emissive":{"type":"string"}}}},)"
            R"("required":["path"]})",
            R"({"type":"object","properties":{"uuid":{"type":"string"},"path":{"type":"string"},)"
            R"("baseColorNames":{"type":"array","items":{"type":"string"}},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_create_material
          )
        );
        add_command(
          registry,
          make_command(
            "asset.set",
            "Change Asset Value",
            "Sets a member of a JSON asset (.cmat, .scene.json, .prefab.json) by property path, written as component "
            "paths are (\"textures.albedo\", \"baseColourFactor[1]\"), and reimports it; a value the import refuses "
            "leaves the file as it was. For materials baseColorNames lists baseColor and baseColourFactor (RGBA). "
            "A literal baseColor member takes precedence. With materialEdit, name a material by UUID and supply "
            "its asset path and "
            "the source and sidecar stamps (byte count, colon, 16 lowercase hex digits of FNV-1a 64). "
            "Only the specified material value changes. A missing member is inserted and returns null as previous.",
            R"({"type":"object","properties":{"asset":{"type":"string"},"path":{"type":"string"},"value":{},)"
            R"("materialEdit":{"type":"object","properties":{"path":{"type":"string"},"source":{"type":"string"},)"
            R"("sidecar":{"type":"string"}},"required":["path","source","sidecar"]}},)"
            R"("required":["asset","path","value"]})",
            R"({"type":"object","properties":{"baseColorNames":{"type":"array","items":{"type":"string"}}},)"
            R"("additionalProperties":true})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_set
          )
        );
        add_command(
          registry,
          make_command(
            "asset.restore",
            "Restore Asset",
            "History alone may restore a deleted group via deleted or a missing record via missingUuid and "
            "missingBase64, and name undo files: contentFile in place of contentBase64, and keepFile for the file "
            "that is replaced, or replaces when that one need not be kept. Without either, a file that history brings "
            "back replaces nothing. Other requests require contentBase64 or metaBase64 or both. Metadata alone "
            "restores only the .meta of a registered asset with the same uuid. It keeps current sub-asset ids and "
            "restores old paths only if their ids are unused in this .meta. It overwrites external changes to the "
            "importer and settings and imports the current source unless the saved importer is empty. A failed "
            "metadata restore reports unchanged when it preserved the previous settings. With content, replaces the "
            "source and optionally its .meta. A failed import restores previous files or keeps a new file marked "
            "failed for another attempt. Undo restores the replaced bytes or deletes a new asset. Refreshes it and "
            "changed sub-assets, retrying failed loads. Restoring a different importer can change the slot's type.",
            R"({"type":"object","properties":{"path":{"type":"string"},"contentBase64":{"type":"string"},)"
            R"("deleted":{"type":"array","items":{"type":"object"}},"deferImport":{"type":"boolean"},)"
            R"("missingBase64":{"type":"string"},"missingUuid":{"type":"string"},"recordOnly":{"type":"boolean"},)"
            R"("contentFile":{"type":"string"},"keepFile":{"type":"string"},"replaces":{"type":"boolean"},)"
            R"("metaBase64":{"type":"string"}},"required":["path"]})",
            R"({"type":"object","properties":{"uuid":{"type":"string"},"path":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &asset_restore
          )
        );
    }
}
