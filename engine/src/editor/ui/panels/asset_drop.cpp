#include "editor/ui/panels/asset_drop.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
#endif

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view ASSETS_SCHEME = "assets://";

        /// <summary>
        /// A path in the native form, UTF-8 (backslashes on Windows: an extended-length path keeps working only so).
        /// </summary>
        [[nodiscard]] std::string native_utf8(const std::filesystem::path &path) {
            const std::u8string text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        /// <summary>
        /// Names a drop leaves out: hidden names (".git", ".DS_Store") and the system's litter.
        /// </summary>
        [[nodiscard]] bool left_out_name(std::string_view leaf) noexcept {
            return leaf.starts_with('.') || core::str::iequals(leaf, "Thumbs.db") ||
              core::str::iequals(leaf, "desktop.ini");
        }

        /// <summary>
        /// The project's assets folder as canonical_path gives it (the on-disk spelling), empty on an error.
        /// </summary>
        [[nodiscard]] std::filesystem::path canonical_assets(editor_context &context) {
            std::error_code error = {};
            std::filesystem::path assets = core::canonical_path(context.project()->assets_directory(), error);
            return error ? std::filesystem::path() : assets;
        }

        /// <summary>
        /// 'path' relative to the canonical assets folder ('/'-separated, "" for the folder itself), or nullopt when
        /// it lies outside it (or cannot be resolved).
        /// </summary>
        [[nodiscard]] std::optional<std::string> inside_assets(
          const std::filesystem::path &assets,
          const std::filesystem::path &path
        ) {
            if (assets.empty()) {
                return std::nullopt;
            }
            std::error_code error = {};
            const std::filesystem::path canonical = core::canonical_path(path, error);
            if (error) {
                return std::nullopt;
            }
            const std::filesystem::path relative = canonical.lexically_relative(assets);
            if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
                return std::nullopt;
            }
            if (relative == ".") {
                return std::string();
            }
            return support::utf8_from_path(relative);
        }

        /// <summary>
        /// A folder under assets:// ('/'-separated, "" for the root) as the disk spells the part of it that exists
        /// (canonical_path, as asset.import's in-project rule resolves paths): "sprites/new" for "Sprites/new"
        /// when assets/sprites is there. The given spelling on an error or a path that would leave the folder.
        /// </summary>
        [[nodiscard]] std::string on_disk_spelling(const std::filesystem::path &assets, const std::string &relative) {
            if (assets.empty() || relative.empty()) {
                return relative;
            }
            std::error_code error = {};
            const std::filesystem::path resolved =
              core::canonical_path(assets / support::path_from_utf8(relative), error);
            if (error) {
                return relative;
            }
            const std::filesystem::path spelled = resolved.lexically_relative(assets);
            if (spelled.empty() || spelled == "." || spelled.is_absolute() || *spelled.begin() == "..") {
                return relative;
            }
            return support::utf8_from_path(spelled);
        }

        /// <summary>
        /// "a/b/c.png" -> "a/b"; "c.png" -> "".
        /// </summary>
        [[nodiscard]] std::string parent_of(std::string_view relative) {
            const usize slash = relative.rfind('/');
            return slash == std::string_view::npos ? std::string() : std::string(relative.substr(0, slash));
        }

        /// <summary>
        /// 'name' in 'folder' ("" for the top of assets://).
        /// </summary>
        [[nodiscard]] std::string in_folder(std::string_view folder, std::string_view name) {
            return folder.empty() ? std::string(name) : std::format("{}/{}", folder, name);
        }

        /// <summary>
        /// "a/b/c.png" -> "c.png".
        /// </summary>
        [[nodiscard]] std::string_view leaf_of(std::string_view relative) noexcept {
            const usize slash = relative.rfind('/');
            return slash == std::string_view::npos ? relative : relative.substr(slash + 1);
        }

        /// <summary>
        /// "10,000" for 10000: counts in the question's sentences.
        /// </summary>
        [[nodiscard]] std::string grouped(usize value) {
            std::string digits = std::to_string(value);
            for (usize index = digits.size(); index > 3; index -= 3) {
                digits.insert(index - 3, 1, ',');
            }
            return digits;
        }

        [[nodiscard]] std::string plural(usize count, std::string_view one, std::string_view many) {
            return std::format("{} {}", grouped(count), count == 1 ? one : many);
        }

        /// <summary>
        /// One file a folder walk found: where it is on disk (the walk's form and the form that reads it) and where
        /// under the folder's destination it goes.
        /// </summary>
        struct found_file {
            std::filesystem::path disk = {};
            std::string source = "";
            std::string relative = "";      // under the destination root, '/'-separated
            bool inPlace = false;
        };

        /// <summary>
        /// The planner's WARN for the dropped files left out because their names are taken ('firstTaken' the first).
        /// </summary>
        void log_taken(usize taken, std::string_view firstTaken) {
            if (taken == 1) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "ui: '{}' already exists in the project or in this drop, so the dropped file is not imported (a drop "
                  "never overwrites)",
                  firstTaken
                );
                return;
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "ui: {} of the dropped files are not imported: '{}' and others already exist in the project or in this "
              "drop (a drop never overwrites)",
              taken,
              firstTaken
            );
        }

        /// <summary>
        /// Pushes a finished import as one undo step. While playing, the files outlive the session: the play controller
        /// pushes them at Stop, with every other file edit of the session.
        /// </summary>
        void push_import(editor_context &context, undo_entry entry) {
            undo_stack &stack = context.undo();
            if (!stack.frozen()) {
                // Each file and folder was made on its own: an undo goes on past one that cannot be removed.
                entry.independent = true;
                (void) context.push_undo_step(std::move(entry));
                return;
            }
            for (usize index = 0; index < entry.undo.size() && index < entry.redo.size(); ++index) {
                context.play().keep_file_edit("asset.import", entry.redo[index], entry.undo[index]);
            }
        }

        /// <summary>
        /// The size of the file at 'path', 0 when it cannot be read (its import says why).
        /// </summary>
        [[nodiscard]] u64 size_of(const std::filesystem::path &path) {
            std::error_code error = {};
            const std::uintmax_t size = std::filesystem::file_size(core::native_path(path), error);
            return error ? 0 : static_cast<u64>(size);
        }

        /// <summary>
        /// Walks the dropped folder 'folder' (one listing at a time, links not followed) into 'out', each file under
        /// 'prefix' ("" for the root of assets://), and each folder it could list into 'outFolders'. Stops once
        /// 'found', or the folders, pass 'fileCap'.
        /// </summary>
        void walk_folder(
          const std::filesystem::path &folder,
          const std::string &prefix,
          bool inPlace,
          usize fileCap,
          usize &found,
          drop_plan &plan,
          std::vector<found_file> &out,
          std::vector<std::string> &outFolders
        ) {
            // Reads go through a read-only file system rooted at the folder: its paths take the extended-length form
            // where a long path needs it.
            const core::vfs::native_file_system reader(folder, true);
            std::vector<std::pair<std::filesystem::path, std::string>> pending = {{folder, std::string()}};
            while (!pending.empty() && !plan.stopped) {
                const auto [directory, relative] = std::move(pending.back());
                pending.pop_back();
                core::result<std::vector<core::vfs::native_entry>> listed = core::vfs::list_native_directory(directory);
                if (!listed.has_value()) {
                    const std::string shown = support::utf8_from_path(directory);
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "ui: the dropped folder '{}' cannot be read and is left out: {}",
                      shown,
                      listed.get_error().message()
                    );
                    plan.unreadable.push_back(shown);
                    plan.reported = true;
                    continue;
                }
                if (const std::string made = relative.empty() ? prefix : in_folder(prefix, relative);
                    !inPlace && !made.empty()) {
                    outFolders.push_back(made);
                    if (outFolders.size() > fileCap) {
                        plan.stopped = true;
                        break;
                    }
                }
                std::vector<core::vfs::native_entry> entries = std::move(listed).value();
                // A steady order, whatever order the system lists the folder in.
                std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
                    return left.path.filename() < right.path.filename();
                });
                for (const core::vfs::native_entry &entry : entries) {
                    const std::string leaf = support::utf8_from_path(entry.path.filename());
                    if (left_out_name(leaf)) {
                        continue;
                    }
                    const std::string child = relative.empty() ? leaf : relative + "/" + leaf;
                    bool isFile = entry.kind == core::vfs::native_entry_kind::REGULAR_FILE;
                    if (entry.kind == core::vfs::native_entry_kind::DIRECTORY) {
                        pending.emplace_back(entry.path, child);
                        continue;
                    }
                    if (entry.kind == core::vfs::native_entry_kind::LINK) {
                        // A link to a folder is never followed (it can lead anywhere, the drop itself included); a
                        // link to a file is copied as the file it names.
                        std::error_code error = {};
                        if (std::filesystem::is_directory(core::native_path(entry.path), error)) {
                            plan.folderLinks.push_back(support::utf8_from_path(entry.path));
                            plan.reported = true;
                            CONJURE_LOG_WARN(
                              LOG_EDITOR,
                              "ui: the dropped folder link '{}' is left out: links are not followed",
                              support::utf8_from_path(entry.path)
                            );
                            continue;
                        }
                        isFile = std::filesystem::is_regular_file(core::native_path(entry.path), error);
                    }
                    // Sidecars stay behind: each import writes the .meta of its own copy.
                    if (!isFile || assets::is_meta_path(leaf)) {
                        continue;
                    }
                    if (++found > fileCap) {
                        plan.stopped = true;
                        break;
                    }
                    found_file file = {};
                    const core::result<std::filesystem::path> readable = reader.to_native(child);
                    // The usual form where it names the file too: the import's messages and the audit log show it.
                    const bool usual = !readable.has_value() || core::native_path(entry.path) == readable.value();
                    file.disk = usual ? entry.path : readable.value();
                    file.source = native_utf8(file.disk);
                    file.relative = prefix.empty() ? child : prefix + "/" + child;
                    file.inPlace = inPlace;
                    out.push_back(std::move(file));
                }
            }
        }
    }

    u32 import_rank(std::string_view path) noexcept {
        if (core::str::iends_with(path, ".uiregistry.json")) {
            return 3;
        }
        if (core::str::iends_with(path, ".ui.json")) {
            return 2;
        }
        if (core::str::iends_with(path, ".gltf") || core::str::iends_with(path, ".glb") ||
            core::str::iends_with(path, ".font.json")) {
            return 1;
        }
        return 0;
    }

    std::string import_label(usize count) {
        return std::format("Import {} file{}", count, count == 1 ? "" : "s");
    }

    std::string folders_label(std::span<const std::string> folders) {
        return folders.size() == 1 ? std::format("Create folder '{}'", folders.front()) :
          std::format("Create {} folders", folders.size());
    }

    std::string spelled_asset_path(editor_context &context, std::string_view path) {
        const std::string_view scheme = path.starts_with(ASSETS_SCHEME) ? ASSETS_SCHEME : std::string_view();
        path.remove_prefix(scheme.size());
        const std::filesystem::path typed = support::path_from_utf8(path);
        if (path.empty() || context.project() == nullptr || path.find("://") != std::string_view::npos ||
            typed.is_absolute() || typed.has_root_name()) {
            return std::string(scheme) + std::string(path);
        }
        return std::string(scheme) + on_disk_spelling(canonical_assets(context), support::utf8_from_path(typed));
    }

    std::optional<std::string> import_destination(
      editor_context &context,
      std::string_view source,
      std::string_view folder
    ) {
        if (folder.empty() || context.project() == nullptr || source.find("://") != std::string_view::npos) {
            return std::nullopt;
        }
        const std::filesystem::path path = support::path_from_utf8(source);
        const std::string name = support::utf8_from_path(path.filename());
        if (name.empty()) {
            return std::nullopt;
        }
        if (path.is_absolute()) {
            const std::optional<std::string> inside = inside_assets(canonical_assets(context), path);
            if (inside.has_value() && !inside->empty()) {
                return std::nullopt;
            }
        } else if (context.filesystem().exists(std::string(ASSETS_SCHEME) + support::utf8_from_path(path))) {
            return std::nullopt;
        }
        return in_folder(folder, name);
    }

    core::json::document default_import_value(std::string_view importer, std::string_view key) {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (importer == renderer::GLTF_IMPORTER_ID && key == "collision") {
            return core::json::init_value("exact").to_document();
        }
#else
        (void) importer;
        (void) key;
#endif
        return core::json::init_value(nullptr).to_document();
    }

    void seed_model_collision(editor_context &context, core::json::document &args) {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto source = args.root()["source"].as_string();
        const auto *database = context.asset_database();
        if (database == nullptr || context.project() == nullptr || args.root().contains("options") ||
          args.root().contains("importer") || source.find("://") != std::string_view::npos ||
          (!core::str::iends_with(source, ".gltf") && !core::str::iends_with(source, ".glb"))) {
            return;
        }
        // Follow asset.import's in-place rule. A missing record or an orphaned sidecar still
        // belongs to the old model. Leave recovery and its existing settings to the database.
        const auto file = support::path_from_utf8(source);
        const auto destination = args.root()["destination"].as_string();
        if (file.is_absolute()) {
            if (destination.empty() && inside_assets(canonical_assets(context), file).has_value()) {
                return;
            }
        } else if (context.filesystem().exists(std::string(ASSETS_SCHEME) + support::utf8_from_path(file))) {
            return;
        }
        std::string path = destination.empty() ? support::utf8_from_path(file.filename()) : std::string(destination);
        if (!path.starts_with(ASSETS_SCHEME)) {
            path.insert(0, ASSETS_SCHEME);
        }
        if (!database->find_by_path(path) && !context.filesystem().exists(path) &&
          !context.filesystem().exists(assets::meta_path_of(path))) {
            args.set("options", core::json::object({
              {"collision", default_import_value(renderer::GLTF_IMPORTER_ID, "collision")}
            }));
        }
#else
        (void) context;
        (void) args;
#endif
    }

    drop_plan plan_drop(
      editor_context &context,
      std::span<const std::string> paths,
      usize fileCap,
      std::string_view folder
    ) {
        drop_plan plan = {};
        plan.folder = std::string(folder);
        if (context.project() == nullptr) {
            return plan;
        }
        const std::filesystem::path assets = canonical_assets(context);
        std::error_code spaceError = {};
        const std::filesystem::space_info space = std::filesystem::space(
          core::native_path(context.project()->assets_directory()),
          spaceError
        );
        if (!spaceError) {
            plan.freeBytes = static_cast<u64>(space.available);
        }

        if (paths.size() == 1) {
            const std::filesystem::path path = support::path_from_utf8(paths.front());
            std::error_code error = {};
            if (!std::filesystem::is_directory(core::native_path(path), error)) {
                // One file alone: asset.import as a typed path, which refuses what it cannot import with its reason.
                drop_file file = {};
                file.source = paths.front();
                const std::optional<std::string> inside = inside_assets(assets, path);
                file.inPlace = inside.has_value() && !inside->empty();
                file.assetPath = std::string(ASSETS_SCHEME) +
                  (file.inPlace ? *inside : in_folder(folder, support::utf8_from_path(path.filename())));
                if (!file.inPlace && context.filesystem().exists(file.assetPath)) {
                    // A taken name is left out, as in a folder: nothing to copy, no question, no hint, no space.
                    plan.taken = 1;
                    plan.takenNames.push_back(file.assetPath);
                    plan.reported = true;
                    log_taken(plan.taken, file.assetPath);
                    return plan;
                }
                file.size = size_of(path);
                file.rank = import_rank(file.assetPath);
                plan.bytes = file.size;
                if (!file.inPlace) {
                    plan.copied = 1;
                    plan.copiedBytes = file.size;
                }
                plan.files.push_back(std::move(file));
                plan.single = true;
                return plan;
            }
        }

        std::vector<found_file> found = {};
        std::vector<std::string> foundFolders = {};
        usize count = 0;
        for (const std::string &dropped : paths) {
            if (plan.stopped) {
                break;
            }
            const std::filesystem::path path = support::path_from_utf8(dropped);
            std::error_code error = {};
            if (std::filesystem::is_directory(core::native_path(path), error)) {
                // A dropped drive root has no name: its files keep only their layout.
                const std::filesystem::path source = path.has_filename() ? path : path.parent_path();
                const std::optional<std::string> inside = inside_assets(assets, source);
                std::string prefix = inside.value_or(std::string(folder));
                if (const std::string name = support::utf8_from_path(source.filename());
                    !inside.has_value() && !name.empty()) {
                    prefix = in_folder(folder, name);
                }
                walk_folder(source, prefix, inside.has_value(), fileCap, count, plan, found, foundFolders);
                continue;
            }
            if (!std::filesystem::is_regular_file(core::native_path(path), error)) {
                plan.unavailable.emplace_back(dropped);
                CONJURE_LOG_WARN(LOG_EDITOR, "ui: the dropped '{}' is neither a file nor a folder", dropped);
                plan.reported = true;
                continue;
            }
            // As in a folder: the system's litter and hidden names stay behind, and so do sidecars.
            const std::string name = support::utf8_from_path(path.filename());
            if (left_out_name(name) || assets::is_meta_path(name)) {
                continue;
            }
            if (++count > fileCap) {
                plan.stopped = true;
                break;
            }
            // Loose files dropped together land in the open folder, as one alone does.
            found_file file = {};
            file.disk = path;
            file.source = dropped;
            const std::optional<std::string> inside = inside_assets(assets, path);
            file.inPlace = inside.has_value() && !inside->empty();
            file.relative = file.inPlace ? *inside : in_folder(folder, name);
            found.push_back(std::move(file));
        }

        // Each destination folder spelled as the disk spells what of it exists, worked out once per folder.
        std::map<std::string, std::string> spelledFolders = {};
        std::set<std::string> knownFolders = {};
        std::set<std::string> destinations = {};
        std::string firstTaken = "";
        const auto spelled_folder = [&](const std::string &folderPath) -> const std::string & {
            auto spelled = spelledFolders.find(folderPath);
            if (spelled == spelledFolders.end()) {
                spelled = spelledFolders.emplace(folderPath, on_disk_spelling(assets, folderPath)).first;
            }
            return spelled->second;
        };
        // A folder that is not there yet, and those above it, outermost first.
        const auto need_folder = [&](const std::string &spelled) {
            std::string level = "";
            for (const std::string_view part : core::str::split(spelled, '/', false)) {
                level = level.empty() ? std::string(part) : std::format("{}/{}", level, part);
                const std::string levelPath = std::string(ASSETS_SCHEME) + level;
                if (knownFolders.insert(levelPath).second && !context.filesystem().exists(levelPath)) {
                    plan.newFolders.push_back(levelPath);
                }
            }
        };
        const auto leave_unnamable = [&plan](std::string path) {
            // '#' starts a sub-asset's name in an asset path: a file there could be copied, never registered.
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "ui: the dropped '{}' is left out: an asset's path cannot hold '#', so rename it",
              path
            );
            plan.unnamable.push_back(std::move(path));
            plan.reported = true;
        };
        // Nothing can be copied into an open folder with a '#' in its path; what is in the project already imports.
        const bool folderTakesFiles = folder.find('#') == std::string_view::npos;
        for (found_file &file : found) {
            if (!file.inPlace && !folderTakesFiles) {
                plan.blockedFiles.push_back(std::move(file.relative));
                continue;
            }
            drop_file planned = {};
            planned.source = std::move(file.source);
            planned.size = size_of(file.disk);
            planned.inPlace = file.inPlace;
            if (file.inPlace) {
                planned.assetPath = std::string(ASSETS_SCHEME) + file.relative;
            } else if (file.relative.find('#') != std::string::npos) {
                // One in a folder of such a name is left out with it: the folder is named, below, not each file.
                if (parent_of(file.relative).find('#') == std::string::npos) {
                    leave_unnamable(std::move(file.relative));
                }
                continue;
            } else {
                const std::string &parent = spelled_folder(parent_of(file.relative));
                const std::string relative = in_folder(parent, leaf_of(file.relative));
                planned.assetPath = std::string(ASSETS_SCHEME) + relative;
                // A taken name is left out, never overwritten; so is a second file of the drop for the same place.
                if (context.filesystem().exists(planned.assetPath) || !destinations.insert(planned.assetPath).second) {
                    if (plan.taken == 0) {
                        firstTaken = planned.assetPath;
                    }
                    plan.takenNames.push_back(planned.assetPath);
                    ++plan.taken;
                    continue;
                }
                need_folder(parent);
                ++plan.copied;
                plan.copiedBytes += planned.size;
            }
            planned.rank = import_rank(planned.assetPath);
            plan.bytes += planned.size;
            plan.files.push_back(std::move(planned));
        }
        if (plan.taken != 0) {
            plan.reported = true;
            log_taken(plan.taken, firstTaken);
        }
        // The dropped folders themselves, those that hold nothing too: a structure made first and filled later.
        for (std::string &made : foundFolders) {
            if (!folderTakesFiles) {
                plan.blockedFolders.push_back(std::move(made));
            } else if (made.find('#') == std::string::npos) {
                need_folder(spelled_folder(made));
            } else if (parent_of(made).find('#') == std::string::npos) {
                // Said once, for the folder whose name it is.
                ++plan.unnamableFolders;
                leave_unnamable(std::move(made));
            }
        }
        if (!plan.blockedFiles.empty() || !plan.blockedFolders.empty()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "ui: nothing is copied into '{}', the open folder: an asset's path cannot hold '#', so rename the folder "
              "or open another one",
              folder
            );
            plan.reported = true;
        }
        // Files that read others by their asset paths come after those (import_rank); path order inside a rank.
        std::stable_sort(plan.files.begin(), plan.files.end(), [](const drop_file &left, const drop_file &right) {
            if (left.rank != right.rank) {
                return left.rank < right.rank;
            }
            return left.assetPath < right.assetPath;
        });
        // Path order: a folder's path is a prefix of its subfolders', so each comes before what it holds.
        std::sort(plan.newFolders.begin(), plan.newFolders.end());
        return plan;
    }

    bool fits_on_disk(const drop_plan &plan) noexcept {
        return !plan.freeBytes.has_value() || plan.copiedBytes <= *plan.freeBytes;
    }

    drop_question question_for(const drop_plan &plan, usize fileCap) {
        drop_question question = {};
        const bool partial = (!plan.files.empty() || !plan.newFolders.empty()) &&
          (plan.taken > 0 || !plan.unavailable.empty() || !plan.unnamable.empty() || !plan.unreadable.empty() ||
            !plan.folderLinks.empty() || !plan.blockedFiles.empty() || !plan.blockedFolders.empty());
        question.needed = partial || plan.stopped || !fits_on_disk(plan) ||
          plan.files.size() > asset_browser_panel::IMPORT_QUESTION_THRESHOLD ||
          plan.bytes > asset_browser_panel::IMPORT_QUESTION_BYTES;
        if (plan.stopped) {
            question.lines.push_back(std::format(
              "This drop holds more than {} files or folders. Drop smaller folders, a few at a time.",
              grouped(fileCap)
            ));
            question.canImport = false;
            return question;
        }
        // Asked only where Import is offered: without the room on disk the sentence below says why there is none.
        if (fits_on_disk(plan)) {
            const std::string what = std::format(
              "{} ({})",
              plural(plan.files.size(), "file", "files"),
              kit::prompt_size(plan.bytes)
            );
            const std::string where = plan.folder.empty() ? "the project's assets" : "assets/" + plan.folder;
            question.lines.push_back(
              plan.copied == 0 && !plan.files.empty() ?
                std::format("Import {} already in the project's assets?", what) :
                std::format("Import {} into {}?", what, where)
            );
        }
        if (plan.taken != 0) {
            question.lines.push_back(std::format(
              "{} left out: {} already in the project or in this drop.",
              plural(plan.taken, "file is", "files are"),
              plan.taken == 1 ? "its name is" : "their names are"
            ));
        }
        if (!plan.unnamable.empty()) {
            question.lines.push_back(std::format(
              "{} left out: an asset's path cannot hold '#'.",
              plural(plan.unnamable.size(), "name is", "names are")
            ));
        }
        if (!plan.unreadable.empty()) {
            question.lines.push_back(std::format(
              "{} cannot be read and {} left out.",
              plural(plan.unreadable.size(), "folder", "folders"),
              plan.unreadable.size() == 1 ? "is" : "are"
            ));
        }
        if (!plan.folderLinks.empty()) {
            question.lines.push_back(std::format(
              "{} left out: links are not followed.",
              plural(plan.folderLinks.size(), "folder link is", "folder links are")
            ));
        }
        if (!fits_on_disk(plan)) {
            question.lines.push_back(std::format(
              "The files need {} of disk space, and the project's drive has {} free.",
              kit::prompt_size(plan.copiedBytes),
              kit::prompt_size(plan.freeBytes.value_or(0))
            ));
            question.canImport = false;
            return question;
        }
        question.canImport = !plan.files.empty() || !plan.newFolders.empty();
        if (question.canImport && plan.copied != 0) {
            question.hint = "One undo removes the files it copies.";
        }
        return question;
    }

    void import_single(editor_context &context, const drop_file &file) {
        undo_entry entry = {};
        command_request request = {};
        request.name = "asset.import";
        request.args = core::json::object({{"source", file.source}});
        if (!file.inPlace) {
            request.args.set("destination", std::string_view(file.assetPath).substr(ASSETS_SCHEME.size()));
            seed_model_collision(context, request.args);
        }
        const core::result<core::json::document> imported = context.dispatcher().run_step(request, entry);
        if (!imported.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "ui: {} failed: {}", request.name,
              support::import_problem(context, imported.get_error().message())
            );
            return;
        }
        if (entry.undo.empty()) {
            return;     // in the project already: imported where it is, with nothing to undo
        }
        entry.label = std::format("Import '{}'", file.assetPath);
        push_import(context, std::move(entry));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // drop_import_task

    drop_import_task::drop_import_task(
      std::shared_ptr<drop_progress> progress,
      drop_plan plan,
      f64 budgetSeconds,
      const core::clock &clock
    ) :
        mProgress(std::move(progress)),
        mPlan(std::move(plan)),
        mClock(&clock),
        mBudgetSeconds(budgetSeconds) {
        mProgress->phase = drop_phase::STARTING;
        mProgress->total = mPlan.files.size();
        mProgress->done = 0;
        mProgress->copied = 0;
        mProgress->copies = mPlan.copied != 0 || !mPlan.newFolders.empty();
        // The editor's own step: its inverses run as client 0 when a cancel takes them back before the push.
        mEntry.clientId = 0;
    }

    drop_import_task::~drop_import_task() {
        release_snapshot();
    }

    bool drop_import_task::tick(editor_context &context) {
        if (!mProgress->running()) {
            return true;
        }
        if (context.asset_database() == nullptr) {
            cancel(context);
            return true;
        }
        if (mProgress->cancelRequested && mProgress->phase != drop_phase::CANCELLING) {
            // Said before it is done: the dialog's next draw names it.
            mProgress->phase = drop_phase::CANCELLING;
            return false;
        }
        if (mProgress->phase == drop_phase::CANCELLING) {
            take_back(context);
            return !mProgress->running();
        }
        if (mProgress->phase == drop_phase::STARTING) {
            start(context);
            mProgress->phase = drop_phase::IMPORTING;
            return false;
        }
        const core::stopwatch watch(*mClock);
        // At least one file a tick, then as many as the budget allows.
        const usize first = mNext;
        while (mNext < mPlan.files.size() && (mNext == first || watch.elapsed_seconds() < mBudgetSeconds)) {
            import_one(context, mPlan.files[mNext]);
            ++mNext;
            mProgress->done = mNext;
        }
        if (mNext < mPlan.files.size()) {
            return false;
        }
        finish(context);
        return true;
    }

    void drop_import_task::release_engine(editor_context &context) {
        // A quit or a project open while the files go in counts as Cancel; after the end only what is held goes.
        if (mProgress->running()) {
            cancel(context);
            return;
        }
        release_snapshot();
    }

    void drop_import_task::start(editor_context &context) {
        // One snapshot write at the end instead of two per file.
        mHeld = context.asset_database();
        if (mHeld != nullptr) {
            mHeld->hold_snapshot();
        }
        for (const std::string &folder : mPlan.newFolders) {
            command_request request = {};
            request.name = "asset.create_folder";
            request.args = core::json::object({{"path", folder}});
            const core::result<core::json::document> created = context.dispatcher().run_step(request, mEntry);
            if (!created.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "ui: the folder '{}' for the dropped files cannot be made: {}",
                  folder,
                  created.get_error().message()
                );
            }
        }
    }

    void drop_import_task::import_one(editor_context &context, const drop_file &file) {
        command_request request = {};
        request.name = "asset.import";
        if (file.inPlace) {
            // Already in the project: imported where it is, recording nothing. A file whose record names no importer
            // is there to stay as it is.
            const assets::asset_database *database = context.asset_database();
            const std::optional<assets::asset_id> id = database->find_by_path(file.assetPath);
            if (id.has_value()) {
                const std::optional<assets::asset_record> record = database->find(*id);
                if (record.has_value() && record->importerId.empty()) {
                    return;
                }
            }
            request.args = core::json::object({{"source", file.assetPath}, {"keepUnclaimed", true}});
        } else {
            const std::string_view destination = std::string_view(file.assetPath).substr(ASSETS_SCHEME.size());
            request.args = core::json::object({
              {"source", file.source},
              {"destination", destination},
              {"keepUnclaimed", true},
            });
            seed_model_collision(context, request.args);
        }
        const usize before = mEntry.undo.size();
        const core::result<core::json::document> imported = context.dispatcher().run_step(request, mEntry);
        if (!imported.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "ui: asset.import of '{}' failed: {}",
              file.source,
              support::import_problem(context, imported.get_error().message())
            );
            return;
        }
        if (mEntry.undo.size() > before) {
            ++mProgress->copied;
        }
    }

    void drop_import_task::finish(editor_context &context) {
        release_snapshot();
        mProgress->phase = drop_phase::DONE;
        if (mEntry.undo.empty()) {
            // Nothing copied and no folder made (every name taken, or only files already in place): no step to undo.
            return;
        }
        mEntry.label = mProgress->copied != 0 ? import_label(mProgress->copied) : folders_label(mPlan.newFolders);
        push_import(context, std::move(mEntry));
        mEntry = {};
    }

    void drop_import_task::take_back(editor_context &context) {
        // At least one step a tick, newest first, as many as the budget allows: a removed file costs about what its
        // import did.
        const core::stopwatch watch(*mClock);
        do {
            context.dispatcher().rollback_steps(mEntry, mEntry.undo.empty() ? 0 : mEntry.undo.size() - 1);
            mProgress->done = std::min(mProgress->done, mEntry.undo.size());
        } while (!mEntry.undo.empty() && watch.elapsed_seconds() < mBudgetSeconds);
        if (mEntry.undo.empty()) {
            cancel(context);
        }
    }

    void drop_import_task::cancel(editor_context &context) {
        // Everything the drop did, newest first: the files it copied, then the folders it made, deepest first.
        if (context.asset_database() != nullptr) {
            context.dispatcher().rollback_steps(mEntry, 0);
        }
        mEntry = {};
        release_snapshot();
        mProgress->phase = drop_phase::CANCELLED;
    }

    void drop_import_task::release_snapshot() {
        if (mHeld == nullptr) {
            return;
        }
        assets::asset_database *database = std::exchange(mHeld, nullptr);
        const core::result<void> released = database->release_snapshot();
        if (!released.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "ui: the asset database snapshot after a drop could not be written: {}",
              released.get_error().message()
            );
        }
    }
}
