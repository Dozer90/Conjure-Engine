#include "editor/core/scene_autosave.h"

#include "editor/core/asset_move_files.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/prefab_view.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/audit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "core/foundation/local_time.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/clock.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <format>
#include <span>
#include <system_error>
#include <utility>

namespace conjure::editor {

    namespace {

        namespace vfs = core::vfs;
        using kind = vfs::native_entry_kind;
        using moving::native;
        using moving::text;
        using support::io_error;

        constexpr f64 INTERVAL_SECONDS = 60.0;
        constexpr std::string_view EXTENSION = ".snapshot";
        constexpr std::string_view PREFIX = "assets://";

        [[nodiscard]] std::string digest(std::string_view data) {
            return std::format("{}-{:016x}", data.size(), core::hash::fnv1a64(data));
        }

        [[nodiscard]] bool regular(const std::filesystem::path &path, kind expected) {
            const auto entry = vfs::native_kind_of(path);
            return entry.has_value() && entry.value() == expected;
        }

        [[nodiscard]] bool absent(const std::filesystem::path &path) {
            const auto state = vfs::native_kind_of(path);
            return !state.has_value() && state.get_error().generic_code() == core::error_code::NOT_FOUND;
        }

        [[nodiscard]] bool safe_folder(const std::filesystem::path &folder) {
            return regular(folder.parent_path(), kind::DIRECTORY) && regular(folder, kind::DIRECTORY);
        }

        [[nodiscard]] core::result<std::string> read_copy(const std::filesystem::path &file) {
            if (!safe_folder(file.parent_path()) || !regular(file, kind::REGULAR_FILE)) {
                return io_error("The recovery copy is missing or its location changed.");
            }
            vfs::native_file_system store(file.parent_path(), true);
            return store.read_text_file(text(file.filename()));
        }

        [[nodiscard]] bool scene_path(std::string_view path) {
            return path.starts_with(PREFIX) && moving::valid_name(path.substr(PREFIX.size())) &&
              core::str::iends_with(path, ".scene.json") && editor_context::normalise_scene_path(path) == path;
        }

        [[nodiscard]] bool safe_parents(const std::filesystem::path &root, std::string_view name, bool fresh) {
            auto folder = root;
            for (;;) {
                if (!regular(folder, kind::DIRECTORY)) {
                    return fresh && absent(folder);
                }
                const auto slash = name.find('/');
                if (slash == std::string_view::npos) {
                    return true;
                }
                folder /= native(name.substr(0, slash));
                name.remove_prefix(slash + 1);
            }
        }

        // Whether 'file' is there and is not 'own' in another letter case.
        [[nodiscard]] bool other_file(const std::filesystem::path &file, const std::filesystem::path &own) {
            std::error_code error = {};
            return !absent(file) &&
              !std::filesystem::equivalent(core::native_path(file), core::native_path(own), error);
        }

        // Capture the hash at open or successful Save. Reading it for the first time at
        // autosave would silently bless another program's changes since the scene opened.
        [[nodiscard]] std::string source_hash(editor_context &context, std::string_view path) {
            if (!scene_path(path)) {
                return {};
            }
            const auto &root = context.project()->assets_directory();
            const auto name = path.substr(PREFIX.size());
            if (!safe_parents(root, name, false) || !regular(root / native(name), kind::REGULAR_FILE)) {
                return {};
            }
            const auto bytes = context.filesystem().read_file(path);
            if (!bytes.has_value()) {
                return {};
            }
            return digest({reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size()});
        }

        // Only the exact former source can reclaim a stale registration or a surviving
        // sidecar. Remember their identity while the original is still open.
        void remember_owner(editor_context &context, scene_autosave::recovery &record) {
            if (const auto *database = context.asset_database()) {
                if (const auto owner = database->find_by_path(context.scene_path())) {
                    record.asset = owner->to_string();
                }
            }
            const auto meta = assets::meta_path_of(context.scene_path());
            const auto root = context.project()->assets_directory();
            const auto file = root / native(std::string_view(meta).substr(PREFIX.size()));
            if (regular(file, kind::REGULAR_FILE)) {
                const auto bytes = context.filesystem().read_text_file(meta);
                if (bytes.has_value()) {
                    const auto parsed = assets::parse_asset_meta(bytes.value());
                    if (parsed.has_value() && (record.asset.empty() || record.asset == parsed.value().id.to_string())) {
                        record.asset = parsed.value().id.to_string();
                        record.metaHash = digest(bytes.value());
                    }
                }
            }
        }

        [[nodiscard]] bool available(
          editor_context &context, std::string_view path, const scene_autosave::recovery *former
        ) {
            const auto root = context.project()->assets_directory();
            const auto name = path.substr(PREFIX.size());
            if (!safe_parents(root, name, true) || !absent(root / native(name))) {
                return false;
            }
            const auto *database = context.asset_database();
            if (database) {
                if (const auto owner = database->find_by_path(path)) {
                    const auto record = database->find(*owner);
                    if (!former || former->asset != owner->to_string() || !record || record->is_sub_asset() ||
                        record->status == assets::asset_record_status::META_INVALID ||
                        record->status == assets::asset_record_status::DUPLICATE_UUID) {
                        return false;
                    }
                }
            }
            const auto meta = assets::meta_path_of(path);
            const auto file = root / native(std::string_view(meta).substr(PREFIX.size()));
            if (absent(file)) {
                return true;
            }
            if (!former || former->metaHash.empty() || !regular(file, kind::REGULAR_FILE)) {
                return false;
            }
            const auto bytes = context.filesystem().read_text_file(meta);
            if (!bytes.has_value() || digest(bytes.value()) != former->metaHash) {
                return false;
            }
            const auto parsed = assets::parse_asset_meta(bytes.value());
            if (!parsed.has_value() || parsed.value().id.to_string() != former->asset) {
                return false;
            }
            const auto id = parsed.value().id;
            return !database || !database->contains(id) || database->find_by_path(path) == id;
        }

        // A compact JSON line and a verbatim scene share one atomic replacement. The
        // checksum covers both the origin information and the scene, including whitespace.
        [[nodiscard]] std::string_view payload(std::string_view record) {
            return record.substr(record.find('\n', record.find('\n') + 1) + 1);
        }

        [[nodiscard]] core::result<core::json::document> header(std::string_view record) {
            const auto split = record.find('\n');
            if (split == std::string_view::npos || digest(record.substr(split + 1)) != record.substr(0, split)) {
                return io_error("The recovery copy is incomplete or damaged.");
            }
            record.remove_prefix(split + 1);
            const auto end = record.find('\n');
            if (end == std::string_view::npos || end + 1 == record.size()) {
                return io_error("The recovery copy is empty.");
            }
            CONJURE_TRY_ASSIGN(auto data, core::json::document::parse(record.substr(0, end)));
            if (data.root()["version"].as_u64() != 1 || !data.root()["path"].is_string() ||
                data.root()["project"].as_string().empty() ||
                !data.root()["source"].is_string() || !data.root()["name"].is_string() ||
                data.root()["computer"].as_string().empty() || data.root()["time"].as_string().empty()) {
                return io_error("This editor cannot read the recovery copy.");
            }
            return data;
        }

        [[nodiscard]] core::result<void> verify_copy(const std::filesystem::path &file, std::string_view checksum) {
            if (!safe_folder(file.parent_path())) {
                return io_error("The folder for recovery copies changed.");
            }
            if (absent(file)) {
                // Not written yet, or deleted from outside. There is nothing to protect.
                return core::status::success();
            }
            CONJURE_TRY_ASSIGN(const auto content, read_copy(file));
            if (digest(content) != checksum) {
                return io_error("The recovery copy changed outside Conjure.");
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> write_copy(
          const std::filesystem::path &file, std::string_view prior, std::string_view data
        ) {
            CONJURE_TRY(verify_copy(file, prior));
            return vfs::write_native_file_atomic(file, std::as_bytes(std::span(data)));
        }

        [[nodiscard]] core::result<std::string> unchanged_copy(
          const std::filesystem::path &file, std::string_view checksum
        ) {
            CONJURE_TRY_ASSIGN(auto record, read_copy(file));
            if (digest(record) != checksum) {
                return io_error("The recovery copy changed outside Conjure.");
            }
            return record;
        }

        // Puts a recovered scene in a file that isn't there yet. 'copy' says whose the scene was, so a deleted
        // original can come back under its own name.
        [[nodiscard]] core::result<void> store_recovered(
          editor_context &context,
          std::string &path,
          std::string_view original,
          const scene_autosave::recovery &copy,
          std::string_view scene
        ) {
            const bool restoring = path == original;
            if (!restoring && core::str::iequals(path, original)) {
                return support::invalid_args("Use the original spelling or choose another name.");
            }
            CONJURE_TRY(support::prepare_asset_write(
              context, path, restoring ? support::asset_write_target::SOURCE : support::asset_write_target::NEW_SOURCE
            ));

            // A racing writer may have taken the name since the Save As dialog checked it.
            const auto &root = context.project()->assets_directory();
            const auto name = std::string_view(path).substr(PREFIX.size());
            const auto relative = native(name);
            const auto *former = restoring ? &copy : nullptr;
            if ((restoring && path != original) || !available(context, path, former)) {
                return support::invalid_args("The file name or its .meta is in use. Choose another name.");
            }
            const auto stage = relative.parent_path() / native(".tmp-" + core::uuid::generate().to_string());
            vfs::native_file_system files(root);
            CONJURE_TRY(files.write_file_atomic(text(stage), std::as_bytes(std::span(scene))));
            if (!available(context, path, former)) {
                (void) vfs::remove_native_entry_below(root, stage, vfs::native_cleanup::ENTRY);
                return io_error("The destination changed. The recovered scene is still unsaved.");
            }
            // STORE, because some Linux drives (NFS) have no rename that refuses a taken name, and no name could be
            // saved there. On those it checks the name once more and renames. Elsewhere it is the same move as COMMIT.
            const auto moved = vfs::move_native_entry_below(root, stage, relative, vfs::native_move::STORE);
            if (!moved.has_value()) {
                (void) vfs::remove_native_entry_below(root, stage, vfs::native_cleanup::ENTRY);
                return moved.get_error();
            }

            // register_scene_file handles new names. A known missing asset needs to be
            // marked present instead. The editor's existing helper rebuilds a missing
            // sidecar with that asset's id. Never pass it a retained or unreadable file.
            auto *database = context.asset_database();
            if (restoring && database) {
                if (const auto id = database->find_by_path(path)) {
                    const auto meta = root / native(std::string(name) + ".meta");
                    auto restored = core::status::success();
                    if (absent(meta)) {
                        restored = database->mark_source_missing(*id);
                        if (restored.has_value()) {
                            restored = support::take_up_returned_source(*database, *id);
                        }
                    } else {
                        restored = database->mark_source_present(*id);
                    }
                    if (!restored.has_value()) {
                        CONJURE_LOG_WARN(LOG_EDITOR, "Saved '{}'. {}", path, restored.get_error().message());
                    }
                }
            }
            return core::status::success();
        }

        // The format version a scene's text names, 0 for a text that names none.
        [[nodiscard]] u64 format_of(std::string_view text) {
            const auto parsed = core::json::document::parse(text);
            return parsed.has_value() ? parsed.value().root()["version"].as_u64() : 0;
        }

        // How large Save would write a saved scene. 'text' is what its file holds.
        [[nodiscard]] u64 saved_size(editor_context &context, std::string_view path, const std::string &text) {
            if (context.has_scene() && !context.scene_dirty() && context.scene_path() == path) {
                // The file may be older than some fields of its components, which the open scene has.
                const core::result<std::string> now = context.write_scene();
                if (now.has_value()) {
                    return now.value().size();
                }
            }
            // Another program may have written the file with line breaks and spaces, which Save leaves out.
            const auto parsed = core::json::document::parse(text);
            if (!parsed.has_value()) {
                return text.size();
            }
            // A text of today has a writer of its own, which puts each entry on a line.
            if (parsed.value().root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION) {
                const core::result<scene::prefab_file> file = scene::read_prefab_file(parsed.value().root(), path);
                const core::result<std::string> written = file.has_value() ?
                  scene::write_prefab_file(file.value()) : core::result<std::string>(file.get_error());
                if (written.has_value()) {
                    return written.value().size();
                }
            }
            return parsed.value().to_canonical_string().size();
        }

        // Beside a sentence "310 B" would look like a typing error.
        [[nodiscard]] std::string spoken_size(u64 bytes) {
            if (bytes >= 1024) {
                return core::str::format_short_bytes(bytes);
            }
            return std::format("{} byte{}", bytes, bytes == 1 ? "" : "s");
        }

    }   // namespace

    std::string scene_autosave::recovery::local_time() const {
        // Preserve the ISO instant for ordering, including when local clocks go back.
        if (time.size() != 20) {
            return "Unknown";
        }
        const auto part = [this](usize offset, usize length = 2) {
            return core::str::parse_integer<int>(std::string_view(time).substr(offset, length)).value_or(10000);
        };
        const auto year = std::chrono::year(part(0, 4));
        const auto date = year / part(5) / part(8);
        if (!date.ok() || year < std::chrono::year(1970) || year > std::chrono::year(2200)) {
            return "Unknown";
        }
        const auto instant = std::chrono::sys_days(date) + std::chrono::hours(part(11)) +
          std::chrono::minutes(part(14)) + std::chrono::seconds(part(17));
        std::tm local = {};
        if (audit_log::format_time(instant) != time ||
            !core::detail::local_time_of(std::chrono::system_clock::to_time_t(instant), local)) {
            return "Unknown";
        }
        // "02:00pm on December 28th 2026"
        constexpr std::array<std::string_view, 12> MONTHS = {
            "January", "February", "March", "April", "May", "June",
            "July", "August", "September", "October", "November", "December"
        };
        const int day = local.tm_mday;
        const int unit = day / 10 == 1 ? 0 : day % 10;
        const std::string_view ending = unit == 1 ? "st" : unit == 2 ? "nd" : unit == 3 ? "rd" : "th";
        return std::format(
          "{:02}:{:02}{} on {} {}{} {}",
          (local.tm_hour + 11) % 12 + 1, local.tm_min, local.tm_hour < 12 ? "am" : "pm",
          MONTHS[static_cast<usize>(local.tm_mon)], day, ending, local.tm_year + 1900
        );
    }

    scene_autosave::scene_autosave(editor_context &context) :
        mProject(context.project()->root_directory()),
        mFolder(mProject / ".conjure/autosave"),
        mProjectFile(context.project()->file_name()),
        mFirstScene(context.scene_generation()),
        mFirstEdits(context.scene_edits()) {
        const auto computer = core::computer_name();
        if (!computer.empty()) {
            mComputer = std::format("{} {}", CONJURE_PLATFORM_NAME, computer);
        }
        reset_scene(context);
        discover();
    }

    scene_autosave::~scene_autosave() = default;

    void scene_autosave::begin(editor_context &context) {
        if (context.project()) {
            context.mAutosave = std::make_unique<scene_autosave>(context);
        }
    }

    scene_autosave *scene_autosave::get(editor_context &context) {
        return context.mAutosave.get();
    }

    std::unique_ptr<scene_autosave> scene_autosave::detach(editor_context &context) {
        if (context.mAutosave) {
            context.mAutosave->finish(context);
            for (const auto &draft : context.mAutosave->mDrafts) {
                draft.second->finish(context);
            }
        }
        return std::move(context.mAutosave);
    }

    void scene_autosave::set_loaded_path(editor_context &context, const std::string &path) {
        auto &scenes = context.scene_manager();
        auto records = scenes.capture_records();
        if (records.scenes.empty()) {
            return;
        }
        // The first one is the scene the editor shows, as in bind_engine(). Like a scene loaded from a file, it has
        // a path and no asset.
        auto &shown = records.scenes.front().info;
        shown.path = path;
        shown.asset = {};
        scenes.restore_records(records);
    }

    void scene_autosave::discover() {
        if (mComputer.empty() || !safe_folder(mFolder)) {
            return;
        }
        const auto entries = vfs::list_native_directory(mFolder);
        if (!entries.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Cannot look for recovery copies. {}", entries.get_error().message());
            return;
        }
        for (const auto &entry : entries.value()) {
            const auto stem = text(entry.path.stem());
            if (entry.kind != kind::REGULAR_FILE || text(entry.path.extension()) != EXTENSION ||
                !core::uuid::parse(stem)) {
                continue;
            }
            const auto lock = mFolder / native(stem + ".lock");
            if (!regular(lock, kind::REGULAR_FILE)) {
                continue;
            }
            auto held = core::file_lock::try_acquire(lock, core::file_lock_open::EXISTING);
            if (!held.has_value() || !held.value().held()) {
                continue;
            }
            const auto record = read_copy(entry.path);
            if (!record.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Cannot read '{}'. {}", text(entry.path), record.get_error().message());
                continue;
            }
            const auto data = header(record.value());
            if (!data.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Keeping '{}'. {}", text(entry.path), data.get_error().message());
                continue;
            }
            const auto info = data.value().root();
            const auto owner = info["project"].as_string();
            if (owner != mProjectFile && other_file(mProject / native(owner), mProject / native(mProjectFile))) {
                // Another project in the same folder. When its file is gone, this project was renamed since, and
                // nobody else would offer the copy.
                continue;
            }
            if (info["computer"].as_string() != mComputer) {
                // The lock doesn't tell whether another computer still works on a shared folder.
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "Keeping '{}'. These unsaved changes to '{}' are from another computer, or from before this one got "
                  "its name.",
                  text(entry.path), info[info["path"].as_string().empty() ? "name" : "path"].as_string()
                );
                continue;
            }
            slot item = {};
            item.file = entry.path;
            item.lock = std::move(held).value();
            item.checksum = digest(record.value());
            item.details.prefab = info["kind"].as_string() == "prefab";
            item.details.name = info["name"].as_string();
            item.details.path = info["path"].as_string();
            item.details.time = info["time"].as_string();
            item.details.sourceHash = info["source"].as_string();
            item.details.asset = info["asset"].as_string();
            item.details.metaHash = info["metaHash"].as_string();
            item.details.size = payload(record.value()).size();
            item.details.format = format_of(payload(record.value()));
            mOffers.push_back(std::move(item));
        }
        std::ranges::sort(mOffers, {}, [](const slot &item) { return item.details.time; });
    }

    void scene_autosave::warn(std::string_view problem) {
        if (!mWarned) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Could not update the recovery copy. {} Use Save to keep your work.", problem);
            mWarned = true;
        }
    }

    void scene_autosave::finish(editor_context &context) {
        if (!mWrite) {
            return;
        }
        if (mHandle.is_valid()) {
            context.engine_context().jobs->wait(mHandle);
            mHandle = {};
        }
        if (mWrite->error.empty()) {
            mActive.checksum = std::move(mWrite->checksum);
            mWarned = false;
        } else {
            warn(mWrite->error);
            mCaptured = 0;
        }
        mWrite.reset();
    }

    scene_autosave &scene_autosave::writer_for(u64 token) {
        auto &writer = mDrafts[token];
        if (!writer) {
            writer.reset(new scene_autosave());
            writer->mProject = mProject;
            writer->mFolder = mFolder;
            writer->mComputer = mComputer;
            writer->mProjectFile = mProjectFile;
        }
        return *writer;
    }

    void scene_autosave::retire_draft(editor_context &context, u64 token) {
        const auto row = mDrafts.find(token);
        if (row != mDrafts.end()) {
            row->second->finish(context);
            row->second->retire();
            mDrafts.erase(row);
        }
    }

    void scene_autosave::tick_drafts(editor_context &context) {
        for (const auto &view : context.mPrefabViews) {
            if (!view->dirty) {
                retire_draft(context, view->token);
                continue;
            }
            auto &copy = writer_for(view->token);
            if (copy.mWrite && copy.mHandle.is_valid() && !copy.mHandle.is_complete()) {
                continue;
            }
            copy.finish(context);
            if (!copy.mActive.checksum.empty() && copy.mCaptured == view->revision &&
                copy.mCapturedPath == view->sourcePath) {
                continue;
            }
            const auto now = context.imports().clock().now_seconds();
            if (!copy.mScheduled) {
                copy.mScheduled = true;
                copy.mDue = now + INTERVAL_SECONDS;
            }
            if (now < copy.mDue || view->history.has_open_transaction() || mDragging) {
                continue;
            }
            copy.mDue = now + INTERVAL_SECONDS;
            const auto saved = copy.capture_draft(context, *view);
            if (!saved.has_value()) {
                copy.warn(saved.get_error().message());
            }
        }
    }

    namespace {
        std::string dependencies_of(const scene::prefab_draft &draft) {
            std::vector<std::string> rows = {};
            for (const auto &version : draft.kept.joinedWith) {
                rows.push_back(std::format("{}:{}", version.prefab.to_string(),
                  version.tree ? version.tree->madeFrom : 0));
            }
            std::ranges::sort(rows);
            std::string joined = {};
            for (const auto &row : rows) {
                joined += row + "\n";
            }
            return joined;
        }
    }

    core::result<void> scene_autosave::capture_draft(editor_context &context, const prefab_view &view) {
        if (mComputer.empty()) {
            return io_error("This computer could not be identified.");
        }
        // The kept versions are the ones displayed, including in a parked outer document.
        CONJURE_TRY_ASSIGN(auto copy, scene::write_prefab_draft(view.scene, view.draft, {}));
        const auto info = core::json::object({
          {"version", 1}, {"computer", mComputer}, {"project", mProjectFile}, {"kind", "prefab"},
          {"time", audit_log::format_time(std::chrono::system_clock::now())},
          {"name", view.name}, {"source", view.separate ? std::string{} : digest(view.draft.bytes)},
          {"asset", view.id.to_string()}, {"path", view.sourcePath}, {"dependencies", dependencies_of(copy)}
        });
        return store(context, info.to_string(), std::move(copy.bytes), view.revision, view.sourcePath);
    }

    void scene_autosave::tick(editor_context &context, bool beforePlay) {
        if (!context.mPrefabViews.empty() && !context.editing_prefab()) {
            tick_drafts(context);
        }
        if (mWrite) {
            if (!beforePlay && mHandle.is_valid() && !mHandle.is_complete()) {
                return;
            }
            finish(context);
        }
        if (!context.has_scene() || !context.play().is_editing()) {
            return;
        }
        if (!context.scene_dirty()) {
            drop_copy();
            return;
        }
        if (!beforePlay && mDragging) {
            return;
        }
        if (captured(context)) {
            return;
        }
        const auto now = context.imports().clock().now_seconds();
        if (!mScheduled) {
            mDue = now + INTERVAL_SECONDS;
            mScheduled = true;
        }
        // A connected program can keep a group of changes open for as long as it likes. The copy waits one more
        // interval for its end. Half a group is better than no copy.
        const auto due = context.undo().has_open_transaction() ? mDue + INTERVAL_SECONDS : mDue;
        if (!beforePlay && now < due) {
            return;
        }
        mDue = now + INTERVAL_SECONDS;
        const auto result = capture(context);
        if (!result.has_value()) {
            warn(result.get_error().message());
        }
        if (beforePlay) {
            // The game may crash the editor as it starts, so the copy is on disk before any of its code runs.
            finish(context);
        }
    }

    bool scene_autosave::captured(const editor_context &context) const noexcept {
        return mCaptured == context.scene_edits() && mCapturedPath == context.scene_path() &&
          !mActive.checksum.empty();
    }

    core::result<void> scene_autosave::capture(editor_context &context) {
        if (mComputer.empty()) {
            return io_error("This computer could not be identified.");
        }
        // A copy: what the scene keeps beside its entities stays as it is, the saved file has not changed.
        CONJURE_TRY_ASSIGN(std::string sceneText, context.write_scene());
        const auto info = core::json::object({
          {"version", 1}, {"computer", mComputer}, {"project", mProjectFile},
          {"time", audit_log::format_time(std::chrono::system_clock::now())},
          {"name", context.scene().name()}, {"source", mSourceHash},
          {"asset", mActive.details.asset}, {"metaHash", mActive.details.metaHash},
          {"path", context.scene_path().empty() ? mOriginal : context.scene_path()}
        });
        return store(context, info.to_string(), std::move(sceneText), context.scene_edits(), context.scene_path());
    }

    core::result<void> scene_autosave::store(
      editor_context &context,
      std::string metadata,
      std::string bytes,
      u64 revision,
      const std::string &path
    ) {
        if (mActive.lock.held() && absent(mActive.lock.path())) {
            // Somebody emptied the folder, which only Windows prevents for a file in use. Without its name the lock
            // protects nothing, so the copy starts again under a new one.
            (void) remove(mActive);
            mActive.lock.release();
            mActive.checksum.clear();
        }
        if (!mActive.lock.held()) {
            const auto parent = mFolder.parent_path();
            if (absent(parent)) {
                CONJURE_TRY(make_state_folder(mProject));
            }
            if (!regular(parent, kind::DIRECTORY)) {
                return io_error("The project's .conjure folder is unavailable.");
            }
            if (absent(mFolder)) {
                CONJURE_TRY(vfs::create_native_directory(mFolder));
            }
            if (!safe_folder(mFolder)) {
                return io_error("The autosave folder is unavailable.");
            }
            const auto id = core::uuid::generate().to_string();
            const auto lock = mFolder / native(id + ".lock");
            if (!absent(lock)) {
                return io_error("The recovery name is already taken.");
            }
            CONJURE_TRY_ASSIGN(auto held, core::file_lock::try_acquire(lock, core::file_lock_open::CREATE));
            if (!held.held()) {
                return io_error("The recovery file is in use.");
            }
            mActive.file = mFolder / native(id + std::string(EXTENSION));
            mActive.lock = std::move(held);
        }
        mWrite = std::make_shared<write_result>();
        auto write = [file = mActive.file, prior = mActive.checksum, result = mWrite,
                      metadata = std::move(metadata), scene = std::move(bytes)]() {
            auto record = metadata + "\n" + scene;
            record.insert(0, digest(record) + "\n");
            const auto saved = write_copy(file, prior, record);
            if (!saved.has_value()) {
                result->error = saved.get_error().message();
            } else {
                result->checksum = digest(record);
            }
        };
        mCaptured = revision;
        mCapturedPath = path;
        if (auto *jobs = context.engine_context().jobs) {
            mHandle = jobs->schedule(std::move(write), core::jobs::job_priority::LOW);
        } else {
            write();
        }
        return core::status::success();
    }

    core::result<void> scene_autosave::remove(slot &record) {
        if (!record.lock.held()) {
            return core::status::success();
        }
        // What somebody deleted from outside needs no removing.
        if (!absent(mFolder) && !safe_folder(mFolder)) {
            return io_error("The folder for recovery copies changed.");
        }
        if (!record.checksum.empty() && !absent(record.file)) {
            CONJURE_TRY(verify_copy(record.file, record.checksum));
            CONJURE_TRY(vfs::remove_native_entry_below(
              mProject, record.file.lexically_relative(mProject), vfs::native_cleanup::ENTRY
            ));
        }
        if (absent(record.lock.path())) {
            record.lock.release();
            return core::status::success();
        }
        return record.lock.release_and_remove();
    }

    void scene_autosave::retire() {
        const auto removed = remove(mActive);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "Could not retire '{}'. {}", text(mActive.file), removed.get_error().message()
            );
        }
        mActive = {};
        mScheduled = false;
        mWarned = false;
        mRecovered = false;
        mCaptured = 0;
        mCapturedPath.clear();
    }

    void scene_autosave::drop_copy() {
        if (mActive.lock.held() && !mRecovered) {
            auto details = std::move(mActive.details);
            retire();
            mActive.details = std::move(details);
        }
        mScheduled = false;
    }

    void scene_autosave::reset_scene(editor_context &context) {
        finish(context);
        retire();
        mOriginal = context.scene_path();
        mSourceHash = source_hash(context, mOriginal);
        if (!mSourceHash.empty()) {
            remember_owner(context, mActive.details);
        }
    }

    void scene_autosave::source_rewritten(
      std::string_view path, std::string_view before, std::string_view after
    ) {
        // Another program's earlier change stays one.
        if (path == mOriginal && digest(before) == mSourceHash) {
            mSourceHash = digest(after);
            // The copy on disk still has the old hash. Without a new one it would not find its file after a crash.
            mCaptured = 0;
        }
    }

    void scene_autosave::source_moved(const std::string &path) {
        mOriginal = path;
    }

    void scene_autosave::later() {
        if (!mOffers.empty()) {
            mOffers.pop_back();
        }
    }

    core::result<void> scene_autosave::discard_copy() {
        if (!mOffers.empty()) {
            CONJURE_TRY(remove(mOffers.back()));
            later();
        }
        return core::status::success();
    }

    core::result<void> scene_autosave::can_replace_scene(editor_context &context) {
        // A connected program can do both while the question is up.
        if (!context.play().is_editing()) {
            return support::invalid_args("Stop the game first.");
        }
        if (context.undo().has_open_transaction()) {
            return support::invalid_args("A connected program is still changing the scene. Try again in a moment.");
        }
        return core::status::success();
    }

    core::result<void> scene_autosave::leave_copy(
      editor_context &context, const std::function<core::result<void>()> &openSaved
    ) {
        // Neither the scene of a running game nor half a change may get into the copy.
        CONJURE_TRY(can_replace_scene(context));
        finish(context);
        if (!context.scene_dirty()) {
            return openSaved();
        }
        if (!captured(context) || absent(mActive.file) || absent(mActive.lock.path())) {
            CONJURE_TRY(capture(context));
            const auto write = mWrite;      // finish() only logs a failure
            finish(context);
            if (!write->error.empty()) {
                return io_error(write->error);
            }
        }
        CONJURE_TRY(unchanged_copy(mActive.file, mActive.checksum));

        // Opening a scene removes the copy of the one before it, so this copy is put aside meanwhile. Its files stay
        // when 'kept' goes. Only the lock is released.
        auto kept = std::exchange(mActive, {});
        const auto opened = openSaved();
        if (!opened.has_value()) {
            mActive = std::move(kept);
        }
        return opened;
    }

    core::result<void> scene_autosave::save_copy(editor_context &context, std::string &path) {
        if (mOffers.empty()) {
            return support::invalid_args("The recovery copy is no longer there.");
        }
        if (mOffers.back().details.prefab) {
            return support::invalid_args("Open the recovered prefab before saving a copy.");
        }
        if (!scene_path(path)) {
            return support::invalid_args("Choose a scene name under Assets.");
        }
        if (core::str::iequals(path, context.scene_path())) {
            // Its file may be gone, but the next Save of the open scene goes there.
            return support::invalid_args("The open scene has this name. Choose another name.");
        }
        auto &item = mOffers.back();
        CONJURE_TRY_ASSIGN(const auto record, unchanged_copy(item.file, item.checksum));
        CONJURE_TRY(store_recovered(context, path, item.details.path, item.details, payload(record)));
        support::register_scene_file(context, path);
        const auto removed = remove(item);
        if (!removed.has_value()) {
            // The scene is saved. The worst that can follow is that the copy is offered once more.
            CONJURE_LOG_WARN(LOG_EDITOR, "Could not remove '{}'. {}", text(item.file), removed.get_error().message());
        }
        later();
        return core::status::success();
    }

    std::string scene_autosave::size_text(editor_context &context, const recovery &copy) {
        const auto size = spoken_size(copy.size);
        if (!scene_path(copy.path)) {
            return size;    // never saved
        }
        const auto saved = context.filesystem().read_text_file(copy.path);
        if (!saved.has_value()) {
            return size;
        }
        const u64 format = format_of(saved.value());
        if (copy.format != 0 && format != 0 && copy.format != format) {
            // The two say the same things in different ways, so their sizes compare nothing.
            return size;
        }
        const auto before = saved_size(context, copy.path, saved.value());
        if (copy.size == before) {
            return std::format("{}, the same as the saved file", size);
        }
        const bool more = copy.size > before;
        return std::format(
          "{}, {} {} than the saved file",
          size, spoken_size(more ? copy.size - before : before - copy.size), more ? "more" : "less"
        );
    }

    bool scene_autosave::untouched(const editor_context &context) const noexcept {
        return context.scene_generation() == mFirstScene && context.scene_edits() == mFirstEdits;
    }

    core::result<void> scene_autosave::recover_draft(editor_context &context) {
        auto &item = mOffers.back();
        CONJURE_TRY_ASSIGN(const auto record, unchanged_copy(item.file, item.checksum));
        CONJURE_TRY_ASSIGN(const auto info, header(record));
        const auto id = core::uuid::parse(item.details.asset);
        if (!id || id->is_null() || !core::str::iends_with(item.details.path, ".prefab.json") ||
            !info.root()["dependencies"].is_string()) {
            return io_error("The prefab recovery information is incomplete.");
        }
        CONJURE_TRY_ASSIGN(auto draft, support::recover_prefab_draft(
          context, *id, std::string(payload(record)), item.details.path
        ));
        const auto disk = support::open_prefab_draft(context, *id);
        const bool same = disk.has_value() && digest(disk.value().bytes) == item.details.sourceHash &&
          dependencies_of(draft) == info.root()["dependencies"].as_string();
        if (same) {
            // Compare future writes with the source, never with the unsaved snapshot.
            draft.bytes = disk.value().bytes;
            draft.normalised = disk.value().normalised;
        }
        CONJURE_TRY_ASSIGN(auto view, support::prepare_view(context, std::move(draft), item.details.path));
        view->dirty = true;
        view->humanEdits = true;
        view->history.forget_save_point();
        view->separate = !same || view->fromModel || !view->writable;
        view->conflict = view->separate;
        if (view->separate) {
            // The recovered document is a private copy. Its only exit to disk is a different asset.
            view->fromModel = false;
            view->writable = true;
        }
        CONJURE_TRY(context.enter_prefab(view));
        auto &writer = writer_for(view->token);
        writer.mActive = std::move(item);
        mOffers.pop_back();
        return core::status::success();
    }

    core::result<void> scene_autosave::open_copy(editor_context &context) {
        // A copy opened while the editor quits would count as the scene that was open, and be removed with it.
        if (mOffers.empty() || context.engine().is_quit_requested()) {
            return support::invalid_args("The recovery copy cannot be opened now.");
        }
        const bool prefab = mOffers.back().details.prefab;
        if ((!prefab && context.scene_dirty()) || context.viewed_prefab() || !context.play().is_editing() ||
            !context.undo().prepare_local_change() || !context.pending_import_files().empty() ||
            !context.pending_list_question().empty() || context.imports().running() ||
            (context.host() && context.host()->has_pending_project_open())) {
            return support::invalid_args("Finish the current edit before opening the recovery copy.");
        }
        if (prefab) {
            return recover_draft(context);
        }
        auto &item = mOffers.back();
        CONJURE_TRY_ASSIGN(const auto record, unchanged_copy(item.file, item.checksum));
        const auto &details = item.details;
        const bool matches = !details.sourceHash.empty() && source_hash(context, details.path) == details.sourceHash;
        vfs::memory_file_system files;
        CONJURE_TRY(files.write_text_file("copy.scene.json", payload(record)));
        // A copy from before prefabs stayed connected is tied to the prefabs of its copies, as scene.open ties a
        // scene: the recovered scene works and is saved as one of today.
        CONJURE_TRY(context.scene_manager().load_file(
          files,
          "copy.scene.json",
          scene::load_mode::REPLACE,
          scene::older_scenes::TIED
        ));
        set_loaded_path(context, matches ? details.path : "");
        context.undo().start_new();
        context.selection().clear();
        context.set_scene_state(true, matches ? details.path : "");
        context.set_scene_dirty(true);
        mOriginal = details.path;
        mSourceHash = matches ? details.sourceHash : "";
        mRecovered = true;
        mCaptured = context.scene_edits();
        mCapturedPath = context.scene_path();
        mActive = std::move(item);
        mOffers.pop_back();
        context.events().emit(editor_event::SCENE_LOADED, core::json::object({
          {"path", context.scene_path()}, {"name", std::string(context.scene().name())}
        }));
        return core::status::success();
    }

    core::result<void> scene_autosave::save_recovered(editor_context &context, std::string &path) {
        if (!scene_path(path)) {
            return support::invalid_args("Choose a scene name under Assets.");
        }
        std::shared_ptr<const scene::scene_text> kept = nullptr;
        CONJURE_TRY_ASSIGN(const std::string scene, context.write_scene(&kept));
        // The file is the person's from here on, as after any other Save (editor_context::note_scene_saved).
        const auto noted = [&context, &scene](std::string_view at) {
            const std::span<const std::byte> bytes = std::as_bytes(std::span(scene));
            context.note_scene_saved(at, core::hash::fnv1a64(bytes), bytes.size());
        };
        if (path != context.scene_path()) {
            CONJURE_TRY(store_recovered(context, path, mOriginal, mActive.details, scene));
            context.keep_scene_text(std::move(kept));
            noted(path);
            return core::status::success();
        }
        CONJURE_TRY(support::prepare_asset_write(context, path));
        if (mSourceHash.empty() || source_hash(context, path) != mSourceHash) {
            mOriginal = path;
            mSourceHash.clear();
            context.set_scene_path({});
            context.set_scene_dirty(true);
            return io_error("The original is missing or changed. Use Save As to keep the recovered scene.");
        }
        CONJURE_TRY(context.filesystem().write_file_atomic(path, std::as_bytes(std::span(scene))));
        context.keep_scene_text(std::move(kept));
        noted(path);
        return core::status::success();
    }

}   // namespace conjure::editor
