#include "conjure/editor/ui/panels/asset_browser_panel.h"

#include "editor/core/commands/asset_move.h"
#include "editor/core/prefab_view.h"
#include "editor/core/commands/asset_resolution.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/asset_pictures.h"
#include "editor/ui/folder_picker.h"
#include "editor/ui/clip_kinds.h"
#include "editor/ui/script_attachment.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/asset_drop.h"
#include "editor/ui/panels/asset_folders.h"
#include "editor/ui/panels/asset_placement.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/prompt.h"
#include "conjure/editor/user_settings.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/clock.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/platform/file_opener.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view STRIP_KEY = "tools";
        constexpr std::string_view SPLIT_KEY = "folders";
        constexpr std::string_view TREE_MENU_KEY = "folder_menu";
        constexpr std::string_view ASSET_PATH_SCHEME = "assets://";
        constexpr std::string_view FOLDER_ICON = "asset.folder";
        constexpr std::string_view EMPTY_FOLDER_ICON = "asset.folder.empty";
        constexpr std::string_view FILE_ICON = "asset.file";
        constexpr std::string_view FOLDER_TILE_ICON = "tile.folder";
        constexpr std::string_view EMPTY_FOLDER_TILE_ICON = "tile.folder.empty";
        constexpr std::string_view PROBLEM_ICON = "asset.problem";

        // An audio clip's import setting that says what it is (audio::clip_import_settings::kind), and its values: what
        // the clip's menu sends.
        constexpr std::string_view CLIP_KIND = "kind";
        constexpr std::string_view MUSIC_KIND = "music";
        constexpr std::string_view SOUND_KIND = "sound";

        [[nodiscard]] constexpr std::string_view title_of_kind(clip_kind_shown kind) noexcept {
            return kind == clip_kind_shown::MUSIC ? "Music" : "Sound";
        }

        constexpr std::string_view SCENE_SUFFIX = ".scene.json";
        constexpr std::string_view PREFAB_SUFFIX = ".prefab.json";

        // The filter's width in the strip, in pixels at 100 % (the old panel's 200). In a narrow panel it gives way,
        // down to its least width, before the import field is narrower than its own and Import leaves the panel.
        constexpr f32 FILTER_WIDTH = 200.0f;
        constexpr f32 FILTER_LEAST_WIDTH = 100.0f;
        constexpr f32 IMPORT_FIELD_LEAST_WIDTH = 100.0f;


        // The status of an asset whose import the start put off, until its turn.
        constexpr std::string_view WAITING_TITLE = "Waiting to import";

        // The view switch, by assets_view.
        constexpr std::array<kit::segment_item, 2> VIEWS = {{{.label = "List"}, {.label = "Tiles"}}};

        // Name takes what Type and Status leave (3.16.5's column template, "1fr 180 110"); Type and Status widen by the
        // grips before them (their leading edges) for a long type name or importer id, as the stock table's columns
        // did, never past what leaves Name its least. The name comes first in a narrow panel too (#538): Status gives
        // way, then Type, until Name has room for an icon and at least 12 letters.
        constexpr std::array<kit::table_column, 3> COLUMNS = {{
            {.header = "Name", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}, .least = 160.0f},
            {.header = "Type", .track = {kit::slot_kind::FIXED, 180.0f}, .resizable = true, .least = 64.0f},
            {.header = "Status", .track = {kit::slot_kind::FIXED, 110.0f}, .resizable = true, .least = 64.0f},
        }};

        // The cooked type may still belong to a previous importer.
        [[nodiscard]] bool is_script_asset(const assets::asset_record &record) noexcept {
            return look_of_asset(record.importerId).icon == SCRIPT_TILE_ICON;
        }

        void open_asset_folder(editor_context &context, std::string_view relative) {
            const auto *project = context.project();
            auto *window = context.engine_context().window;
            if (!context.system_dialogs_enabled() || project == nullptr || window == nullptr) {
                CONJURE_LOG_WARN(LOG_EDITOR, "This session has no desktop to open folders on.");
                return;
            }
            const auto path = project->assets_directory() / support::path_from_utf8(relative);
            const auto asked = std::chrono::steady_clock::now();
            const auto opened = platform::open_folder(*window, support::utf8_from_path(path));
            const std::chrono::duration<f64> blocked = std::chrono::steady_clock::now() - asked;
            context.dispatcher().extend_deadlines(blocked.count());
            if (!opened.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't open the folder.", opened.get_error().message())
                );
            }
        }

        void open_asset_script(editor_context &context, std::string_view path, bool showInFolder) {
            support::fire_command(
              context,
              "script.open",
              core::json::object({{"path", path}, {"showInFolder", showInFolder}})
            );
        }

        /// <summary>
        /// Places the prefab in the open scene, once the files it uses are imported when the start put that off. Not
        /// in another one that a client opened meanwhile, nor in a game that it started.
        /// </summary>
        void instantiate_prefab(editor_context &context, std::string_view uuid) {
            const auto place = [&context, prefab = std::string(uuid)]() {
                support::fire_command(context, "prefab.instantiate", core::json::object({{"prefab", prefab}}));
            };
            const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
            background_imports &imports = context.imports();
            if (!id.has_value() || !imports.needs_imports(*id)) {
                place();
                return;
            }
            wait_to_place(context, *id, place);
        }

        void create_model_prefab(editor_context &context, const std::string &uuid) {
            const auto create = [&context, uuid]() {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                // Resolve the current path after waiting for imports. The command checks the chosen pair again.
                const auto model = core::uuid::parse(uuid);
                const auto *database = context.asset_database();
                const auto source = database && model ? database->asset_path_of(*model) : std::nullopt;
                if (source) {
                    const auto sibling = editor::support::model_prefab_path(*source);
                    const auto stem = std::string_view(sibling).substr(0, sibling.size() - PREFAB_SUFFIX.size());
                    auto &files = context.filesystem();
                    for (u32 index = 1; index <= 1000; ++index) {
                        const auto path = index == 1 ? sibling : std::format("{} {}{}", stem, index, PREFAB_SUFFIX);
                        const auto blocked = editor::support::model_path_blocked(context, path);
                        if (!blocked.has_value()) {
                            CONJURE_LOG_WARN(LOG_EDITOR, "{}", blocked.get_error().message());
                            return;
                        }
                        // The default name can recover its missing source. Never take a numbered reservation.
                        const auto owner = database->find_by_path(path);
                        if (owner && (index != 1 ||
                          database->status_of(*owner) != assets::asset_record_status::MISSING_SOURCE)) {
                            continue;
                        }
                        if (*blocked || files.exists(path) || files.exists(assets::meta_path_of(path))) {
                            continue;
                        }
                        support::fire_command(context, "prefab.create", core::json::object({
                          {"asset", uuid}, {"path", path}
                        }));
                        return;
                    }
                    CONJURE_LOG_WARN(LOG_EDITOR, "No free name for a prefab beside '{}'.", *source);
                    return;
                }
#endif
                support::fire_command(context, "prefab.create", core::json::object({{"asset", uuid}}));
            };
            const auto id = core::uuid::parse(uuid);
            auto &imports = context.imports();
            if (!id.has_value() || !imports.needs_imports(*id)) {
                create();
                return;
            }
            if (!imports.wait_for("Importing the model before creating its prefab", *id, create)) {
                imports.refuse_action("Another action is waiting for imports. Create the prefab when it finishes.");
            }
        }

        /// <summary>
        /// True when the row's asset is the file behind the open scene, by the one test asset.delete itself applies
        /// (editor_context::is_open_scene), so the dialog comes up exactly when the command would refuse.
        /// </summary>
        [[nodiscard]] bool is_open_scene(editor_context &context, std::string_view uuid) {
            const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
            return id.has_value() && context.is_open_scene(*id);
        }

        [[nodiscard]] bool is_registered(editor_context &context, std::string_view uuid) {
            const assets::asset_database *database = context.asset_database();
            const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
            return database != nullptr && id.has_value() && database->contains(*id);
        }

        /// <summary>
        /// Where the file of the asset is, as asset.delete judges it. Reads the disk.
        /// </summary>
        [[nodiscard]] editor::support::source_presence file_presence(editor_context &context, std::string_view uuid) {
            const std::optional<assets::asset_id> id = core::uuid::parse(uuid);
            return id.has_value() ? editor::support::presence_of(context, *id) :
                                    editor::support::source_presence::THERE;
        }

        /// <summary>
        /// A field of 'height' across 'area', centred in it.
        /// </summary>
        [[nodiscard]] kit::rect centred_field(const kit::rect &area, f32 height) noexcept {
            return kit::rect::at(
              math::vec2(area.min.x, kit::centre_in(area.min.y, area.height(), height)),
              math::vec2(std::max(0.0f, area.width()), height)
            );
        }

        /// <summary>
        /// "textures/ui" -> "textures"; "textures" -> "" (the top of assets://).
        /// </summary>
        [[nodiscard]] std::string_view parent_folder(std::string_view path) noexcept {
            const usize slash = path.rfind('/');
            return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
        }

        [[nodiscard]] std::string folder_delete_block(editor_context &context, const std::string &path) {
            if (path == ASSET_PATH_SCHEME) {
                return "The project needs its assets folder.";
            }
            const auto *database = context.asset_database();
            if (!path.starts_with(ASSET_PATH_SCHEME) || database == nullptr || context.project() == nullptr) {
                return "Only a folder in the project's assets can be deleted.";
            }
            if (const auto reason = editor::support::folder_delete_restriction(context, path); !reason.empty()) {
                return reason;
            }
            if (context.has_scene() && context.scene_path().starts_with(path + "/")) {
                return std::format(
                  "'{}' is the open scene. Open another scene before deleting this folder.", context.scene_path()
                );
            }
            const auto relative = std::string_view(path).substr(ASSET_PATH_SCHEME.size());
            for (const auto &mount : database->mounts()) {
                if (mount.name == "assets" && mount.fileSystem == &database->vfs() && !database->vfs().is_read_only() &&
                    mount.access_for(relative) == assets::meta_access::WRITABLE) {
                    return {};
                }
            }
            return "This folder is read-only.";
        }

        /// <summary>
        /// "Line 2", "Lines 2 and 3" or "Lines 2, 3, and 5".
        /// </summary>
        [[nodiscard]] std::string line_numbers(const std::vector<u64> &lines) {
            std::string text = lines.size() == 1 ? "Line " : "Lines ";
            for (usize i = 0; i < lines.size(); ++i) {
                if (i != 0) {
                    text += i + 1 < lines.size() ? ", " : lines.size() == 2 ? " and " : ", and ";
                }
                text += std::to_string(lines[i]);
            }
            return text;
        }

        /// <summary>
        /// The order of folders in the tree: each right before what lies in it, so '/' comes before every other
        /// character ("ui/icons" before "ui-old").
        /// </summary>
        struct folder_order {
            [[nodiscard]] bool operator()(const std::string &left, const std::string &right) const noexcept {
                return std::ranges::lexicographical_compare(left, right, {}, rank, rank);
            }

            [[nodiscard]] static u32 rank(char character) noexcept {
                return character == '/' ? 0u : static_cast<u32>(static_cast<unsigned char>(character)) + 1u;
            }
        };

        /// <summary>
        /// Sends asset.import for one file, into 'folder' unless it lies in the project's assets already.
        /// </summary>
        void import_file(editor_context &context, std::string_view source, std::string_view folder) {
            const std::string spelled = spelled_asset_path(context, source);
            core::json::document args = core::json::object({{"source", std::string_view(spelled)}});
            if (const std::optional<std::string> to = import_destination(context, source, folder); to.has_value()) {
                args.set("destination", std::string_view(*to));
            }
            seed_model_collision(context, args);
            support::fire_command(context, "asset.import", std::move(args));
        }

        /// <summary>
        /// A key of the registered asset types: their ids in registration order. A row's Type is its type's title
        /// while the type is registered and its importer's otherwise, and a module that loads or unloads registers or
        /// removes types without changing a record, so the rows follow this key beside the database's revision. A
        /// type's name is fixed by its id (register_type checks the hash), so equal ids give equal titles.
        /// </summary>
        [[nodiscard]] u64 registered_types_key(const assets::asset_type_registry &types) noexcept {
            u64 key = static_cast<u64>(types.size());
            for (const assets::asset_type_desc *type : types.types()) {
                key = core::hash::combine(key, static_cast<u64>(type->id));
            }
            return key;
        }
    }

    namespace {

        /// <summary>
        /// Adds what uses an asset under the name a person knows it by: a file by its own, and the project's file by
        /// the window that shows what is in it. A scene that was never saved has only its name.
        /// </summary>
        void append_user(string_builder &line, editor_context &context, std::string_view user) {
            if (user.starts_with(ASSET_PATH_SCHEME)) {
                line.append_file_ref(user);
            } else if (user == context.project()->file_name()) {
                line.append_name("Project Settings", icons::of_asset(user));
            } else {
                line.append_name(user, icons::SCENE);
            }
        }

        /// <summary>
        /// What a deletion's dry run says about the project as it is now. Nothing when the command refuses it.
        /// </summary>
        [[nodiscard]] std::optional<core::json::document> ask_deletion(
          editor_context &context, std::string_view command, const core::json::document &request
        ) {
            auto answer = support::run_command(context, command, request);
            if (!answer.has_value() || !answer.value().root()["dryRun"].as_bool()) {
                return std::nullopt;
            }
            auto preview = std::move(answer).value();
            // The dry command creates nothing. Check creation in the actual session before offering Undo.
            if (preview.root()["folder"].as_bool() && !preview.root()["permanent"].as_bool()) {
                const auto ready = context.undo_payloads().prepare_folder();
                if (!ready.has_value()) {
                    preview.set("permanent", true);
                    preview.set("reason", ready.get_error().message());
                }
            }
            return preview;
        }

        struct reference_choices {
            /// <summary>
            /// What the rows are drawn with, given again in every frame: the rows are kept longer.
            /// </summary>
            struct surroundings {
                editor_context *editor = nullptr;
                asset_picker *picker = nullptr;
                std::string_view browser = {};
            };

            core::json::document request = core::json::document::object();
            std::shared_ptr<const core::json::document> preview = std::make_shared<const core::json::document>(
              core::json::document::object()
            );
            std::string problem = "";
            support::folder_picker folders = {};
            // Who uses the files. Finding out reads the whole project, and no choice changes it, so only the first one
            // does. The deletion itself reads it again and refuses when it is not the same any more.
            std::optional<resolving::inventory> uses = {};
            std::shared_ptr<prompt> rows = {};      // the list, until the preview changes
            std::shared_ptr<prompt> names = {};     // every file, or all that use a missing one, until asked again
            surroundings now = {};

            [[nodiscard]] bool folder() const {
                return request.root().contains("path");
            }

            [[nodiscard]] std::string_view command() const {
                return folder() ? "asset.delete_folder" : "asset.delete";
            }

            void show(core::json::document next) {
                preview = std::make_shared<const core::json::document>(std::move(next));
                rows.reset();
            }

            /// <summary>
            /// The command was refused: what is known of the files may be out of date, so the question shows them as
            /// they are now, and says why it is asked once more.
            /// </summary>
            void refuse(editor_context &context, std::string_view why) {
                uses.reset();
                renew(context);
                problem = why;
            }

            /// <summary>
            /// Reads the files and what uses them again, and makes the choices again that still fit. Without an answer
            /// the question stays as it was: the command compares everything itself, and refuses again.
            /// </summary>
            void renew(editor_context &context) {
                auto args = request;
                args.erase("referenceRevision");
                args.set("resolutions", core::json::document::array());
                args.set("dryRun", true);
                auto answer = ask_deletion(context, command(), args);
                if (!answer) {
                    return;
                }
                const auto before = preview;
                show(std::move(*answer));
                names.reset();
                request = std::move(args);
                // One by one: a choice that is no longer possible, such as a replacement that is gone, is left out.
                auto answers = core::json::document::array();
                const auto choose_again = [&](const core::json::value &row) {
                    auto more = answers;
                    more.push_back(core::json::object({
                      {"asset", row["asset"]}, {"action", row["action"]}, {"to", row["to"]}
                    }));
                    if (refresh(context, more).has_value()) {
                        answers = std::move(more);
                    }
                };
                // What stays comes first: a kept file brings up the files it uses itself, and counts among their users.
                const auto earlier = before->root()["referenceRows"];
                for (const auto row : earlier) {
                    const auto action = row["action"].as_string();
                    if (action == "keep" || action == "move") {
                        choose_again(row);
                    }
                }
                const auto shown = preview;     // each choice replaces it
                std::map<std::string_view, core::json::value> users = {};
                for (const auto row : shown->root()["referenceRows"]) {
                    users.emplace(row["asset"].as_string(), row["users"]);
                }
                for (const auto row : earlier) {
                    const auto action = row["action"].as_string();
                    const auto used = users.find(row["asset"].as_string());
                    if ((action == "clear" || action == "replace") && used != users.end() &&
                        all_named(used->second, row["users"])) {
                        choose_again(row);
                    }
                }
            }

            /// <summary>
            /// Whether the question named every one of these users before. A choice that changes them must not reach a
            /// file that nobody saw.
            /// </summary>
            [[nodiscard]] static bool all_named(const core::json::value &users, const core::json::value &before) {
                std::set<std::string_view> seen = {};
                for (const auto user : before) {
                    seen.insert(user.as_string());
                }
                return std::all_of(users.begin(), users.end(), [&](const auto user) {
                    return seen.contains(user.as_string());
                });
            }

            [[nodiscard]] core::result<resolving::inventory> read_uses(editor_context &context) const {
                const auto &database = *context.asset_database();
                const auto records = database.records();
                std::vector<assets::asset_id> ids = {};
                std::set<std::string> files = {};
                if (folder()) {
                    const auto path = request.root()["path"].as_string();
                    const auto inside = std::string(path) + "/";
                    const auto mounts = database.mounts();
                    for (const auto &record : records) {
                        const auto source = assets::make_asset_path("assets", record.relativePath);
                        // A lost file can still be registered under the folder's own path: the command counts it too.
                        if (mounts[record.mountIndex].name == "assets" &&
                            (source == path || source.starts_with(inside))) {
                            ids.push_back(record.id);
                        }
                    }
                    for (const auto name : preview->root()["files"]) {
                        files.insert(inside + std::string(name.as_string()));
                    }
                } else if (const auto id = core::uuid::parse(request.root()["asset"].as_string())) {
                    ids.push_back(*id);
                    for (const auto &record : records) {
                        if (record.parentId == *id) {
                            ids.push_back(record.id);
                        }
                    }
                }
                return resolving::inspect(context, ids, files);
            }

            /// <summary>
            /// What the command's dry run with these answers says. Refused, nothing changes.
            /// </summary>
            [[nodiscard]] core::status refresh(editor_context &context, const core::json::document &answers) {
                auto args = request;
                args.set("resolutions", answers);
                args.set("dryRun", true);
                args.set("referenceRevision", preview->root()["referenceRevision"]);
                if (!uses) {
                    CONJURE_TRY_ASSIGN(uses, read_uses(context));
                }
                const auto sent = args.root();
                command_invocation invocation = {.context = context, .args = sent};
                command_outcome outcome = {};
                outcome.result = *preview;      // the rest of it is about the files alone
                const auto next = resolving::preview(
                  invocation, outcome, *uses, sent["path"].as_string(), preview->root()["listingExpected"].as_string()
                );
                if (!next.has_value()) {
                    return next.get_error();
                }
                problem.clear();
                show(std::move(outcome.result));
                request = std::move(args);
                return core::status::success();
            }

            [[nodiscard]] bool choose(
              editor_context &context, const core::json::value &row, std::string_view action, std::string_view to = {}
            ) {
                auto answers = core::json::document::array();
                for (const auto item : preview->root()["referenceRows"]) {
                    const bool sameFile = item["path"].as_string() == row["path"].as_string();
                    const auto prior = item["action"].as_string();
                    if (item["asset"].as_string() == row["asset"].as_string() ||
                        (sameFile && (action == "keep" || action == "move"))) {
                        answers.push_back(core::json::object({
                          {"asset", item["asset"]}, {"action", action}, {"to", to}
                        }));
                    } else if (!prior.empty() && !(sameFile && (prior == "keep" || prior == "move"))) {
                        answers.push_back(core::json::object({
                          {"asset", item["asset"]}, {"action", item["action"]}, {"to", item["to"]}
                        }));
                    }
                }
                return send(context, answers);
            }

            /// <summary>
            /// Clears every reference. 'anyway' leaves those that can't be cleared as dead links.
            /// </summary>
            [[nodiscard]] bool clear_all(editor_context &context, bool anyway) {
                auto answers = core::json::document::array();
                for (const auto item : preview->root()["referenceRows"]) {
                    answers.push_back(core::json::object({{"asset", item["asset"]}, {"action", "clear"}}));
                }
                request.erase("force");
                if (anyway) {
                    request.set("force", true);
                }
                return send(context, answers);
            }

            [[nodiscard]] bool send(editor_context &context, const core::json::document &answers) {
                const auto taken = refresh(context, answers);
                if (!taken.has_value()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "ui: {} failed: {}", command(), taken.get_error().message());
                    refuse(context, taken.get_error().message());
                }
                return taken.has_value();
            }

            [[nodiscard]] bool ready() const {
                return preview->root()["ready"].as_bool();
            }

            [[nodiscard]] core::json::document confirmed() const {
                auto args = request;
                args.set("dryRun", false);
                args.set("expected", preview->root()["expected"]);
                return args;
            }

            /// <summary>
            /// Deletes as chosen. False when the command refused: the question stays, with the reason.
            /// </summary>
            [[nodiscard]] bool carry_out(editor_context &context) {
                const auto answer = support::run_command(context, command(), confirmed());
                // Not when the window asks about the missing undo: that question sends the same request again.
                if (answer.has_value() || context.unrecorded_prompt().has_value()) {
                    return true;
                }
                refuse(context, answer.get_error().message());
                return false;
            }

            [[nodiscard]] std::string caption() const {
                const auto root = preview->root();
                const auto deleted = root["deleteCount"].as_u64();
                const auto moved = root["moveCount"].as_u64();
                if (!folder() || !root["ready"].as_bool()) {
                    return "Delete";
                }
                if (!deleted && moved) {
                    return std::format("Move {} File{}", moved, moved == 1 ? "" : "s");
                }
                return deleted ? std::format("Delete {} File{}", deleted, deleted == 1 ? "" : "s") :
                  "Remove References";
            }

            [[nodiscard]] static std::string selected(editor_context &context, const core::json::value &row) {
                const auto action = row["action"].as_string();
                if (action == "keep") {
                    return "Don't Delete";
                }
                if (action == "clear") {
                    return "None (Clear References)";
                }
                if (action == "move") {
                    const auto path = row["to"].as_string();
                    return std::format("Move to {}", path == "assets://" ? "assets" : path.substr(9));
                }
                if (action == "replace") {
                    const auto id = core::uuid::parse(row["to"].as_string());
                    const auto record = id ? context.asset_database()->find(*id) : std::nullopt;
                    return std::format("Replace with {}", record ? record->displayName : "...");
                }
                return "Choose...";
            }

            void action_cell(const core::json::value &row, const kit::rect &area) {
                auto &context = *now.editor;
                const kit::id_scope key(row["asset"].as_string());
                if (!folder() && !row["reason"].as_string().empty() && !row["canReplace"].as_bool()) {
                    kit::label({.text = "Don't Delete"}, area);
                    return;
                }
                const auto label = selected(context, row);
                const auto action = row["action"].as_string();
                const auto icon = action == "move" ? "asset.folder" : action == "replace" ?
                  look_of_asset(row["type"].as_string()).icon : std::string_view{};
                if (kit::dropdown("resolution", {
                      .value = label, .look = kit::dropdown_look::FIELD, .open = kit::is_popup_open("actions"),
                      .placeholder = action.empty(), .icon = icon, .destructive = action == "clear"
                    }, area)) {
                    kit::open_popup("actions");
                }
                bool move = false;
                bool replace = false;
                {
                    const kit::popup_menu menu("actions", {.anchor = area});
                    if (menu.open()) {
                        if (folder()) {
                            if (kit::menu_item("keep_file", {.label = "Don't Delete"})) {
                                (void) choose(context, row, "keep");
                            }
                            if (row["canMove"].as_bool()) {
                                move = kit::menu_item("move_file", {.label = "Move to..."});
                            }
                        }
                        if (row["canReplace"].as_bool()) {
                            replace = kit::menu_item("replace_file", {.label = "Replace with..."});
                        }
                        if (row["reason"].as_string().empty()) {
                            kit::menu_separator();
                            if (kit::menu_item("clear_file", {
                                  .label = "None (Clear References)", .emphasis = kit::tone::ERR
                                })) {
                                (void) choose(context, row, "clear");
                            }
                        }
                    }
                }
                const auto exclude = folder() ? request.root()["path"].as_string() : row["path"].as_string();
                if (folder() && folders.destination(context, area, now.browser, exclude.substr(9), move)) {
                    (void) choose(context, row, "move", "assets://" + folders.folder());
                }
                if (const auto id = now.picker->replacement(row["type"].as_string(), exclude, area, replace)) {
                    (void) choose(context, row, "replace", *id);
                }
            }

            /// <summary>
            /// A row for each asset in use: its name, what to do with it, and which files use it. 'picker' is the
            /// panel's: it outlives the question, so it gives its pictures back once no list shows them.
            /// </summary>
            void add_rows(
              prompt &question, editor_context &context, asset_picker &picker, std::string_view browser
            ) {
                now = {&context, &picker, browser};
                if (!rows) {
                    rows = make_rows(context);
                }
                question.add_content(rows);
            }

            [[nodiscard]] std::shared_ptr<prompt> make_rows(editor_context &context) {
                auto list = std::make_shared<prompt>();
                list->begin_content_box({.visibleRows = 14});
                std::set<std::string> warnings = {};
                // A choice replaces the preview while its row is still drawn.
                const auto shown = preview;
                const auto name_of = [](const core::json::value &row) {
                    const auto part = row["part"].as_string();
                    const auto path = part.empty() ? row["path"].as_string() : part;
                    return path.substr(path.find_last_of('/') + 1);
                };
                std::map<std::string_view, usize> counts = {};
                for (const auto item : shown->root()["referenceRows"]) {
                    ++counts[name_of(item)];
                }
                for (const auto item : shown->root()["referenceRows"]) {
                    const auto path = item["path"].as_string();
                    const auto part = item["part"].as_string();
                    string_builder name = {};
                    const prompt_icon icon = {look_of_asset(item["type"].as_string()).icon};
                    // A part of a file, such as a mesh of a model, has no place of its own.
                    part.empty() ? name.append_asset_ref(path, icon) : name.append_name(part, icon);
                    list->add_cell(std::move(name), [this, shown, item](const kit::rect &area) {
                        action_cell(item, area);
                    });
                    const auto confirmed = item["confirmedUsers"];
                    const bool check = item.contains("skipped") && confirmed.size() == 0;
                    const auto users = confirmed.size() != 0 ? confirmed : item["users"];
                    string_builder used = {};
                    // Files of one name are told apart by their folders.
                    if (const auto where = parent_folder(path.substr(path.starts_with(ASSET_PATH_SCHEME) ?
                          ASSET_PATH_SCHEME.size() : 0)); counts[name_of(item)] > 1 && !where.empty()) {
                        used.append_note(std::format("In {}. ", where));
                    }
                    used.append_note(check ? "Check " : "Used by ");
                    const usize named = std::min<usize>(users.size(), 2);
                    for (usize i = 0; i < named; ++i) {
                        used.append_note(i == 0 ? "" : users.size() > named ? ", " : " and ");
                        append_user(used, context, users[i].as_string());
                    }
                    if (users.size() > named) {
                        used.append_note(std::format(", and {} more", users.size() - named));
                    }
                    list->add_text_line(std::move(used));
                    // One damaged document can name several files in a folder. Give its warning once.
                    for (const auto skipped : item["skipped"]) {
                        warnings.emplace(skipped.as_string());
                    }
                    const auto why = item[item.contains("skipped") ? "confirmedReason" : "reason"].as_string();
                    if (!why.empty()) {
                        warnings.insert(std::format("{}: {}", path.substr(path.find_last_of('/') + 1), why));
                    }
                }
                list->end_content_box();
                for (const auto &warning : warnings) {
                    list->add_problem(warning);
                }
                return list;
            }
        };

        /// <summary>
        /// Whether a file goes on naming the missing one after everything that can be cleared is.
        /// </summary>
        [[nodiscard]] bool leaves_dead_links(const core::json::value &rows) {
            return std::any_of(rows.begin(), rows.end(), [](const auto row) { return row["deadLinks"].size() != 0; });
        }

        /// <summary>
        /// Every file that uses a missing one, once. Those that would keep a dead link stand apart.
        /// </summary>
        [[nodiscard]] std::shared_ptr<prompt> user_lines(editor_context &context, const core::json::value &rows) {
            std::set<std::string_view> dead = {};
            std::set<std::string_view> cleared = {};
            for (const auto row : rows) {
                for (const auto user : row["deadLinks"]) {
                    dead.insert(user.as_string());
                }
            }
            for (const auto row : rows) {
                for (const auto user : row["users"]) {
                    if (!dead.contains(user.as_string())) {
                        cleared.insert(user.as_string());
                    }
                }
            }
            if (dead.empty() && cleared.empty()) {
                return {};
            }
            auto list = std::make_shared<prompt>();
            const auto add_box = [&](const std::set<std::string_view> &users, std::string_view heading) {
                list->begin_content_box();
                if (!heading.empty()) {
                    list->add_subtitle(heading);
                }
                std::vector<std::string> files = {};
                for (const auto user : users) {
                    if (user.starts_with(ASSET_PATH_SCHEME)) {
                        files.emplace_back(user);
                    } else {
                        string_builder line = {};
                        append_user(line, context, user);
                        list->add_text_line(std::move(line));
                    }
                }
                list->add_asset_lines(files, files.size());
                list->end_content_box();
            };
            if (!cleared.empty()) {
                add_box(cleared, "Used By");
            }
            if (!dead.empty()) {
                list->add_text_line(std::format(
                  "The following {} will keep a dead link:", dead.size() == 1 ? "file" : "files"
                ));
                add_box(dead, {});
            }
            std::set<std::string_view> skipped = {};
            for (const auto row : rows) {
                for (const auto problem : row["skipped"]) {
                    if (skipped.insert(problem.as_string()).second) {
                        list->add_problem(problem.as_string());
                    }
                }
            }
            return list;
        }

        /// <summary>
        /// What a drop's question lists: what comes in and where to, and every name that is left out with the reason.
        /// </summary>
        [[nodiscard]] std::shared_ptr<prompt> drop_lines(const drop_plan &plan, const drop_question &limits) {
            auto list = std::make_shared<prompt>();
            const usize count = plan.files.size();
            if (limits.canImport && count == 0) {
                // Nothing but empty folders is left of the drop.
                list->add_text_line(plan.newFolders.size() == 1 ? "The following folder will be created:" :
                  "The following folders will be created:");
                list->begin_content_box();
                list->add_name_lines(plan.newFolders, plan.newFolders.size());
                list->end_content_box();
            } else if (limits.canImport) {
                const auto size = core::str::format_short_bytes(plan.bytes);
                const usize inPlace = count - std::min<usize>(count, plan.copied);
                string_builder line(count == 1 ? "The following file" : "The following files");
                line.append_note(std::format(" ({})", size));
                if (inPlace == count) {
                    line.append(count == 1 ? " will be imported where it is:" : " will be imported where they are:");
                } else {
                    line.append(" will be copied to ");
                    line.append_asset_ref(plan.folder.empty() ? "assets" : plan.folder, icons::FOLDER).append(":");
                }
                list->add_text_line(std::move(line));
                list->begin_content_box();
                list->add_name_lines(plan.reviewNames, plan.reviewNames.size());
                list->end_content_box();
                if (inPlace != 0 && inPlace != count) {
                    list->add_text_line(inPlace == 1 ? std::string("1 of them stays where it is.") :
                      std::format("{} of them stay where they are.", inPlace));
                }
            } else {
                for (const auto &line : limits.lines) {
                    list->add_problem(line);
                }
            }
            if (plan.takenNames.empty() && plan.unavailable.empty() && plan.unreadable.empty() &&
                plan.unnamable.empty() && plan.folderLinks.empty() && plan.blockedFiles.empty() &&
                plan.blockedFolders.empty()) {
                return list;
            }
            const auto show = [&](const auto &names, std::string_view why) {
                for (const auto &name : names) {
                    string_builder line = {};
                    line.append_name(name.substr(name.find_last_of("/\\") + 1), icons::of_asset(name));
                    line.append_note(std::format("   {}", why));
                    list->add_text_line(std::move(line));
                }
            };
            list->begin_content_box();
            list->add_subtitle("Will Not Be Imported");
            show(plan.takenNames, "This name is already taken");
            show(plan.unavailable, "Not a file or folder");
            show(plan.unreadable, "Can't be read");
            show(plan.unnamable, "A path cannot contain '#'");
            show(plan.folderLinks, "Link to a folder");
            show(plan.blockedFiles, "The destination contains '#'");
            show(plan.blockedFolders, "The destination contains '#'");
            list->end_content_box();
            return list;
        }

    }   // namespace

    struct asset_browser_panel::missing_delete {
        std::string uuid = "";
        std::string path = "";
        bool taken = false;
        bool closesScene = false;
        reference_choices choices = {};
    };

    struct asset_browser_panel::folder_delete {
        reference_choices choices = {};
        std::string file = "";      // A single used file shares the resolution table, without folder actions.
        bool closesScene = false;
        std::vector<std::string> files = {};
        const assets::asset_database *database = nullptr;
        std::filesystem::path assets = {};
        bool requested = true;
    };

    struct asset_browser_panel::move_state {
        struct source {
            std::string path = "";
            std::string id = "";
            std::string key = "";     // the selected record's uuid or a folder's full path
        };

        /// <summary>
        /// The open folder and what is selected in it and in the tree.
        /// </summary>
        struct shown_selection {
            std::string folder = "";
            std::set<std::string, std::less<>> keys = {};
            std::optional<std::string> treeFolder = std::nullopt;

            [[nodiscard]] bool operator==(const shown_selection &) const = default;
        };

        enum class phase : u8 {
            IDLE,
            CHECKING,
            PREVIEW,
            QUESTION,
            APPLY
        };

        std::set<std::string, std::less<>> picked = {};
        std::string anchor = "";
        std::vector<source> cut = {};
        std::set<std::string, std::less<>> cutKeys = {};
        std::vector<std::pair<std::string, std::string>> expectedFiles = {};     // path and uuid at Cut or drag
        core::event_subscription folderMoves = {};
        std::vector<source> dragged = {};
        std::string dragKey = "";
        std::optional<source> rename = {};
        std::string buffer = "";
        std::string ending = "";
        bool tree = false;
        bool start = false;
        bool renameKey = false;
        bool cutKey = false;
        bool duplicateKey = false;
        bool duplicateTree = false;
        std::unique_ptr<support::tracked_command> duplicate = {};
        shown_selection duplicateFrom = {};
        std::set<std::string> copies = {};
        bool pasteKey = false;
        bool cancelled = false;
        bool paste = false;
        phase step = phase::IDLE;
        core::json::document request = {};
        core::json::document preview = {};
        std::string problem = "";
        std::filesystem::path project = {};
        const assets::asset_database *database = nullptr;

        [[nodiscard]] bool is_cut(std::string_view key) const {
            return cutKeys.contains(key);
        }

        void clear_cut() {
            cut.clear();
            cutKeys.clear();
        }

        [[nodiscard]] bool can_delete() {
            if (picked.size() > 1) {
                problem = "Select one item to delete.";
                return false;
            }
            return true;
        }

        void choose(const std::vector<asset_row> &rows, usize row, kit::select_mode mode) {
            copies.clear();
            if (row >= rows.size()) {
                picked.clear();
                anchor.clear();
                return;
            }
            const auto &key = rows[row].selection_key();
            if (mode == kit::select_mode::REPLACE || mode == kit::select_mode::RANGE) {
                picked.clear();
            }
            if (mode == kit::select_mode::RANGE || mode == kit::select_mode::RANGE_ADD) {
                const auto found = std::ranges::find(rows, anchor, &asset_row::selection_key);
                if (found != rows.end()) {
                    const auto first = static_cast<usize>(found - rows.begin());
                    for (usize i = std::min(first, row); i <= std::max(first, row); ++i) {
                        picked.insert(rows[i].selection_key());
                    }
                    return;
                }
            }
            anchor = key;
            if (mode != kit::select_mode::TOGGLE || picked.erase(key) == 0) {
                picked.insert(key);
            }
        }

        [[nodiscard]] std::optional<source> remember(editor_context &context, const std::string &key) {
            const bool folder = key.starts_with(ASSET_PATH_SCHEME);
            std::string path = key;
            if (!folder) {
                const auto uuid = core::uuid::parse(key);
                const auto current = uuid ? database->asset_path_of(*uuid) : std::nullopt;
                if (!current || !current->starts_with(ASSET_PATH_SCHEME) || database->find_by_path(*current) != uuid) {
                    problem = "This asset has changed. Select it again.";
                    return std::nullopt;
                }
                path = *current;
            }
            const auto relative = path.substr(ASSET_PATH_SCHEME.size());
            const auto &root = context.project()->assets_directory();
            auto id = moving::identity(root / moving::native(relative), folder);
            if (!id.has_value()) {
                problem = id.get_error().message();
                return std::nullopt;
            }
            return source{std::move(path), std::move(id).value(), key};
        }

        [[nodiscard]] std::vector<source> capture(editor_context &context, const std::string &key) {
            std::vector<source> items = {};
            if (picked.contains(key)) {
                for (const auto &selected : picked) {
                    auto value = remember(context, selected);
                    if (!value) {
                        return {};
                    }
                    items.push_back(std::move(*value));
                }
            } else if (auto value = remember(context, key)) {
                items.push_back(std::move(*value));
            }
            return items;
        }

        void begin_rename(editor_context &context, const std::string &key, bool inTree) {
            rename = remember(context, key);
            if (!rename) {
                return;
            }
            const auto name = core::vfs::path_utils::filename(rename->path);
            buffer = key == rename->path ? std::string(name) : moving::stem(*context.asset_database(), name);
            ending = name.substr(buffer.size());
            tree = inTree;
            start = true;
            problem.clear();
        }

        void queue(std::span<const source> items, std::string folder, bool fromCut, std::string_view newName = {}) {
            if (items.empty() || step != phase::IDLE) {
                return;
            }
            if (!folder.ends_with('/')) {
                folder += '/';
            }
            expectedFiles.clear();
            auto moves = core::json::document::array();
            for (const auto &item : items) {
                const auto name = newName.empty() ? core::vfs::path_utils::filename(item.path) : newName;
                const auto destination = folder + std::string(name);
                if (item.path != destination) {
                    if (item.key != item.path) {
                        expectedFiles.emplace_back(item.path, item.key);
                    }
                    moves.push_back(core::json::object({
                        {"from", item.path}, {"to", destination}, {"identity", item.id}
                    }));
                }
            }
            if (moves.root().size() == 0) {
                problem = "Already there.";
                return;
            }
            request = core::json::object({{"moves", moves}, {"dryRun", true}});
            problem.clear();
            paste = fromCut;
            step = phase::CHECKING;
        }

        void finish_rename(const kit::edit_result &edit) {
            if (!rename || (!edit.committed && !edit.cancelled)) {
                return;
            }
            if (edit.committed) {
                if (buffer.empty() || buffer.find_first_of("/\\") != std::string::npos) {
                    problem = "Type a name without a path.";
                } else {
                    const auto prefix = rename->path.substr(0, rename->path.rfind('/') + 1);
                    queue(std::span(&*rename, 1), prefix, false, buffer + ending);
                }
            }
            rename.reset();
        }

        [[nodiscard]] bool editing(const asset_row &row) const {
            return rename && !tree && rename->key == row.selection_key();
        }

        void field(const kit::rect &area) {
            const kit::layout_guard layout;
            const kit::text_field_props props = {.takeFocus = std::exchange(start, false)};
            finish_rename(kit::text_field("asset_stem", buffer, props, area));
        }

        [[nodiscard]] shown_selection selection_of(const asset_browser_panel &panel) const {
            return {.folder = panel.mFolder, .keys = picked, .treeFolder = panel.mTreeSelection};
        }

        void start_duplicate(
          editor_context &context, const asset_browser_panel &panel, const std::string &key, bool inTree
        ) {
            auto items = capture(context, key);
            if (items.empty() || duplicate) {
                return;
            }
            auto paths = core::json::document::array();
            for (const auto &item : items) {
                paths.push_back(item.path);
            }
            duplicate = std::make_unique<support::tracked_command>();
            duplicateTree = inTree;
            duplicateFrom = selection_of(panel);
            problem.clear();
            const auto sent = duplicate->start(context, "asset.duplicate", core::json::object({{"assets", paths}}));
            if (!sent.has_value()) {
                problem = sent.get_error().message();
                duplicate.reset();
            }
        }

        void finish_duplicate(asset_browser_panel &panel) {
            if (duplicate && !duplicate->waiting()) {
                const auto answer = duplicate->take();
                duplicate.reset();
                if (!answer || !answer->ok) {
                    problem = answer ? answer->errorMessage : "Duplicate did not complete.";
                    return;
                }
                if (selection_of(panel) != duplicateFrom) {
                    return;     // Something else was opened or selected while the copy ran: that stays.
                }
                picked.clear();
                anchor.clear();
                copies.clear();
                panel.mTreeSelection.reset();
                for (const auto item : answer->result.root()["copies"]) {
                    const auto path = item["to"].as_string();
                    if (duplicateTree) {
                        picked.emplace(path);
                        panel.mTreeSelection = std::string(path.substr(ASSET_PATH_SCHEME.size()));
                    } else {
                        copies.emplace(path);
                    }
                }
            }
            if (copies.empty()) {
                return;
            }
            // The folder listing can arrive a frame after the database records.
            for (const auto &row : panel.mRows) {
                if (copies.erase(row.path) != 0) {
                    picked.insert(row.selection_key());
                    anchor = row.selection_key();
                    panel.select(&row);
                    panel.mRevealSelected = true;
                }
            }
        }

        void actions(
          editor_context &context,
          const asset_browser_panel &panel,
          const std::string &itemKey,
          bool inTree,
          bool menu,
          bool script = false
        ) {
            if (context.project() == nullptr || step != phase::IDLE) {
                return;
            }
            const bool enabled = context.play().is_editing();
            const auto action = [&](std::string_view key, std::string_view label, std::string_view shortcut, bool hit) {
                return menu ? kit::menu_item(key, {.label = label, .shortcut = shortcut, .enabled = enabled}) :
                  enabled && hit;
            };
            const bool root = itemKey == ASSET_PATH_SCHEME;
            if (!root && action("move_rename", "Rename", "F2", renameKey)) {
                begin_rename(context, itemKey, inTree);
            }
            if (!root && action("move_cut", "Cut", "Ctrl+X", cutKey)) {
                auto items = capture(context, itemKey);
                if (!items.empty()) {
                    clear_cut();
                    cut = std::move(items);
                    for (const auto &item : cut) {
                        cutKeys.insert(item.key);
                    }
                    problem.clear();
                }
            }
            if (!root) {
                const bool canCopy = enabled && !script && !duplicate;
                const bool pressed = menu ? kit::menu_item("duplicate", {
                  .label = "Duplicate", .shortcut = "Ctrl+D", .enabled = canCopy
                }) : canCopy && duplicateKey;
                if (menu && script) {
                    kit::tooltip("A second class with the same name would not compile. Create a new script instead.");
                }
                if (pressed) {
                    start_duplicate(context, panel, itemKey, inTree);
                    duplicateKey = false;
                }
            }
            if (itemKey.starts_with(ASSET_PATH_SCHEME) && !cut.empty() &&
                action("move_paste", "Paste", "Ctrl+V", pasteKey)) {
                queue(cut, itemKey, true);
                pasteKey = false;
            }
        }

        void target(
          editor_context &context,
          const asset_browser_panel &panel,
          const std::string &path,
          const kit::rect &area
        ) {
            const auto payload = kit::dragged_tile();
            if (!payload || cancelled || context.viewed_prefab() || context.project() == nullptr ||
                !context.play().is_editing() || kit::any_popup_open()) {
                return;
            }
            const auto at = kit::mouse_position();
            if (!at || !area.contains(*at) || !kit::window_takes_drop()) {
                return;
            }
            if (dragKey != *payload) {
                dragKey = *payload;
                dragged.clear();
                if (payload->starts_with(ASSET_PATH_SCHEME) ||
                    std::ranges::find(panel.mRows, dragKey, &asset_row::uuid) != panel.mRows.end()) {
                    dragged = capture(context, dragKey);
                }
            }
            if (dragged.empty() || std::ranges::find(dragged, path, &source::path) != dragged.end()) {
                return;
            }
            kit::painter::window().stroke(area, kit::colour_token::DROP_LINE, 0.0f, 2.0f);
            if (kit::mouse_released(kit::mouse_button::LEFT)) {
                queue(dragged, path, false);
                kit::focus_window();
            }
        }

        void send(editor_context &context, asset_browser_panel &panel) {
            request.set("dryRun", false);
            request.set("expected", preview.root()["expected"]);
            const auto result = support::run_command(context, "asset.move", std::move(request));
            step = phase::IDLE;
            if (!result.has_value()) {
                problem = result.get_error().message();
                return;
            }
            if (paste) {
                clear_cut();
            }
            picked.clear();
            anchor.clear();
            panel.mRowsBuilt = false;
        }

        void follow_folders(
          asset_browser_panel &panel,
          const editor_context::asset_folder_moves &moves,
          u64 revision
        ) {
            panel.mDiskFolders->moved(moves, revision);
            panel.mRowsBuilt = false;
            std::set<std::string, std::less<>> expanded = {};
            for (auto path : panel.mExpanded) {
                follow_folder_move(path, moves);
                expanded.insert(std::move(path));
            }
            panel.mExpanded = std::move(expanded);
            auto selected = panel.mTreeSelection;
            if (selected) {
                follow_folder_move(*selected, moves);
            }
            auto current = panel.mFolder;
            if (follow_folder_move(current, moves)) {
                panel.open_folder(std::move(current), true);
            }
            panel.mTreeSelection = std::move(selected);
        }

        /// <summary>
        /// The question about scripts that use an old path: those Conjure can update, and those left to do by hand.
        /// </summary>
        [[nodiscard]] prompt ask() {
            const auto moves = request.root()["moves"];
            const auto from = moves[usize(0)]["from"].as_string();
            const bool renames = moves.size() == 1 && core::vfs::path_utils::parent(from) ==
              core::vfs::path_utils::parent(moves[usize(0)]["to"].as_string());
            const bool folder = moves.size() == 1 && expectedFiles.empty();
            const std::string_view verb = renames ? "Rename" : "Move";
            const std::string_view subject = folder ? "Folder" : moves.size() == 1 ? "File" : "Files";

            std::map<std::string, std::vector<u64>, std::less<>> follow = {};
            std::map<std::string, std::vector<u64>, std::less<>> left = {};
            for (const auto use : preview.root()["uses"]) {
                auto &lines = use["rewrites"].as_bool() ? follow : left;
                lines[std::string(use["file"].as_string())].push_back(use["line"].as_u64());
            }
            prompt question(std::format("{} {}", verb, subject));
            if (moves.size() == 1) {
                string_builder line("The following scripts load ");
                line.append_asset_ref(from, folder ? icons::FOLDER : icons::of_asset(from));
                question.add_text_line(std::move(line.append(" by its path:")));
            } else {
                question.add_text_line("The following scripts use the old paths:");
            }
            const auto add = [&](const auto &files) {
                for (const auto &[file, lines] : files) {
                    string_builder line = {};
                    line.append_asset_ref(file);
                    // Line 0 stands for a file that could not be read.
                    line.append_note("   " + (lines.front() == 0 ? std::string("Can't be read") : line_numbers(lines)));
                    question.add_text_line(std::move(line));
                }
            };
            question.begin_content_box();
            add(follow);
            if (!left.empty()) {
                question.add_subtitle("Change by Hand");
                add(left);
            }
            question.end_content_box();
            const auto apply = [this](bool updates) {
                return [this, updates] {
                    if (updates) {
                        request.set("updateScripts", true);
                    }
                    step = phase::APPLY;
                };
            };
            if (preview.root()["scriptPaths"].as_u64() > 0) {
                question.add_button(std::format("{} and Update Paths", verb), button_look::PRIMARY, apply(true));
                question.add_button(std::format("{} Anyway", verb), button_look::PLAIN, apply(false));
            } else {
                question.add_button(std::format("{} Anyway", verb), button_look::PRIMARY, apply(false));
            }
            question.add_button("Cancel", button_look::PLAIN, [this] { step = phase::IDLE; });
            return question;
        }

        void draw(editor_context &context, asset_browser_panel &panel) {
            if (!context.project()) {
                return;
            }
            if (context.asset_database() != database || context.project()->root_directory() != project) {
                *this = move_state{};
                database = context.asset_database();
                project = context.project()->root_directory();
                folderMoves = context.on_asset_folders_moved().subscribe([this, &context, &panel](const auto &moves) {
                    if (context.asset_database() == database && context.project() != nullptr &&
                        context.project()->root_directory() == project) {
                        follow_folders(panel, moves, context.asset_folder_revision());
                    }
                });
            }
            const bool allowed = context.play().is_editing() && !kit::text_input_active() && !kit::any_popup_open() &&
              !kit::mouse_dragging(kit::mouse_button::LEFT) && step == phase::IDLE && !rename;
            renameKey = kit::shortcut(platform::key::F2) && allowed;
            cutKey = kit::shortcut(platform::key::X, platform::key_modifier_flags::CONTROL) && allowed;
            duplicateKey = kit::shortcut(platform::key::D, platform::key_modifier_flags::CONTROL) && allowed;
            if (const auto progress = context.undo_payloads().duplicate_progress()) {
                support::hint_line(*progress);
            }
            pasteKey = kit::shortcut(platform::key::V, platform::key_modifier_flags::CONTROL) && allowed;
            if (!kit::dragged_tile()) {
                cancelled = false;
                dragKey.clear();
                dragged.clear();
            }
            if (kit::application_focus_lost() || kit::key_pressed(platform::key::ESCAPE)) {
                cancelled = true;
                if (!kit::any_popup_open() && !kit::text_input_active() && !kit::application_focus_lost()) {
                    clear_cut();
                    problem.clear();
                    step = phase::IDLE;
                }
            }
            constexpr std::string_view DIALOG = "move_script_paths";
            if (step == phase::CHECKING) {
                const auto count = request.root()["moves"].size();
                support::hint_line(std::format("Checking {} {}…", count, count == 1 ? "item" : "items"));
                step = phase::PREVIEW;
            } else if (step == phase::PREVIEW) {
                // Paste or a delayed drop must not take another record that now owns the same file.
                for (const auto &[path, key] : expectedFiles) {
                    if (database->find_by_path(path) != core::uuid::parse(key)) {
                        step = phase::IDLE;
                        problem = std::format("{} has changed. Select it again.", path);
                        return;
                    }
                }
                auto result = support::run_command(context, "asset.move", request);
                if (!result.has_value()) {
                    step = phase::IDLE;
                    problem = result.get_error().message();
                } else {
                    preview = std::move(result).value();
                    if (preview.root()["scripts"].size() > 0) {
                        step = phase::QUESTION;
                        kit::open_popup(DIALOG);
                    } else {
                        step = phase::APPLY;
                    }
                }
            } else if (step == phase::APPLY) {
                send(context, panel);
            }
            if (step == phase::QUESTION) {
                kit::modal_dialog dialog(DIALOG);
                if (dialog.open()) {
                    if (ask().draw(dialog)) {
                        dialog.close();
                    }
                } else if (!kit::is_popup_open(DIALOG)) {
                    step = phase::IDLE;
                }
            }
            if (step == phase::APPLY && preview.root()["documents"].as_u64() > 0) {
                support::hint_line(std::format("Updating References ({})…", preview.root()["documents"].as_u64()));
            }
            if (!problem.empty()) {
                support::problem_line(problem);
            }
        }
    };

    asset_browser_panel::asset_browser_panel() :
        editor_panel("Assets"),
        mPictures(std::make_unique<asset_pictures>()),
        mClipKinds(std::make_unique<clip_kinds>()),
        mDiskFolders(std::make_unique<asset_folder_list>()),
        mMove(std::make_unique<move_state>()) {}

    asset_browser_panel::~asset_browser_panel() = default;

    void asset_browser_panel::request_delete(editor_context &context, std::string_view uuid, std::string_view path) {
        cancel_pending_delete();
        cancel_missing_delete();
        if (!is_open_scene(context, uuid)) {
            (void) send_delete(context, uuid, path, false, true);
            return;
        }
        const bool gone = file_presence(context, uuid) != editor::support::source_presence::THERE;
        // A scene that is used elsewhere gets one question: what happens to its references, and that it closes.
        if (!gone && context.play().is_editing() && send_delete(context, uuid, path, true, false)) {
            return;
        }
        mPendingDeleteUuid = std::string(uuid);
        mPendingDeletePath = std::string(path);
        mPendingDeleteGone = gone;
        mConfirmOpenRequested = true;
        note_question_checked(context);
    }

    bool asset_browser_panel::send_delete(
      editor_context &context,
      std::string_view uuid,
      std::string_view path,
      bool closesScene,
      bool confirmed
    ) {
        core::json::document args = core::json::object({{"asset", uuid}});
        if (closesScene) {
            args.set("closeOpenScene", true);
        }
        auto check = args;
        check.set("dryRun", true);
        check.set("resolutions", core::json::document::array());
        auto answer = ask_deletion(context, "asset.delete", check);
        if (!answer) {
            return false;
        }
        const auto rows = answer.value().root()["referenceRows"];
        if (rows.size() == 0) {
            if (confirmed) {
                support::fire_command(context, "asset.delete", std::move(args));
            }
            return confirmed;
        }
        // The parts of a file, such as a model's meshes, each get an answer in the table of the files in use, except
        // when a missing file leaves dead links: it can only be removed whole.
        const bool there = file_presence(context, uuid) == editor::support::source_presence::THERE;
        if (there || (rows.size() > 1 && !leaves_dead_links(rows))) {
            mPendingFolder = std::make_unique<folder_delete>();
            auto &question = *mPendingFolder;
            question.database = context.asset_database();
            question.assets = context.project()->assets_directory();
            question.file = path;
            question.closesScene = closesScene;
            question.choices.request = std::move(check);
            question.choices.show(std::move(answer.value()));
            return true;
        }
        mPendingMissing = std::make_unique<missing_delete>();
        mPendingMissing->uuid = uuid;
        mPendingMissing->path = path;
        mPendingMissing->closesScene = closesScene;
        mPendingMissing->choices.request = std::move(check);
        mPendingMissing->choices.show(std::move(answer.value()));
        mAskMissingRequested = true;
        (void) missing_delete_applies(context);
        note_question_checked(context);
        return true;
    }

    void asset_browser_panel::note_question_checked(editor_context &context) {
        mAskedDatabase = context.asset_database();
        mAskedRevision = mAskedDatabase != nullptr ? mAskedDatabase->revision() : 0;
    }

    bool asset_browser_panel::question_is_stale(editor_context &context) {
        const assets::asset_database *before = mAskedDatabase;
        const u64 revision = mAskedRevision;
        note_question_checked(context);
        return before != mAskedDatabase || revision != mAskedRevision;
    }

    void asset_browser_panel::confirm_pending_delete(editor_context &context) {
        if (!has_pending_delete()) {
            return;
        }
        // closeOpenScene is refused while playing or paused (WRONG_PLAY_STATE, D20): the question stays up until
        // play is stopped instead of turning into a request that cannot succeed.
        if (!context.play().is_editing()) {
            return;
        }
        // What was agreed to was for the file as the question found it: with it gone, the scene cannot come back.
        const bool gone = file_presence(context, mPendingDeleteUuid) != editor::support::source_presence::THERE;
        if (mPendingDeleteGone != gone) {
            mPendingDeleteGone = gone;
            return;
        }
        // Taken out first: the command closes the scene, and nothing here may outlive what it changes.
        const std::string uuid = std::move(mPendingDeleteUuid);
        const std::string path = std::move(mPendingDeletePath);
        cancel_pending_delete();
        (void) send_delete(context, uuid, path, true, true);
    }

    void asset_browser_panel::confirm_missing_delete(editor_context &context) {
        if (mPendingMissing == nullptr) {
            return;
        }
        auto state = std::move(mPendingMissing);
        mAskMissingRequested = false;
        if (context.asset_database() != mAskedDatabase || !is_registered(context, state->uuid) ||
            !context.play().is_editing() || (state->closesScene && !is_open_scene(context, state->uuid)) ||
            file_presence(context, state->uuid) != editor::support::source_presence::GONE) {
            return;
        }
        auto &choices = state->choices;
        const auto preview = choices.preview;   // until the choice has replaced it
        const auto rows = preview->root()["referenceRows"];
        const bool anyway = leaves_dead_links(rows);
        if (rows.size() != 1 && !anyway) {
            // Asked again after a refusal. Nothing uses the asset any more, or several parts of it are in use, which
            // take the table of the files in use.
            (void) send_delete(context, state->uuid, state->path, state->closesScene, true);
            return;
        }
        if (!choices.clear_all(context, anyway) || (choices.ready() && !choices.carry_out(context))) {
            mPendingMissing = std::move(state);     // the question stays, with the reason
        }
    }

    bool asset_browser_panel::missing_delete_applies(editor_context &context) {
        if (!has_pending_missing_delete()) {
            return false;
        }
        const editor::support::source_presence presence = file_presence(context, mPendingMissing->uuid);
        mPendingMissing->taken = presence == editor::support::source_presence::TAKEN;
        return presence != editor::support::source_presence::THERE;
    }

    void asset_browser_panel::cancel_missing_delete() noexcept {
        mPendingMissing.reset();
        mAskMissingRequested = false;
    }

    void asset_browser_panel::cancel_pending_delete() noexcept {
        mPendingDeleteUuid.clear();
        mPendingDeletePath.clear();
        mPendingDeleteGone = false;
        mConfirmOpenRequested = false;
    }

    bool asset_browser_panel::instantiate(editor_context &context, std::string_view uuid) {
        if (!context.has_scene() || context.viewed_prefab()) {
            return false;
        }
        instantiate_prefab(context, uuid);
        return true;
    }

    bool asset_browser_panel::open_asset(editor_context &context, std::string_view path, std::string_view uuid) {
        if (context.viewed_prefab() && !core::str::iends_with(path, PREFAB_SUFFIX)) {
            return false;
        }
        if (core::str::ends_with(path, SCENE_SUFFIX)) {
            // Not scene.open from here: the workspace opens it behind its unsaved-changes question.
            mOpenSceneRequest = std::string(path);
            return true;
        }
        if (core::str::iends_with(path, PREFAB_SUFFIX)) {
            request_prefab_view(context, core::uuid::parse(uuid).value_or(core::uuid{}));
            return true;
        }
        const assets::asset_database *database = context.asset_database();
        const auto id = core::uuid::parse(uuid);
        if (database == nullptr || !id.has_value()) {
            return false;
        }
        const auto record = database->find(*id);
        if (!record.has_value()) {
            return false;
        }
        if (is_script_asset(*record)) {
            open_asset_script(context, path, false);
            return true;
        }
        mPropertiesRequest = properties_request{std::string(uuid), true};
        return true;
    }

    std::optional<properties_request> asset_browser_panel::take_properties_request() noexcept {
        return std::exchange(mPropertiesRequest, std::nullopt);
    }

    std::optional<std::string> asset_browser_panel::take_open_scene_request() noexcept {
        return std::exchange(mOpenSceneRequest, std::nullopt);
    }

    void asset_browser_panel::offer_drop(std::span<const std::string> paths) {
        mDropOffer.assign(paths.begin(), paths.end());
        mDropTaken = false;
    }

    bool asset_browser_panel::withdraw_drop() noexcept {
        mDropOffer.clear();
        return std::exchange(mDropTaken, false);
    }

    void asset_browser_panel::import_files(editor_context &context, std::span<const std::string> paths) {
        if (importing()) {
            // One drop at a time: the progress dialog keeps a drop from reaching the panel, so only a caller that
            // goes around it gets here.
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: the dropped files are not imported: another drop is being imported");
            return;
        }
        drop_plan plan = plan_drop(context, paths, IMPORT_COUNT_CAP, import_folder(context));
        if (question_for(plan, IMPORT_COUNT_CAP).needed) {
            // Asked once for the whole drop; nothing is copied before the answer, which imports this plan.
            plan.reviewNames.reserve(plan.files.size());
            for (const auto &file : plan.files) {
                plan.reviewNames.push_back(file.assetPath);
            }
            mPendingPlan = std::make_unique<drop_plan>(std::move(plan));
            mImportList.reset();
            mImportQuestionRequested = true;
            return;
        }
        start_import(context, std::move(plan));
    }

    void asset_browser_panel::start_import(editor_context &context, drop_plan plan) {
        if (plan.single) {
            import_single(context, plan.files.front());
            return;
        }
        if (plan.files.empty() && plan.newFolders.empty()) {
            if (!plan.reported) {
                CONJURE_LOG_INFO(LOG_EDITOR, "The drop holds no files to import.");
            }
            return;
        }
        mImport = std::make_shared<drop_progress>();
        context.add_frame_task(std::make_unique<drop_import_task>(
          mImport,
          std::move(plan),
          IMPORT_FRAME_BUDGET_SECONDS,
          core::default_clock()
        ));
        // Opened at the panel's own level on the next draw: Import is pressed inside the question's modal scope.
        mProgressRequested = true;
    }

    bool asset_browser_panel::importing() const noexcept {
        return mImport != nullptr && mImport->running();
    }

    std::pair<usize, usize> asset_browser_panel::import_progress() const noexcept {
        if (!importing()) {
            return {0, 0};
        }
        return {mImport->done, mImport->total};
    }

    void asset_browser_panel::cancel_import() noexcept {
        if (importing()) {
            mImport->cancelRequested = true;
        }
    }

    void asset_browser_panel::cancel_pending_import() noexcept {
        mPendingPlan.reset();
        mImportList.reset();
        mImportQuestionRequested = false;
    }

    std::string asset_browser_panel::import_folder(editor_context &context) const {
        std::string folder = mFolder;
        while (!folder.empty() && !context.filesystem().exists(std::string(ASSET_PATH_SCHEME) + folder)) {
            folder = std::string(parent_folder(folder));
        }
        return folder;
    }

    void asset_browser_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void asset_browser_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mRowsDrawn = 0;
        if (!kit::dragged_tile()) {
            context.set_asset_drag({}, false);
        }
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        const assets::asset_database *database = context.asset_database();
        if (database == nullptr) {
            // The project went away with a confirmation up: there is nothing left to ask about, nor anywhere to
            // import a drop.
            cancel_pending_delete();
            cancel_missing_delete();
            mPendingFolder.reset();
            *mMove = move_state{};
            mTreeSelection.reset();
            cancel_pending_import();
            cancel_import();
            mDropOffer.clear();
            // The next database is listed afresh, whatever its address and revision.
            mRowsBuilt = false;
            if (shell.begin_content()) {
                const kit::empty_state_props props = {
                  .text = "No asset database (no project open, or a cooked project)",
                };
                (void) kit::empty_state(NO_DATABASE_KEY, props);
            }
            return;
        }
        const bool preview = context.viewed_prefab() != nullptr;
        if (preview) {
            mDropOffer.clear();
        }
        if (!mDropOffer.empty()) {
            // Files dropped on the window are taken here when the pointer is over this one (the workspace waited for
            // its position where the platform reports none with the drop) and no menu or dialog is open. Either way
            // the offer lasts one draw.
            const std::vector<std::string> dropped = std::exchange(mDropOffer, {});
            if (kit::window_takes_drop()) {
                mDropTaken = true;
                import_files(context, dropped);
            }
        }
        draw_strip(context);
        // Claimed every frame, as a route is honoured from the frame after it is claimed, and acted on while the list
        // or the tiles or the folder tree have the keyboard.
        const bool deletePressed = !preview && kit::shortcut(platform::key::DEL) && !kit::text_input_active() &&
          !kit::any_popup_open() && !kit::mouse_dragging(kit::mouse_button::LEFT);
        // The Delete item runs inside a row's context menu, Import inside the question: their dialogs open here, at the
        // panel's own level, on the next draw.
        if (!preview) {
            draw_delete_confirmation(context);
            draw_missing_question(context);
            draw_folder_question(context);
            mMove->draw(context, *this);
            draw_import_question(context);
            draw_import_progress();
        }
        if (mDiskFolders->update(context, database->revision()) && !shows_disk_folders()) {
            mRowsBuilt = false;
        }
        collect_rows(context, *database);
        mMove->finish_duplicate(*this);
        if (!shell.begin_content()) {
            return;
        }
        const bool awaitingList = mRows.empty() && mFilter.empty() && mDiskFolders->awaiting_first_pass();
        const bool otherFiles = mRows.empty() && mFilter.empty() && mDiskFolders->has_files(mFolder, mFilesSince);
        if (mRows.empty() && mFilter.empty() && mFolders.size() == 1 && !otherFiles && !awaitingList) {
            const kit::empty_state_props props = {.text = "No assets yet: import a file to add one"};
            (void) kit::empty_state(NO_ASSETS_KEY, props);
            return;
        }
        kit::split_view split(SPLIT_KEY, {.persistScope = "split:assets"});
        // In a panel too narrow for both, the list alone: a tree 0 wide would take the whole width (tree_view_props).
        if (split.first_width() >= 1.0f) {
            draw_folders(context, split.first_width(), deletePressed);
        }
        split.second();
        if (!preview && mMove->pasteKey && !mMove->cut.empty()) {
            mMove->queue(mMove->cut, std::string(ASSET_PATH_SCHEME) + mFolder, true);
        }
        if (awaitingList) {
            return;
        }
        if (otherFiles) {
            const kit::empty_state_props props = {
              .text = "Folder has no assets, but is not empty",
              .action = "Open in Explorer",
              .colour = kit::colour_token::STRONG,
            };
            if (kit::empty_state(EMPTY_FOLDER_KEY, props)) {
                open_asset_folder(context, mFolder);
            }
            return;
        }
        if (mRows.empty() && mFilter.empty()) {
            (void) kit::empty_state(EMPTY_FOLDER_KEY, {.text = "This folder is empty"});
            return;
        }
        if (mRows.empty()) {
            // The filter hides every asset: one action brings them back. Below the top it searched one folder only.
            const std::string text = mFolder.empty() ? std::string("No assets match the filter") :
              std::format("No assets in {} match the filter", mFolder);
            const kit::empty_state_props props = {
              .icon = "search",
              .text = text,
              .action = "Clear filter",
            };
            if (kit::empty_state(NO_MATCH_KEY, props)) {
                mFilter.clear();
            }
            return;
        }
        const bool tiles = context.user_settings().assetsView == assets_view::TILES;
        const bool keys = tiles ? draw_tiles(context) : draw_table(context);
        // The shared tile payload stays a single id for reference fields and folder moves.
        if (const auto drag = kit::dragged_tile()) {
            const bool multiple = mMove->picked.size() > 1 && mMove->picked.contains(*drag);
            const auto file = core::uuid::parse(*drag).value_or(core::uuid{});
            context.set_asset_drag(file, multiple);
            remember_script_drag(context, file);
        }
        if (keys && deletePressed && mMove->can_delete()) {
            delete_selected(context);
        }
        if (!preview && keys && (mMove->cutKey || mMove->renameKey || mMove->duplicateKey)) {
            const auto selected = std::ranges::find(mRows, mSelectedKey, &asset_row::key);
            if (selected != mRows.end()) {
                mMove->actions(context, *this, selected->selection_key(), false, false);
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void asset_browser_panel::draw_strip(editor_context &context) {
        const kit::token_set &tokens = kit::require_kit().tokens();
        kit::toolbar_strip strip(STRIP_KEY, kit::strip_size::TOOL);
        const f32 fieldHeight = tokens.px(kit::metric::ROW);

        // What the filter and the import field share: the strip without the view switch, Import, the three gaps
        // between the four and the padding at both ends.
        const kit::text_metrics &metrics = kit::require_kit().metrics();
        const kit::segmented_props views = {
          .items = VIEWS,
          .selected = static_cast<usize>(context.user_settings().assetsView),
          .size = kit::icon_button_size::HEADER,
        };
        const math::vec2 viewsSize = kit::measure(views, metrics, tokens);
        const kit::button_props importButton = {.label = "Import", .height = kit::control_height::TINY};
        const f32 shared = strip.bounds().width() - viewsSize.x - kit::measure(importButton, metrics, tokens).x -
          tokens.px(kit::metric::GAP_HEADER) * 3.0f - tokens.px(kit::metric::PAD_CONTROL) * 2.0f;

        // The filter narrows the rows as it is typed.
        const f32 filterWidth = std::clamp(
          std::floor(shared - kit::view_px(IMPORT_FIELD_LEAST_WIDTH, tokens)),
          kit::view_px(FILTER_LEAST_WIDTH, tokens),
          kit::view_px(FILTER_WIDTH, tokens)
        );
        const kit::rect filterSlot = strip.slot(filterWidth);
        const kit::search_field_props filter = {
          .placeholder = "Filter",
          .height = kit::field_height::SMALL,
          .live = true,
        };
        (void) kit::search_field(FILTER_KEY, mFilter, filter, centred_field(filterSlot, fieldHeight));

        // The open folder as a list or as tiles.
        const kit::rect viewsSlot = centred_field(strip.slot(viewsSize.x), viewsSize.y);
        if (const std::optional<usize> chosen = kit::segmented(VIEW_KEY, views, viewsSlot); chosen.has_value()) {
            choose_view(context, static_cast<assets_view>(*chosen));
        }

        // The file to import takes the room the filter, the views and Import leave; Enter in it imports, as Import
        // does. Live, so Import is enabled as soon as a path is typed. Its "..." picks any file (the importers are
        // engine-internal; import refuses a file none reads, with its reason) and only fills the field: Import or
        // Enter imports it.
        const kit::disabled_scope locked(context.viewed_prefab() != nullptr);
        const kit::rect importSlot = strip.spacer();
        const kit::path_field_props path = {
          .placeholder = "File to import (absolute, or relative to assets://)",
          .live = true,
        };
        const kit::edit_result typed = kit::path_field(
          IMPORT_FIELD_KEY,
          mImportPath,
          path,
          centred_field(importSlot, fieldHeight)
        );
        bool import = typed.submitted;
        {
            const kit::disabled_scope empty(mImportPath.empty());
            import = kit::button(IMPORT_KEY, importButton) || import;
        }
        (void) kit::tooltip(
          context.viewed_prefab() ? prefab_panel_notice(context) : "Imports the file into the project's assets"
        );
        // A path copied from a file manager often has quotes around it, here as in the dialogs' fields.
        const std::string_view source = support::trim_path_text(mImportPath);
        if (import && !context.viewed_prefab() && !source.empty()) {
            import_file(context, source, import_folder(context));
            mImportPath.clear();
        }
    }

    void asset_browser_panel::collect_rows(const editor_context &context, const assets::asset_database &database) {
        // Built again only when what the rows show may have changed, not on every draw (code sweep F530). The
        // revision is read before records(): a change landing between the two moves it on, and the next draw builds
        // again. The address alone is not trusted: a rebound engine's new database can reuse the old one's address
        // and reach the same revision; rebind() advances scene_generation(), which tells them apart. Whether a source
        // is stale is not shown, so the revision leaving it out loses nothing.
        const u64 revision = database.revision();
        const u64 types = registered_types_key(database.types());
        const u64 scene = context.scene_generation();
        if (mRowsBuilt && mBuiltDatabase == &database && mBuiltTypes == types && mBuiltScene == scene &&
            mBuiltFilter == mFilter && mBuiltFolder == mFolder) {
            const background_imports &imports = context.imports();
            if (mBuiltRevision == revision ||
                (imports.running() && imports.clock().now_seconds() - mBuiltAt < IMPORTING_ROWS_SECONDS)) {
                return;
            }
        }
        if (mBuiltDatabase != &database || mBuiltScene != scene || mBuiltFolder != mFolder) {
            mFilesSince = 0;
        } else if (mBuiltRevision != revision && mBuiltFilter.empty() && !mRows.empty() && !mRows.back().folder) {
            // The last listing includes the asset which may have just gone. Keep other folders' answers intact.
            mFilesSince = revision;
        }
        mRowsBuilt = true;
        if (mBuiltDatabase != &database) {
            mTreeSelection.reset();
        }
        mBuiltDatabase = &database;
        mBuiltRevision = revision;
        mBuiltTypes = types;
        mBuiltScene = scene;
        if (mBuiltFilter != mFilter) {
            mMove->picked.clear();
            mMove->anchor.clear();
            mMove->rename.reset();
        }
        mBuiltFilter = mFilter;
        mBuiltAt = context.imports().clock().now_seconds();
        // The project's primary assets: each path below assets:// and its record.
        const std::span<const assets::asset_mount> mounts = database.mounts();
        const std::vector<assets::asset_record> records = database.records();
        std::vector<listed_asset> listed = {};
        std::vector<std::string_view> pendingFolders = {};
        std::unordered_set<std::string_view> there = {};        // the paths of the assets whose files are there
        for (usize index = 0; index < records.size(); ++index) {
            const assets::asset_record &record = records[index];
            if (record.is_sub_asset()) {
                continue;
            }
            // Only the project's own assets are listed: the engine's content (its read-only mount) is not the game
            // maker's to reimport or delete.
            if (record.mountIndex >= mounts.size() || mounts[record.mountIndex].name != "assets") {
                continue;
            }
            const bool missing = record.status == assets::asset_record_status::MISSING_SOURCE;
            if (record.importerId.empty() && (missing || record.status == assets::asset_record_status::NO_IMPORTER)) {
                // The database has already walked this root, even if it is a link. Show the folder while the
                // first listing is on its way, without making the unknown file itself an asset or a missing row.
                if (!missing && mDiskFolders->awaiting_first_pass()) {
                    const std::string_view folder = parent_folder(record.relativePath);
                    if (!folder.empty() && !folder.starts_with('.') && folder.find("/.") == std::string_view::npos) {
                        pendingFolders.push_back(folder);
                    }
                }
                continue;
            }
            // The scripts of the game are the files that are there, and no reference names one by its record: a script
            // renamed outside the editor has its new row alone.
            if (missing && is_script_asset(record)) {
                continue;
            }
            if (!missing) {
                there.insert(record.relativePath);
            }
            listed.push_back({.path = record.relativePath, .record = index, .missing = missing});
        }
        // A file that was replaced leaves its record behind the new one's. Whoever looks for the file finds the new
        // one, so the old record has no row of its own.
        std::erase_if(listed, [&there](const listed_asset &asset) {
            return asset.missing && there.contains(asset.path);
        });
        collect_folders(listed, pendingFolders);
        mBuiltFolder = mFolder;
        // The rows, in the vector of the last build (its strings' memory reused where it suffices). The open folder's
        // own folders first; a filter lists assets alone, at every depth.
        usize count = 0;
        const auto next_row = [this, &count]() -> asset_row & {
            if (count == mRows.size()) {
                mRows.emplace_back();
            }
            return mRows[count++];
        };
        if (mFilter.empty()) {
            for (usize index = 1; index < mFolders.size(); ++index) {
                const folder_row &folder = mFolders[index];
                if (mFolders[folder.parent].path != mFolder) {
                    continue;
                }
                asset_row &row = next_row();
                row.path = std::format("{}{}", ASSET_PATH_SCHEME, folder.path);
                row.name = folder.name;
                row.type = folder.link ? "Link" : "Folder";
                row.status.clear();
                row.uuid.clear();
                row.key = core::hash::fnv1a64(row.path);
                row.hint = row.path;
                row.folder = true;
                row.model = false;
                row.script = false;
                row.tileIcon = folder.empty ? EMPTY_FOLDER_TILE_ICON : FOLDER_TILE_ICON;
                row.tileBand = kit::colour_token::CLEAR;
                row.picture = {};
                row.payloadHash = 0;
                row.clip = {};
                row.settingsHash = 0;
                row.empty = folder.empty;
                row.problem = false;
                row.waiting = false;
            }
        }
        const usize folderCount = count;
        const std::string below = mFolder.empty() ? std::string() : mFolder + "/";
        for (const auto &[path, recordIndex, missing] : listed) {
            if (!path.starts_with(below)) {
                continue;
            }
            const std::string_view name = std::string_view(path).substr(below.size());
            // Case is ignored for every letter that has one: "player" finds Player.prefab.json (code sweep F531),
            // "écran" finds Écran.png.
            const bool lists = mFilter.empty() ? name.find('/') == std::string_view::npos :
              core::str::icontains_unicode(name, mFilter);
            if (!lists) {
                continue;
            }
            const assets::asset_record &record = records[recordIndex];
            asset_row &row = next_row();
            row.path = std::format("{}{}", ASSET_PATH_SCHEME, path);
            row.name.assign(name);
            row.folder = false;
            row.script = is_script_asset(record);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            row.model = record.importerId == renderer::GLTF_IMPORTER_ID;
#endif
            row.problem = record.status != assets::asset_record_status::OK;
            // The type and the status as people read them ("Material", not "conjure.renderer.material"; "Missing
            // source", not MISSING_SOURCE); the importer's id where the type is not registered.
            const assets::asset_type_desc *type = database.types().find(record.type);
            const std::string_view typeName = type != nullptr ? std::string_view(type->name) :
              std::string_view(record.importerId);
            row.type.assign(title_of_type(typeName));
            const asset_tile_look look = look_of_asset(typeName);
            row.tileIcon = look.icon;
            row.tileBand = look.band;
            row.picture = look.icon == TEXTURE_TILE_ICON && !row.problem ? record.id : assets::asset_id();
            row.payloadHash = record.payloadHash;
            row.clip = look.icon == SOUND_TILE_ICON ? record.id : assets::asset_id();
            row.settingsHash = record.settingsHash;
            row.waiting = record.status == assets::asset_record_status::OK && database.is_import_deferred(record.id);
            row.status.assign(row.waiting ? WAITING_TITLE : title_of_status(assets::to_string(record.status)));
            row.uuid = record.id.to_string();
            row.key = core::hash::fnv1a64(row.uuid);
            row.hint = std::format("{}\n{}", row.path, row.uuid);
        }
        mRows.resize(count);
        std::sort(
          mRows.begin() + static_cast<std::ptrdiff_t>(folderCount),
          mRows.end(),
          [](const asset_row &left, const asset_row &right) {
              return left.path != right.path ? left.path < right.path : left.uuid < right.uuid;
          }
        );
        if (!mMove->picked.empty() || !mMove->anchor.empty()) {
            for (const auto &folder : mFolders) {
                if (!folder.path.empty() && (!folder.holdsMissing || !folder.empty ||
                    std::ranges::binary_search(mDiskFolders->folders(), folder.path))) {
                    there.insert(folder.path);
                }
            }
            std::unordered_set<std::string_view> recordsShown = {};
            for (const auto &row : mRows) {
                if (!row.folder) {
                    recordsShown.insert(row.uuid);
                }
            }
            const auto vanished = [&](std::string_view key) {
                return key.starts_with(ASSET_PATH_SCHEME) ? !there.contains(key.substr(ASSET_PATH_SCHEME.size())) :
                  !recordsShown.contains(key);
            };
            std::erase_if(mMove->picked, vanished);
            if (vanished(mMove->anchor)) {
                mMove->anchor.clear();
            }
        }
        if (mMove->rename && !mMove->tree) {
            const auto &item = *mMove->rename;
            const auto relative = std::string_view(item.path).substr(ASSET_PATH_SCHEME.size());
            const auto row = std::ranges::find(mRows, item.key, &asset_row::selection_key);
            if (row == mRows.end() || row->path != item.path || (!row->folder && !there.contains(relative))) {
                mMove->rename.reset();
            }
        }
        for (const asset_row &row : mRows) {
            if (is_selected(row)) {
                mSelectedPath = row.path;       // where the selected asset is now
            }
        }
    }

    void asset_browser_panel::reveal_file(editor_context &context, const assets::asset_id &id) {
        const auto *database = context.asset_database();
        if (database == nullptr) {
            return;
        }
        auto file = database->find(id);
        if (file && file->is_sub_asset()) {
            file = database->find(file->parentId);
        }
        if (!file || file->mountIndex >= database->mounts().size() ||
            database->mounts()[file->mountIndex].name != "assets") {
            return;
        }
        mFilter.clear();
        open_folder(std::string(parent_folder(file->relativePath)), true);
        mRowsBuilt = false;
        collect_rows(context, *database);
        const auto found = std::ranges::find(mRows, file->id.to_string(), &asset_row::uuid);
        if (found != mRows.end()) {
            select_for_move(static_cast<usize>(found - mRows.begin()), kit::select_mode::REPLACE);
            mRevealSelected = true;
        }
    }

    void asset_browser_panel::reveal_path(editor_context &context, std::string_view place) {
        const auto *database = context.asset_database();
        if (database == nullptr) {
            return;
        }
        constexpr std::string_view ROOT = "assets";
        if (!place.starts_with(ROOT)) {
            return;
        }
        place.remove_prefix(std::min(ROOT.size() + 1, place.size()));
        if (const auto id = database->find_by_path(std::format("{}{}", ASSET_PATH_SCHEME, place)); id) {
            reveal_file(context, *id);
            return;
        }
        mFilter.clear();
        open_folder(std::string(place), true);
    }

    void asset_browser_panel::select(const asset_row *row) {
        if (row != nullptr && !row->folder && (!mPropertiesRequest || !mPropertiesRequest->open)) {
            mPropertiesRequest = properties_request{row->uuid};
        }
        mSelectedKey = row != nullptr ? row->key : 0;
        mSelectedPath = row != nullptr ? row->path : std::string();
    }

    void asset_browser_panel::select_for_move(usize index, kit::select_mode mode) {
        // Entering a folder highlighted its tree row. Starting a content selection with Ctrl must
        // not silently move the parent along with a child.
        if (mTreeSelection && *mTreeSelection == mFolder && mMove->picked.size() == 1 &&
            mMove->picked.contains(std::string(ASSET_PATH_SCHEME) + mFolder)) {
            mMove->picked.clear();
            mMove->anchor.clear();
        }
        mTreeSelection.reset();
        mMove->choose(mRows, index, mode);
        const asset_row *chosen = index < mRows.size() ? &mRows[index] : nullptr;
        if (chosen != nullptr && !mMove->picked.contains(chosen->selection_key())) {
            const auto other = std::ranges::find_if(mRows, [this](const asset_row &entry) {
                return mMove->picked.contains(entry.selection_key());
            });
            chosen = other == mRows.end() ? nullptr : &*other;
        }
        select(chosen);
    }

    bool asset_browser_panel::is_selected(const asset_row &row) const noexcept {
        return !mSelectedPath.empty() && row.key == mSelectedKey;
    }

    void asset_browser_panel::collect_folders(
      std::span<const listed_asset> listed,
      std::span<const std::string_view> pending
    ) {
        // Each folder, and whether an asset lies in it or below it. One whose file is gone lies nowhere: its folder is
        // listed for its row, as an empty one.
        std::map<std::string, bool, folder_order> paths = {};
        const auto include = [&paths](std::string_view folder) {
            for (; !folder.empty(); folder = parent_folder(folder)) {
                if (!paths.try_emplace(std::string(folder), false).second) {
                    break;
                }
            }
        };
        for (const std::string &path : mDiskFolders->folders()) {
            include(path);
        }
        for (const std::string_view path : pending) {
            include(path);
        }
        std::set<std::string, std::less<>> withMissing = {};
        mLinkedFiles.clear();
        for (const listed_asset &asset : listed) {
            if (mDiskFolders->is_link(asset.path)) {
                mLinkedFiles.emplace(asset.path);
            }
            std::string_view folder = parent_folder(asset.path);
            if (asset.missing) {
                for (; !folder.empty(); folder = parent_folder(folder)) {
                    paths.try_emplace(std::string(folder), false);
                    withMissing.emplace(folder);
                }
                continue;
            }
            // The folders above one already marked were marked with it.
            for (; !folder.empty(); folder = parent_folder(folder)) {
                bool &holdsAsset = paths[std::string(folder)];
                if (holdsAsset) {
                    break;
                }
                holdsAsset = true;
            }
        }
        for (const auto &file : mLinkedFiles) {
            paths.erase(file);
        }
        while (!mFolder.empty() && (!paths.contains(mFolder) || mDiskFolders->is_link(mFolder))) {
            mFolder = std::string(parent_folder(mFolder));
            mTreeSelection.reset();
        }
        if (mTreeSelection && !paths.contains(*mTreeSelection)) {
            mTreeSelection.reset();
        }
        mFolders.clear();
        const bool allMissing = std::all_of(listed.begin(), listed.end(), [](const listed_asset &asset) {
            return asset.missing;
        });
        mFolders.push_back({.name = "assets", .empty = allMissing});
        for (const auto &[path, holdsAsset] : paths) {
            // The folder it lies in is the last one added, or one of those above it.
            const std::string_view above = parent_folder(path);
            usize parent = mFolders.size() - 1;
            while (parent != 0 && mFolders[parent].path != above) {
                parent = mFolders[parent].parent;
            }
            mFolders[parent].hasChildren = true;
            mFolders.push_back({
              .full = std::string(ASSET_PATH_SCHEME) + path,
              .path = path,
              .name = path.substr(above.empty() ? 0 : above.size() + 1),
              .parent = parent,
              .depth = static_cast<u16>(mFolders[parent].depth + 1),
              .empty = !holdsAsset,
              .holdsMissing = withMissing.contains(path),
                .link = mDiskFolders->is_link(path),
            });
        }
    }

    bool asset_browser_panel::shows_disk_folders() const {
        // Each folder, and whether the disk alone is why it shows: a folder with rows shows without being there.
        std::map<std::string_view, bool> shown = {};
        usize emptyShown = 0;
        for (usize index = 1; index < mFolders.size(); ++index) {
            if (mFolders[index].link != mDiskFolders->is_link(mFolders[index].path)) {
                return false;
            }
            const bool empty = mFolders[index].empty && !mFolders[index].holdsMissing;
            shown.emplace(mFolders[index].path, empty);
            emptyShown += empty ? 1u : 0u;
        }
        usize emptyOnDisk = 0;
        for (const std::string &path : mDiskFolders->folders()) {
            if (mDiskFolders->is_link(path) && mLinkedFiles.contains(path)) {
                continue;
            }
            const auto found = shown.find(path);
            if (found == shown.end()) {
                return false;
            }
            emptyOnDisk += found->second ? 1u : 0u;
        }
        return emptyOnDisk == emptyShown;
    }

    void asset_browser_panel::open_folder(std::string folder, bool reveal) {
        mTreeSelection.reset();
        if (mDiskFolders->is_link(folder)) {
            return;
        }
        mMove->picked.clear();
        mMove->anchor.clear();
        mMove->copies.clear();      // copies not listed yet are not to be selected on a later visit
        mMove->rename.reset();
        mFolder = std::move(folder);
        mFolderOpened = true;
        if (!reveal) {
            return;
        }
        for (std::string_view above = mFolder; !above.empty();) {
            above = parent_folder(above);
            mExpanded.emplace(above);
        }
        mRevealFolder = true;
    }

    void asset_browser_panel::draw_folders(editor_context &context, f32 width, bool deletePressed) {
        // The rows that show: a folder whose folders are closed hides everything below it.
        mShownFolders.clear();
        mFolderRows.assign(mFolders.size(), kit::NO_VIEW_ROW);
        std::optional<u16> closed = std::nullopt;
        usize openRow = kit::NO_VIEW_ROW;
        for (usize index = 0; index < mFolders.size(); ++index) {
            const folder_row &folder = mFolders[index];
            if (closed.has_value() && folder.depth > *closed) {
                continue;
            }
            closed.reset();
            if (!mExpanded.contains(folder.path)) {
                closed = folder.depth;
            }
            mFolderRows[index] = mShownFolders.size();
            if (folder.path == mFolder) {
                openRow = mShownFolders.size();
            }
            mShownFolders.push_back(index);
        }
        kit::tree_view_events events = {};
        bool keys = false;
        {
            const kit::tree_view_props props = {
              .rows = mShownFolders.size(),
              .size = math::vec2(width, 0.0f),
              .multiSelect = true,
              .keyed = true,
            };
            kit::tree_view tree(FOLDERS_KEY, props);
            if (!context.viewed_prefab() && mMove->rename && mMove->tree) {
                const auto it = std::ranges::find_if(mShownFolders, [this](usize index) {
                    return mFolders[index].full == mMove->rename->path;
                });
                if (it == mShownFolders.end()) {
                    mMove->rename.reset();
                } else {
                    const auto row = static_cast<usize>(it - mShownFolders.begin());
                    tree.rename(row, mMove->buffer, std::exchange(mMove->start, false));
                }
            }
            if (std::exchange(mRevealFolder, false)) {
                tree.reveal(openRow);
            }
            while (tree.step()) {
                for (usize shown = tree.first(); shown < tree.last(); ++shown) {
                    const usize index = mShownFolders[shown];
                    const folder_row &folder = mFolders[index];
                    tree.row(shown, {
                      .name = folder.name,
                      .icon = folder.empty ? EMPTY_FOLDER_ICON : FOLDER_ICON,
                      .badge = mMove->is_cut(folder.full) ? "Cut" : "",
                      .key = core::hash::fnv1a64(folder.path),
                      .parent = index == 0 ? kit::NO_VIEW_ROW : mFolderRows[folder.parent],
                      .depth = folder.depth,
                      .hasChildren = folder.hasChildren,
                      .expanded = folder.hasChildren && mExpanded.contains(folder.path),
                      .selected = mMove->picked.contains(folder.full) ||
                        (mTreeSelection ? folder.path == *mTreeSelection : shown == openRow),
                      .payload = index == 0 || context.viewed_prefab() ? std::string_view() :
                        std::string_view(folder.full),
                    });
                    mMove->target(context, *this, folder.full, tree.last_fill());
                }
            }
            events = tree.events();
            keys = tree.has_keyboard();
        }
        const auto path_of = [this](usize row) -> const std::string & {
            return mFolders[mShownFolders[row]].path;
        };
        if (!context.viewed_prefab() && mMove->tree) {
            mMove->finish_rename(events.rename);
        }
        if (events.select.has_value()) {
            const auto row = events.select->row;
            const auto mode = events.select->mode;
            if (row < mShownFolders.size()) {
                const auto &folder = mFolders[mShownFolders[row]];
                if (mode == kit::select_mode::REPLACE || row == 0) {
                    open_folder(folder.path, false);
                    mTreeSelection = folder.path;
                    if (row != 0) {
                        mMove->anchor = folder.full;
                        mMove->picked.insert(folder.full);
                    }
                } else if (mode == kit::select_mode::TOGGLE) {
                    if (mMove->picked.erase(folder.full) == 0) {
                        mMove->picked.insert(folder.full);
                    }
                    mMove->anchor = folder.full;
                    mTreeSelection = mMove->picked.contains(folder.full) ? std::optional(folder.path) : std::nullopt;
                } else {
                    const auto first = std::ranges::find_if(mShownFolders, [this](usize index) {
                        return mFolders[index].full == mMove->anchor;
                    });
                    const auto start = first == mShownFolders.end() ? row :
                      static_cast<usize>(first - mShownFolders.begin());
                    if (mode == kit::select_mode::RANGE) {
                        mMove->picked.clear();
                    }
                    for (usize index = std::min(start, row); index <= std::max(start, row); ++index) {
                        if (index != 0) {
                            mMove->picked.insert(mFolders[mShownFolders[index]].full);
                        }
                    }
                    mTreeSelection = folder.path;
                }
            } else {
                mTreeSelection.reset();
                mMove->picked.clear();
                mMove->anchor.clear();
            }
        }
        std::optional<kit::tree_toggle> toggle = events.toggle;
        if (!toggle.has_value() && events.activate.has_value() && *events.activate < mShownFolders.size()) {
            // A double click, or Enter, turns the row over, as its chevron does.
            toggle = kit::tree_toggle{*events.activate, !mExpanded.contains(path_of(*events.activate))};
        }
        if (toggle.has_value() && toggle->row < mShownFolders.size()) {
            if (toggle->expand) {
                mExpanded.insert(path_of(toggle->row));
            } else {
                const std::string path = path_of(toggle->row);
                mExpanded.erase(path);
                if (path.empty() ? !mFolder.empty() : mFolder.starts_with(path + "/")) {
                    // It would hide the open folder: the one collapsed is opened, so the tree always shows which is.
                    open_folder(path, false);
                }
            }
        }
        if (events.context && *events.context < mShownFolders.size()) {
            mTreeMenuPath = path_of(*events.context);
            mTreeMenuAt = events.contextAt;
            kit::open_popup(TREE_MENU_KEY);
        }
        const auto visible = [this](const std::string &path) {
            return std::any_of(mShownFolders.begin(), mShownFolders.end(), [&](usize index) {
                return mFolders[index].path == path;
            });
        };
        const kit::popup_menu menu(TREE_MENU_KEY, {.anchor = kit::rect{mTreeMenuAt, mTreeMenuAt}});
        if (menu.open()) {
            if (!visible(mTreeMenuPath)) {
                kit::close_current_popup();
                return;
            }
            const auto path = std::string(ASSET_PATH_SCHEME) + mTreeMenuPath;
            const kit::disabled_scope locked(prefab_menu_notice(context));
            mMove->actions(context, *this, path, true, true);
            draw_folder_delete(context, path);
        } else if (!context.viewed_prefab() && keys &&
          (mMove->renameKey || mMove->cutKey || mMove->pasteKey || mMove->duplicateKey) &&
                   mTreeSelection && visible(*mTreeSelection)) {
            mMove->actions(context, *this, std::string(ASSET_PATH_SCHEME) + *mTreeSelection, true, false);
        } else if (keys && deletePressed && mMove->can_delete() && mTreeSelection && visible(*mTreeSelection)) {
            request_folder_delete(context, std::string(ASSET_PATH_SCHEME) + *mTreeSelection);
        }
    }

    std::string_view asset_browser_panel::title_of_type(std::string_view name) {
        for (const worded_title &known : mTypeTitles) {
            if (known.name == name) {
                return known.title;
            }
        }
        mTypeTitles.push_back({std::string(name), display::asset_type_title(name)});
        return mTypeTitles.back().title;
    }

    std::string_view asset_browser_panel::title_of_status(std::string_view name) {
        for (const worded_title &known : mStatusTitles) {
            if (known.name == name) {
                return known.title;
            }
        }
        mStatusTitles.push_back({std::string(name), display::asset_status_title(name)});
        return mStatusTitles.back().title;
    }

    std::optional<usize> asset_browser_panel::row_to_reveal() {
        if (!std::exchange(mRevealSelected, false) || mSelectedPath.empty()) {
            return std::nullopt;
        }
        const auto row = std::find_if(mRows.begin(), mRows.end(), [this](const asset_row &entry) {
            return is_selected(entry);
        });
        return row == mRows.end() ? std::nullopt : std::optional<usize>(static_cast<usize>(row - mRows.begin()));
    }

    void asset_browser_panel::delete_selected(editor_context &context) {
        const auto row = std::find_if(mRows.begin(), mRows.end(), [this](const asset_row &entry) {
            return is_selected(entry);
        });
        if (row == mRows.end()) {
            return;
        }
        if (row->folder) {
            request_folder_delete(context, row->path);
        } else {
            request_delete(context, row->uuid, row->path);
        }
    }

    bool asset_browser_panel::draw_table(editor_context &context) {
        // A double click or Enter opens a row. Both views carry its uuid, independent of sorting and filtering.
        const std::optional<usize> shown = row_to_reveal();
        const kit::table_view_props props = {
          .columns = COLUMNS,
          .rows = mRows.size(),
          .selectable = true,
          .dragSource = !context.viewed_prefab() || context.viewed_prefab()->writable,
          .keyed = true,
          .persistScope = "table:assets",
          .toTop = std::exchange(mFolderOpened, false) && !shown.has_value(),
        };
        kit::table_view table(TABLE_KEY, props);
        if (shown.has_value()) {
            table.reveal(*shown);
        }
        mMenuDrawn = false;
        mClipKinds->begin();
        std::optional<usize> opened = std::nullopt;
        while (table.step()) {
            for (usize index = table.first(); index < table.last(); ++index) {
                const asset_row &entry = mRows[index];
                const kit::table_row_props rowProps = {
                  .selected = is_selected(entry) || mMove->picked.contains(entry.selection_key()),
                  .payload = entry.selection_key(),
                  .dragLabel = entry.name,
                  .key = entry.key,
                  .allowOverlap = mMove->editing(entry),
                };
                const kit::table_row row(table, index, rowProps);
                if (row.activated() && !mMove->editing(entry)) {
                    opened = index;
                }
                // The row is the item submitted last for each of these (a popup's or tooltip's window gives the item
                // back as it ends).
                draw_row_menu(context, entry, index);
                (void) kit::tooltip(entry.hint);
                const bool editing = !context.viewed_prefab() && mMove->editing(entry);
                if (!editing && (row.pressed() || row.reached())) {
                    const auto held = kit::modifiers_held();
                    const bool ctrl = has_flag(held, platform::key_modifier_flags::CONTROL);
                    const bool shift = has_flag(held, platform::key_modifier_flags::SHIFT);
                    // Only a press toggles. Ctrl and an arrow move focus without changing the picks.
                    if (shift) {
                        select_for_move(index, ctrl ? kit::select_mode::RANGE_ADD : kit::select_mode::RANGE);
                    } else if (row.pressed() || !ctrl) {
                        select_for_move(index, ctrl ? kit::select_mode::TOGGLE : kit::select_mode::REPLACE);
                    }
                }
                if (entry.folder) {
                    mMove->target(context, *this, entry.path, row.bounds());
                }
                // File names in the code font (3.16.2: MONO for values and paths); the rest in the UI font.
                const bool cut = mMove->is_cut(entry.selection_key());
                const auto icon = entry.folder ? (entry.empty ? EMPTY_FOLDER_ICON : FOLDER_ICON) : FILE_ICON;
                if (editing) {
                    const auto area = row.draw_icon(0, icon, cut);
                    if (!area.empty()) {
                        mMove->field(area);
                    }
                } else {
                    const auto role = entry.folder ? kit::type_role::BODY : kit::type_role::MONO;
                    const auto colour = cut ? kit::colour_token::DIMMED_TEXT : kit::colour_token::BODY_TEXT;
                    row.icon_text(0, icon, entry.name, role, colour);
                }
                // An audio clip says which kind it is, once that is read.
                const clip_kind_shown kind = kind_of(context, entry);
                row.text(1, kind == clip_kind_shown::UNKNOWN ? std::string_view(entry.type) : title_of_kind(kind));
                const kit::colour_token status = entry.problem ? kit::colour_token::WARNING : kit::colour_token::MUTED;
                row.text(2, cut ? "Cut" : std::string_view(entry.status), kit::type_role::BODY, status);
                ++mRowsDrawn;
            }
        }
        mClipKinds->end(context);
        if (!mMenuDrawn) {
            mMenuTarget.clear();
        }
        const bool keys = table.has_keyboard();
        if (opened.has_value()) {
            open_row(context, *opened);
        }
        return keys;
    }

    bool asset_browser_panel::draw_tiles(editor_context &context) {
        kit::grid_view_events events = {};
        bool keys = false;
        mClipKinds->begin();
        // A filter lists assets of many folders: a second line says which.
        const bool notes = !mFilter.empty();
        const std::optional<usize> shown = row_to_reveal();
        const f32 side = kit::require_kit().tokens().px(kit::metric::THUMBNAIL) * kit::framebuffer_scale().x;
        mPictures->begin(context, static_cast<u32>(std::clamp(std::ceil(side), 1.0f, 4096.0f)));
        {
            const kit::grid_view_props props = {
              .tiles = mRows.size(),
              .multiSelect = true,
              .dragSource = !context.viewed_prefab() || context.viewed_prefab()->writable,
              .keyed = true,
              .bands = true,
              .notes = notes,
              .toTop = std::exchange(mFolderOpened, false) && !shown.has_value(),
            };
            kit::grid_view grid(TILES_KEY, props);
            if (shown.has_value()) {
                grid.reveal(*shown);
            }
            while (grid.step()) {
                for (usize index = grid.first(); index < grid.last(); ++index) {
                    const asset_row &entry = mRows[index];
                    // What is wrong, or still to come, leads the tooltip: the list says it in its Status column.
                    const bool isNoted = entry.problem || entry.waiting;
                    const bool editing = !context.viewed_prefab() && mMove->editing(entry);
                    const bool cut = mMove->is_cut(entry.selection_key());
                    const std::string noted = isNoted ? std::format("{}: {}", entry.status, entry.hint) :
                      (cut ? "Cut\n" + entry.hint : std::string());
                    grid.tile(index, {
                      .caption = entry.folder ? std::string_view(entry.name) :
                        asset_tile_caption(entry.name, entry.tileIcon),
                      .note = notes ? asset_tile_folder(entry.name) : std::string_view(),
                      .icon = kind_of(context, entry) == clip_kind_shown::MUSIC ? MUSIC_TILE_ICON : entry.tileIcon,
                      .hint = isNoted || cut ? noted : entry.hint,
                      .payload = entry.selection_key(),
                      .thumbnail = entry.picture.is_null() ? 0 :
                        mPictures->show(context, entry.picture, entry.payloadHash),
                      .key = entry.key,
                      .band = entry.tileBand,
                      .mark = entry.problem ? PROBLEM_ICON : std::string_view(),
                      .selected = is_selected(entry) || mMove->picked.contains(entry.selection_key()),
                      .dimmed = isNoted || cut,
                      .editing = editing,
                    });
                    if (entry.folder) {
                        mMove->target(context, *this, entry.path, grid.last_tile().fill);
                    }
                    if (editing) {
                        const kit::id_scope scope(entry.key);
                        mMove->field(grid.last_tile().caption);
                    }
                    ++mRowsDrawn;
                }
            }
            events = grid.events();
            keys = grid.has_keyboard();
        }
        mPictures->end(context);
        mClipKinds->end(context);
        if (events.select.has_value()) {
            const usize row = events.select->row;
            select_for_move(row, events.select->mode);
        }
        if (events.context.has_value() && *events.context < mRows.size()) {
            // The menu acts on its tile, which it selects.
            const asset_row &entry = mRows[*events.context];
            if (!mMove->picked.contains(entry.selection_key())) {
                mMove->choose(mRows, *events.context, kit::select_mode::REPLACE);
            }
            select(&entry);
            mMenuTarget = entry.selection_key();
            mTileMenuAt = events.contextAt;
            kit::open_popup(TILE_MENU_KEY);
        }
        draw_tile_menu(context);
        if (events.activate.has_value() && !mMove->rename && mMove->step == move_state::phase::IDLE) {
            open_row(context, *events.activate);
        }
        return keys;
    }

    void asset_browser_panel::draw_tile_menu(editor_context &context) {
        const kit::popup_menu menu(TILE_MENU_KEY, {.anchor = kit::rect{mTileMenuAt, mTileMenuAt}});
        if (!menu.open()) {
            return;
        }
        const auto row = std::find_if(mRows.begin(), mRows.end(), [this](const asset_row &entry) {
            return entry.selection_key() == mMenuTarget;
        });
        if (row == mRows.end()) {
            kit::close_current_popup();
            return;
        }
        draw_menu_items(context, *row);
    }

    void asset_browser_panel::open_row(editor_context &context, usize index) {
        if (index >= mRows.size()) {
            return;
        }
        const asset_row &entry = mRows[index];
        select(&entry);
        if (entry.folder) {
            open_folder(entry.path.substr(ASSET_PATH_SCHEME.size()), true);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        } else if (entry.tileIcon == TEXTURE_TILE_ICON || entry.tileIcon == "tile.environment") {
            mPropertiesRequest = properties_request{entry.uuid, true, true};
        } else if (entry.model) {
            mPropertiesRequest = properties_request{.uuid = entry.uuid, .open = true, .model = true};
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        } else if (entry.tileIcon == SOUND_TILE_ICON) {
            mPropertiesRequest = properties_request{.uuid = entry.uuid, .open = true, .sound = true};
#endif
        } else {
            (void) open_asset(context, entry.path, entry.uuid);
        }
    }

    void asset_browser_panel::choose_view(editor_context &context, assets_view view) {
        if (context.user_settings().assetsView == view) {
            return;
        }
        context.user_settings().assetsView = view;
        // The other view was last drawn before this one, maybe in another folder: it goes to the selected row, or to
        // its top without one.
        mRevealSelected = true;
        mFolderOpened = true;
        if (view != assets_view::TILES) {
            mPictures->clear(context);
        }
        if (context.viewed_prefab() || !context.keeps_column_widths()) {
            return;
        }
        const core::result<editor_user_settings> written = update_user_settings(
          context.user_config_directory(),
          [view](editor_user_settings &settings) {
              settings.assetsView = view;
          }
        );
        if (!written.has_value() && !context.user_config_directory().empty() && !std::exchange(mViewWarned, true)) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text(
                "Couldn't save the Assets view.",
                written.get_error().message(),
                support::SESSION_CHOICE
              )
            );
        }
    }

    void asset_browser_panel::draw_row_menu(editor_context &context, const asset_row &row, usize index) {
        const kit::context_menu menu(MENU_KEY);
        if (!menu.open()) {
            return;
        }
        // The popup belongs to the asset, and stays where it opened. Rows that come or go above it (a folder made
        // meanwhile) put another asset beside it: the menu closes, rather than look like that one's.
        const auto &target = row.selection_key();
        if (mMenuTarget == target && mMenuRow != index) {
            kit::close_current_popup();
            return;
        }
        mMenuTarget = target;
        mMenuRow = index;
        mMenuDrawn = true;
        if (!mMove->picked.contains(row.selection_key())) {
            mMove->choose(mRows, index, kit::select_mode::REPLACE);
        }
        // The menu acts on its row, which it selects.
        select(&row);
        draw_menu_items(context, row);
    }

    clip_kind_shown asset_browser_panel::kind_of(editor_context &context, const asset_row &row) {
        return row.clip.is_null() ? clip_kind_shown::UNKNOWN :
          mClipKinds->kind_of(context, row.clip, row.settingsHash, row.payloadHash);
    }

    void asset_browser_panel::draw_menu_items(editor_context &context, const asset_row &row) {
        const kit::disabled_scope locked(prefab_menu_notice(context));
        if (row.folder) {
            mMove->actions(context, *this, row.path, false, true);
            draw_folder_delete(context, row.path);
            return;
        }
        if (kit::menu_item(PROPERTIES_ITEM, {.label = "Properties"})) {
            mPropertiesRequest = properties_request{row.uuid, true};
        }
        mMove->actions(context, *this, row.uuid, false, true, row.script);
        if (row.script) {
            if (kit::menu_item(OPEN_SCRIPT_ITEM, {.label = "Open script"})) {
                open_asset_script(context, row.path, false);
            }
            kit::menu_separator();
        }
        if (kit::menu_item(REIMPORT_ITEM, {.label = "Reimport"})) {
            support::fire_command(context, "asset.reimport", core::json::object({{"asset", row.uuid}}));
        }
        if (!row.clip.is_null()) {
            // The kind it is not. The import that takes the setting makes the change one undo step.
            const bool music = kind_of(context, row) == clip_kind_shown::MUSIC;
            const kit::menu_item_props change = {
              .label = music ? "Change to sound" : "Change to music",
              .enabled = !row.problem,
            };
            if (kit::menu_item(CLIP_KIND_ITEM, change)) {
                const core::json::document options = core::json::object({{CLIP_KIND, music ? SOUND_KIND : MUSIC_KIND}});
                support::fire_command(
                  context,
                  "asset.import",
                  core::json::object({{"source", row.path}, {"options", options}})
                );
            }
        }
        if (core::str::ends_with(row.path, SCENE_SUFFIX) && kit::menu_item(OPEN_SCENE_ITEM, {.label = "Open scene"})) {
            (void) open_asset(context, row.path, row.uuid);
        }
        if (row.model) {
            const kit::menu_item_props create = {
              .label = "Create prefab",
              .enabled = !row.problem && context.play().is_editing(),
            };
            if (kit::menu_item(CREATE_PREFAB_ITEM, create)) {
                create_model_prefab(context, row.uuid);
            }
        }
        if (core::str::ends_with(row.path, PREFAB_SUFFIX)) {
            // A disabled item never presses, not even through an activation by id.
            const kit::menu_item_props place = {.label = "Instantiate", .enabled = context.has_scene()};
            if (kit::menu_item(INSTANTIATE_ITEM, place)) {
                (void) instantiate(context, row.uuid);
            }
        }
        draw_location(context, row.path, &row);
        if (kit::menu_item(DELETE_ITEM, {.label = "Delete", .shortcut = "Del", .emphasis = kit::tone::ERR})) {
            request_delete(context, row.uuid, row.path);
        }
    }

    void asset_browser_panel::draw_location(editor_context &context, const std::string &path, const asset_row *file) {
        const auto &picked = mMove->picked;
        const bool multiple = picked.size() > 1 && picked.contains(file ? file->uuid : path);
        const bool hasFolder = !file || (multiple && std::ranges::any_of(picked, [](const std::string &key) {
            return key.starts_with(ASSET_PATH_SCHEME);
        }));
        const auto *project = context.project();
        const auto root = project ? project->assets_directory() : std::filesystem::path();
        const auto relative = std::string_view(path).substr(ASSET_PATH_SCHEME.size());
        const auto source = root / support::path_from_utf8(relative);
        std::error_code error = {};
        const bool present = project && (file ?
          std::filesystem::is_regular_file(core::native_path(source), error) :
          std::filesystem::is_directory(core::native_path(source), error));
        if (file || path != ASSET_PATH_SCHEME || !mMove->cut.empty()) {
            kit::menu_separator();
        }
        constexpr auto REVEAL = CONJURE_PLATFORM_WINDOWS ? "Open in Explorer" : "Show in folder";
        if (kit::menu_item(SHOW_IN_FOLDER_ITEM, {.label = REVEAL, .enabled = present})) {
            if (!file) {
                open_asset_folder(context, relative);
            } else if (file->script) {
                open_asset_script(context, path, true);
            } else if (const auto &open = context.file_opener()) {
                const auto shown = open(source, true);
                if (!shown.has_value()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR, "{}", support::failure_text("Couldn't show the file.", shown.get_error().message())
                    );
                }
            } else {
                CONJURE_LOG_WARN(LOG_EDITOR, "This session has no desktop to show files on.");
            }
        }
        const bool disk = kit::menu_item(COPY_PATH_ITEM, {.label = "Copy Path", .enabled = project != nullptr});
        const bool asset = kit::menu_item(COPY_RELATIVE_ITEM, {.label = "Copy Relative Path"});
        const bool uuid = kit::menu_item(COPY_UUID_ITEM, {.label = "Copy UUID", .enabled = !hasFolder});
        kit::menu_separator();
        if (!disk && !asset && !uuid) {
            return;
        }

        std::string lines = {};
        const auto append = [&](std::string_view name, std::string_view id) {
            if (!lines.empty()) {
                lines += '\n';
            }
            if (disk) {
                name.remove_prefix(ASSET_PATH_SCHEME.size());
                lines += support::native_path_text(name.empty() ? root : root / support::path_from_utf8(name));
            } else {
                lines += uuid ? id : name;
            }
        };
        if (multiple) {
            // Match display order. The tree also allows picking folders outside the table's current directory.
            for (const auto &folder : mFolders) {
                if (picked.contains(folder.full)) {
                    append(folder.full, {});
                }
            }
            for (const auto &row : mRows) {
                if (!row.folder && picked.contains(row.uuid)) {
                    append(row.path, row.uuid);
                }
            }
        } else {
            append(path, file ? std::string_view(file->uuid) : std::string_view());
        }
        kit::set_clipboard_text(lines);
    }

    void asset_browser_panel::draw_folder_delete(editor_context &context, const std::string &path) {
        draw_location(context, path, nullptr);
        const auto reason = folder_delete_block(context, path);
        if (kit::menu_item(DELETE_ITEM, {
              .label = "Delete", .shortcut = "Del", .emphasis = kit::tone::ERR, .enabled = reason.empty()
            })) {
            request_folder_delete(context, path);
        }
        if (!reason.empty()) {
            (void) kit::tooltip(reason);
        }
    }

    void asset_browser_panel::request_folder_delete(editor_context &context, const std::string &path) {
        if (mPendingFolder) {
            return;
        }
        const auto blocked = folder_delete_block(context, path);
        if (!blocked.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", blocked);
            return;
        }
        auto args = core::json::object({
          {"path", path}, {"dryRun", true}, {"resolutions", core::json::document::array()}
        });
        auto answer = ask_deletion(context, "asset.delete_folder", args);
        if (!answer) {
            return;
        }
        mPendingFolder = std::make_unique<folder_delete>();
        mPendingFolder->database = context.asset_database();
        mPendingFolder->assets = context.project()->assets_directory();
        mPendingFolder->choices.show(std::move(answer.value()));
        mPendingFolder->choices.request = std::move(args);
        const auto preview = mPendingFolder->choices.preview->root();
        if (preview["fileCountWithMeta"].as_u64() == 0 && preview["links"].as_u64() == 0 &&
            preview["usedCount"].as_u64() == 0 && preview["referenceRows"].size() == 0 &&
            !preview["permanent"].as_bool()) {
            confirm_folder_delete(context);
        }
    }

    void asset_browser_panel::confirm_folder_delete(editor_context &context) {
        auto question = std::move(mPendingFolder);
        auto &choices = question->choices;
        const auto preview = choices.preview->root();
        const bool resolve = preview["referenceRows"].size() != 0;
        if (!resolve && !question->file.empty()) {
            // Asked again after a refusal, and nothing uses the file any more.
            const auto asset = choices.request.root()["asset"].as_string();
            (void) send_delete(context, asset, question->file, question->closesScene, true);
            return;
        }
        const std::string path(preview["path"].as_string());
        protocol_request request = {};
        request.command = choices.command();
        if (resolve) {
            if (!choices.ready() || !context.play().is_editing()) {
                return;
            }
            request.args = choices.confirmed();
        } else {
            request.args = core::json::object({
                {"path", path}, {"expected", preview["listingExpected"]},
                {"referenceRevision", preview["referenceRevision"]}
            });
            request.allowUnrecorded = preview["permanent"].as_bool();
        }
        const auto result = support::run_request(context, request);
        if (!result.has_value()) {
            // Not when the window asks about the missing undo: that question sends the same request again.
            if (resolve && !context.unrecorded_prompt().has_value()) {
                const std::string asset(choices.request.root()["asset"].as_string());
                if (question->closesScene &&
                    file_presence(context, asset) != editor::support::source_presence::THERE) {
                    // The open scene is the only copy now, which this question does not say. Another one does.
                    request_delete(context, asset, question->file);
                    return;
                }
                choices.refuse(context, result.get_error().message());
                mPendingFolder = std::move(question);
            }
            return;
        }
        if (!result.value().root()["folder"].as_bool() || result.value().root()["retained"].as_bool()) {
            return;
        }
        const auto relative = path.substr(ASSET_PATH_SCHEME.size());
        mDiskFolders->removed(relative, context.asset_folder_revision());
        mRowsBuilt = false;
        mTreeSelection.reset();
        if (mSelectedPath == path || mSelectedPath.starts_with(path + "/")) {
            select(nullptr);
        }
        if (mFolder == relative || mFolder.starts_with(relative + "/")) {
            open_folder(std::string(parent_folder(relative)), true);
        }
    }

    void asset_browser_panel::draw_folder_question(editor_context &context) {
        if (mPendingFolder && std::exchange(mPendingFolder->requested, false)) {
            kit::open_popup(FOLDER_DIALOG_KEY);
        }
        kit::modal_dialog dialog(FOLDER_DIALOG_KEY);
        if (!dialog.open()) {
            if (mPendingFolder && !kit::is_popup_open(FOLDER_DIALOG_KEY)) {
                mPendingFolder.reset();
            }
            return;
        }
        if (!mPendingFolder || context.asset_database() != mPendingFolder->database || context.project() == nullptr ||
            context.project()->assets_directory() != mPendingFolder->assets) {
            mPendingFolder.reset();
            dialog.close();
            return;
        }
        auto &choices = mPendingFolder->choices;
        const auto snapshot = choices.preview;  // a choice replaces it while the question is drawn
        const auto preview = snapshot->root();
        const auto single = !mPendingFolder->file.empty();
        const auto path = single ? std::string_view(mPendingFolder->file) : preview["path"].as_string();
        if (single && mPendingFolder->closesScene && !is_open_scene(context,
              choices.request.root()["asset"].as_string())) {
            dialog.close();
            mPendingFolder.reset();
            return;
        }
        if (leaves_dead_links(preview["referenceRows"])) {
            // Since the table came up, something uses the missing file that can't be cleared. Its own question has
            // Remove Anyway for that.
            const auto question = std::move(mPendingFolder);
            dialog.close();
            const auto asset = question->choices.request.root()["asset"].as_string();
            (void) send_delete(context, asset, question->file, question->closesScene, false);
            return;
        }
        const auto count = preview["fileCount"].as_u64();
        const auto used = preview["referenceRows"].size();
        const bool permanent = !used && preview["permanent"].as_bool();
        const std::string_view subject = single ? "File" : "Folder";
        prompt question(
          std::format("{} {}", permanent ? "Permanently Delete" : "Delete", subject),
          permanent || (mPendingFolder->closesScene && context.scene_dirty()) ? icons::IMPORTANT : icons::NONE
        );
        string_builder line = {};
        if (used != 0) {
            line.append(used == 1 ? "The following file is still in use:" : "The following files are still in use:");
        } else {
            line.append("Delete ").append_asset_ref(path, single ? icons::of_asset(path) : icons::FOLDER);
            if (!single && count != 0) {
                line.append(std::format(" and {} file{} in it", count, count == 1 ? "" : "s"));
            }
            line.append("?");
        }
        question.add_text_line(std::move(line));
        if (used != 0) {
            choices.add_rows(question, context, asset_fields(context), mFolder);
        }
        question.add_problem(choices.problem);
        if (mPendingFolder->closesScene) {
            question.add_text_line(context.scene_dirty() ?
              "The open scene closes. Its unsaved changes are lost, even if you undo." : "The open scene closes.");
        }
        if (!single) {
            auto &list = choices.names;
            if (!list) {
                auto &files = mPendingFolder->files;
                files.clear();
                for (const auto name : preview["files"]) {
                    // The command names them from the folder on.
                    mPendingFolder->files.push_back(std::format("{}/{}", path, name.as_string()));
                }
                list = std::make_shared<prompt>();
                if (used != 0) {
                    list->begin_content_box({.visibleRows = 4});
                    list->add_subtitle("All Files in the Folder");
                } else {
                    list->begin_content_box();
                }
                list->add_asset_lines(files, files.size());
                list->end_content_box();
            }
            question.add_content(list);
        }
        if (preview["missingInUse"].as_bool()) {
            question.add_text_line("Some files in use are already missing.");
        }
        if (count == 0 && preview["fileCountWithMeta"].as_u64() != 0) {
            question.add_text_line("The .meta files go with the folder.");
        }
        if (preview["links"].as_u64() != 0) {
            question.add_text_line(mDiskFolders->is_link(path.substr(ASSET_PATH_SCHEME.size())) ?
              "Only the link is removed. Its target stays." : "Links go with the folder. Their targets stay.");
        }
        if (preview["startupScene"].as_bool()) {
            question.add_text_line("This folder contains the project's startup scene.");
        }
        if (preview["missingScripts"].size() != 0) {
            question.add_problem("Keep or move these scripts to avoid Missing Script.");
        }
        if (permanent) {
            question.add_problem(preview["reason"].as_string());
            question.add_text_line("This can't be undone. It also clears your undo history.");
        } else if (used == 0 && !preview["reason"].as_string().empty()) {
            question.add_text_line(preview["reason"].as_string());
        }
        const bool editing = context.play().is_editing();
        if (used != 0 && !editing) {
            question.add_problem("Stop Play before resolving references.");
        }
        bool confirmed = false;
        const bool enabled = used == 0 || (choices.ready() && editing);
        question.add_button(used != 0 ? choices.caption() : std::string("Delete"), button_look::DESTRUCTIVE, [&] {
            confirmed = true;
        }, enabled);
        question.add_button("Cancel");
        if (!question.draw(dialog)) {
            return;
        }
        if (confirmed) {
            confirm_folder_delete(context);
            if (mPendingFolder) {
                return;     // Refused: the question stays, with the reason and the choices made.
            }
        } else {
            mPendingFolder.reset();
        }
        dialog.close();
    }

    void asset_browser_panel::draw_delete_confirmation(editor_context &context) {
        if (mConfirmOpenRequested) {
            kit::open_popup(DELETE_DIALOG_KEY);
            mConfirmOpenRequested = false;
        }
        if (has_pending_delete() && question_is_stale(context)) {
            mPendingDeleteGone = file_presence(context, mPendingDeleteUuid) != editor::support::source_presence::THERE;
        }
        const bool gone = mPendingDeleteGone;
        kit::modal_dialog dialog(DELETE_DIALOG_KEY);
        if (!dialog.open()) {
            if (has_pending_delete() && !kit::is_popup_open(DELETE_DIALOG_KEY)) {
                // Closed from elsewhere: nothing waits for an answer.
                cancel_pending_delete();
            }
            return;
        }
        // Answered from elsewhere, or the scene was closed or replaced while the dialog was up: the question no
        // longer applies, and a plain delete must not slip through under an old confirmation.
        if (!has_pending_delete() || !is_open_scene(context, mPendingDeleteUuid)) {
            cancel_pending_delete();
            dialog.close();
            return;
        }
        const bool lost = gone || context.scene_dirty();
        prompt question(gone ? "Remove Open Scene" : "Delete Open Scene", lost ? icons::IMPORTANT : icons::NONE);
        string_builder line = {};
        if (gone) {
            line.append("The file of ");
            support::append_open_scene(line, context);
            line.append(" is gone, so the open scene is the only copy left. Save writes the file back.");
        } else {
            line.append("Deleting ");
            support::append_open_scene(line, context);
            line.append(" closes it.");
            line.append(lost ? " Its unsaved changes are lost, even if you undo." : "");
        }
        question.add_text_line(std::move(line));
        if (gone) {
            question.add_text_line("After Remove, Undo can't bring the scene back.");
        }
        // The command closes the scene, which it refuses while playing or paused: the button says so up front.
        const bool editing = context.play().is_editing();
        if (!editing) {
            question.add_problem(gone ? "Stop playing before removing the open scene." :
              "Stop playing before deleting the open scene.");
        }
        question.add_button(gone ? "Remove" : "Delete", button_look::DESTRUCTIVE, [&] {
            confirm_pending_delete(context);
            return !has_pending_delete();
        }, editing);
        question.add_button("Cancel", button_look::PLAIN, [&] { cancel_pending_delete(); });
        if (question.draw(dialog)) {
            dialog.close();
        }
    }

    void asset_browser_panel::draw_missing_question(editor_context &context) {
        if (mAskMissingRequested) {
            kit::open_popup(MISSING_DIALOG_KEY);
            mAskMissingRequested = false;
        }
        kit::modal_dialog dialog(MISSING_DIALOG_KEY);
        if (!dialog.open()) {
            if (has_pending_missing_delete() && !kit::is_popup_open(MISSING_DIALOG_KEY)) {
                // Closed from elsewhere: nothing waits for an answer.
                cancel_missing_delete();
            }
            return;
        }
        // The scene it closes was closed or replaced meanwhile: another question than the one that was put.
        const bool closes = has_pending_missing_delete() && mPendingMissing->closesScene;
        if (!has_pending_missing_delete() || !is_registered(context, mPendingMissing->uuid) ||
            (question_is_stale(context) && !missing_delete_applies(context)) ||
            (closes && !is_open_scene(context, mPendingMissing->uuid))) {
            cancel_missing_delete();
            dialog.close();
            return;
        }
        auto &state = *mPendingMissing;
        const auto &path = state.path;
        const bool editing = context.play().is_editing();
        auto &choices = state.choices;
        const auto preview = choices.preview;   // until a choice has replaced it
        const auto rows = preview->root()["referenceRows"];
        const auto row = rows[0];
        const bool anyway = leaves_dead_links(rows);
        const std::string_view label = anyway ? "Remove Anyway" : "Remove References";
        const bool canRemove = editing && !state.taken;
        // A required widget path cannot be cleared but can still point at another widget.
        const bool canReplace = canRemove && rows.size() == 1 && row["canReplace"].as_bool();
        bool replace = false;
        bool remove = false;
        if (!choices.names) {
            choices.names = user_lines(context, rows);
        }
        prompts::broken_reference broken = {.missing = path, .users = choices.names, .anyway = anyway};
        broken.remove = [&] { return remove = true; };
        if (canReplace) {
            broken.replace = [&] {
                replace = true;
                return false;
            };
        }
        prompt question = prompts::broken_reference_prompt(std::move(broken));
        question.set_button_enabled(label, canRemove);
        if (state.taken) {
            question.add_text_line("Another asset now has its name.");
        }
        if (closes) {
            question.add_text_line(std::format("{} closes the open scene, and Undo can't bring it back.", label));
        }
        if (!editing) {
            question.add_problem("Stop playing before removing the asset.");
        }
        question.add_problem(choices.problem);
        if (question.draw(dialog)) {
            if (remove) {
                confirm_missing_delete(context);
                if (has_pending_missing_delete()) {
                    return;     // Refused: the question stays, with the reason.
                }
            } else {
                cancel_missing_delete();
            }
            dialog.close();
            return;
        }
        if (canReplace) {
            const auto id = asset_fields(context).replacement(
              row["type"].as_string(), path, std::nullopt, replace
            );
            if (id && choices.choose(context, row, "replace", *id) && choices.ready() && choices.carry_out(context)) {
                cancel_missing_delete();
                dialog.close();
            }
        }
    }

    void asset_browser_panel::draw_import_question(editor_context &context) {
        if (mImportQuestionRequested) {
            kit::open_popup(IMPORT_DIALOG_KEY);
            mImportQuestionRequested = false;
        }
        kit::modal_dialog dialog(IMPORT_DIALOG_KEY);
        if (!dialog.open()) {
            if (has_pending_import() && !kit::is_popup_open(IMPORT_DIALOG_KEY)) {
                // Closed from elsewhere: nothing waits for an answer.
                cancel_pending_import();
            }
            return;
        }
        if (!has_pending_import()) {
            dialog.close();
            return;
        }
        const drop_question limits = question_for(*mPendingPlan, IMPORT_COUNT_CAP);
        prompt question("Import Files", limits.canImport ? icons::NONE : icons::FAILED);
        if (!mImportList) {
            mImportList = drop_lines(*mPendingPlan, limits);
        }
        question.add_content(mImportList);
        // Past the cap, or without the room on disk, there is nothing to answer but Close.
        bool accepted = false;
        if (limits.canImport) {
            question.add_button("Import", button_look::PRIMARY, [&] { accepted = true; });
        }
        question.add_button(limits.canImport ? "Cancel" : "Close");
        if (!question.draw(dialog)) {
            return;
        }
        // The plan the question showed: the drop is not listed again.
        std::unique_ptr<drop_plan> chosen = std::move(mPendingPlan);
        cancel_pending_import();
        dialog.close();
        if (accepted) {
            start_import(context, std::move(*chosen));
        }
    }

    void asset_browser_panel::draw_import_progress() {
        if (mProgressRequested && !kit::any_popup_open()) {
            // Opening it over another dialog would close that one (the unsaved-changes question of a quit): it waits
            // until that is answered, while the import goes on.
            kit::open_popup(PROGRESS_DIALOG_KEY);
            mProgressRequested = false;
        }
        kit::modal_dialog dialog(PROGRESS_DIALOG_KEY);
        if (!dialog.open()) {
            if (importing() && !kit::is_popup_open(PROGRESS_DIALOG_KEY)) {
                // Closed by another dialog while the files still go in: it comes back after that one.
                mProgressRequested = true;
            }
            if (!importing()) {
                mImport.reset();
                mProgressRequested = false;
            }
            return;
        }
        if (!importing()) {
            // Done or cancelled: the dialog goes with the import.
            mImport.reset();
            dialog.close();
            return;
        }
        const auto [done, total] = import_progress();
        prompt question(mImport->copies ? "Copying Files" : "Importing Assets");
        if (mImport->cancelRequested) {
            question.add_text_line("Cancelling: the files are being taken back.");
        }
        question.add_progress(done, total);
        question.add_button("Cancel", button_look::PLAIN, [&] {
            cancel_import();
            return false;
        });
        (void) question.draw(dialog);
    }
}
