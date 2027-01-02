#include "conjure/editor/user_settings.h"

#include "editor/core/game_shapes.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor_settings.json (docs/design/04_editor.md 3.15): parse, serialise and the read-modify-write cycle. Every
// file access goes through a native_file_system over the user configuration folder, whose write_file_atomic makes
// each save all-or-nothing.

namespace conjure::editor {

    namespace {

        /// <summary>
        /// What one read of the settings file found, with the parsed document of a usable file so a save can keep
        /// the members this version does not know.
        /// </summary>
        struct settings_file {
            user_settings_load load = {};
            core::json::document document = core::json::document::object();
            std::vector<std::byte> bytes = {};  // the file as read; INVALID: what the save copies to the backup
            core::error readError = {};         // UNREADABLE: why the file could not be read
        };

        /// <summary>
        /// How two roots of the list are compared.
        /// </summary>
        enum class root_comparison : u8 {
            SPELLING = 0,   // equal canonical forms; never asks the disk
            FOLDER          // same_recent_root: another letter case may also be the same folder on disk
        };

        /// <summary>
        /// UTF-8 text of a path with forward slashes (the spelling the file stores and the log shows).
        /// </summary>
        [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        /// <summary>
        /// A path from UTF-8 text, through char8_t: a narrow string would be read in the ANSI code page on Windows.
        /// </summary>
        [[nodiscard]] std::filesystem::path user_settings_path_from_utf8(std::string_view text) {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        /// <summary>
        /// Whether set_column_width keeps this key and width.
        /// </summary>
        [[nodiscard]] bool usable_column_width(std::string_view key, f64 width) noexcept {
            return !key.empty() && key.size() <= MAX_COLUMN_WIDTH_KEY && std::isfinite(width) && width > 0.0 &&
              width <= static_cast<f64>(MAX_COLUMN_WIDTH);
        }

        /// <summary>
        /// Whether set_value_form keeps this key and form.
        /// </summary>
        [[nodiscard]] bool usable_value_form(std::string_view key, std::string_view form) noexcept {
            return !key.empty() && key.size() <= MAX_VALUE_FORM_KEY && !form.empty() && form.size() <= MAX_VALUE_FORM;
        }

        [[nodiscard]] core::error invalid_settings(std::string message) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(message));
        }

        /// <summary>
        /// add_recent_project with the comparison the caller chooses: FOLDER for a project being recorded, SPELLING
        /// for the entries of a file being read.
        /// </summary>
        [[nodiscard]] core::result<void> put_recent_project(
          editor_user_settings &settings,
          const std::filesystem::path &root,
          std::string_view name,
          i64 openedAt,
          root_comparison comparison
        ) {
            if (root.empty() || !root.is_absolute()) {
                return invalid_settings(
                  std::format("recent project '{}': expected an absolute folder", generic_utf8(root))
                );
            }
            recent_project entry = {};
            entry.root = normalise_recent_root(root);
            entry.name = name.empty() ? generic_utf8(entry.root.filename()) : std::string(name);
            if (entry.name.empty()) {
                entry.name = generic_utf8(entry.root);
            }
            entry.lastOpened = std::max(i64{0}, openedAt);

            std::erase_if(settings.recentProjects, [&entry, comparison](const recent_project &existing) {
                const bool same = comparison == root_comparison::FOLDER ?
                  same_recent_root(existing.root, entry.root) :
                  normalise_recent_root(existing.root) == entry.root;
                if (same) {
                    entry.lastOpened = std::max(entry.lastOpened, existing.lastOpened);
                }
                return same;
            });
            settings.recentProjects.insert(settings.recentProjects.begin(), std::move(entry));
            if (settings.recentProjects.size() > MAX_RECENT_PROJECTS) {
                settings.recentProjects.resize(MAX_RECENT_PROJECTS);
            }
            return core::result<void>::success();
        }

        [[nodiscard]] core::error wrong_undo_steps() {
            return invalid_settings(
              std::format("undoSteps: expected a whole number from {} to {}", MIN_UNDO_STEPS, MAX_UNDO_STEPS)
            );
        }

        [[nodiscard]] core::error wrong_undo_size() {
            return invalid_settings(std::format(
              "undoSizeMib: expected a whole number of MiB from {} to {}", MIN_UNDO_SIZE_MIB, MAX_UNDO_SIZE_MIB
            ));
        }

        [[nodiscard]] game_previews read_previews(core::json::value file) {
            game_previews menu = {};
            const auto custom = file["custom"];
            for (const auto row : custom) {
                if (menu.custom.size() >= MAX_CUSTOM_PREVIEWS) {
                    break;
                }
                const u64 width = row["width"].as_u64();
                const u64 height = row["height"].as_u64();
                if (!row["width"].is_integer() || !row["height"].is_integer() || width > 65535 || height > 65535 ||
                  !row["pixels"].is_bool()) {
                    continue;
                }
                game_shape shape = {
                  std::string(row["name"].as_string()), static_cast<u32>(width), static_cast<u32>(height),
                  row["pixels"].as_bool()
                };
                if (valid_custom_shape(shape) && std::ranges::none_of(menu.custom, [&](const game_shape &other) {
                    return core::str::iequals(shape.name, other.name);
                })) {
                    menu.custom.push_back(std::move(shape));
                }
            }
            const auto hidden = file["hidden"];
            if (hidden.is_array()) {
                menu.hidden.clear();
                for (const auto entry : hidden) {
                    if (const auto *shape = find_game_shape(menu, entry.as_string()); shape != nullptr) {
                        menu.hidden.push_back(shape->name);
                    }
                }
            }
            const std::string_view selected = file["selected"].as_string();
            if (find_game_shape(menu, selected) != nullptr) {
                menu.selected = selected;
            }
            return menu;
        }

        void write_previews(core::json::document &document, const game_previews &menu) {
            auto rows = core::json::document::array();
            for (const auto &shape : menu.custom) {
                rows.push_back(core::json::object({
                  {"name", std::string_view(shape.name)}, {"width", shape.width},
                  {"height", shape.height}, {"pixels", shape.pixels}
                }));
            }
            auto hidden = core::json::document::array();
            for (const auto &name : menu.hidden) {
                hidden.push_back(std::string_view(name));
            }
            auto saved = document.root()["gamePreviews"].is_object() ?
              core::json::document::from_value(document.root()["gamePreviews"]) : core::json::document::object();
            saved.set("selected", std::string_view(menu.selected));
            saved.set("custom", rows);
            saved.set("hidden", hidden);
            document.set("gamePreviews", saved);
        }

        /// <summary>
        /// The settings a parsed settings document holds; see parse_user_settings for the rules.
        /// </summary>
        [[nodiscard]] core::result<editor_user_settings> settings_from_document(const core::json::document &document) {
            const core::json::value root = document.root();
            if (!root.is_object()) {
                return invalid_settings("the settings file is not a JSON object");
            }

            editor_user_settings settings = {};
            if (root.contains("schema_version")) {
                const core::json::value version = root["schema_version"];
                if (!version.is_integer() || version.as_i64(-1) != i64{USER_SETTINGS_SCHEMA_VERSION}) {
                    return invalid_settings(std::format("schema_version: expected {}", USER_SETTINGS_SCHEMA_VERSION));
                }
            }
            if (root.contains("activeTheme")) {
                const core::json::value theme = root["activeTheme"];
                if (!theme.is_string() || theme.as_string().empty()) {
                    return invalid_settings("activeTheme: expected the name of a theme");
                }
                settings.activeTheme = std::string(theme.as_string());
            }
            if (root.contains("uiScale")) {
                const core::json::value scale = root["uiScale"];
                const i64 percent = scale.as_i64(0);
                if (!scale.is_integer() || percent < i64{MIN_UI_SCALE} || percent > i64{MAX_UI_SCALE}) {
                    return invalid_settings(
                      std::format("uiScale: expected a percentage from {} to {}", MIN_UI_SCALE, MAX_UI_SCALE)
                    );
                }
                settings.uiScale = static_cast<u32>(percent);
            }
            if (root.contains("codeLigatures")) {
                const core::json::value ligatures = root["codeLigatures"];
                if (!ligatures.is_bool()) {
                    return invalid_settings("codeLigatures: expected true or false");
                }
                settings.codeLigatures = ligatures.as_bool(true);
            }
            if (root.contains("undoSteps")) {
                const core::json::value steps = root["undoSteps"];
                const i64 count = steps.as_i64(0);
                if (!steps.is_integer() || count < i64{MIN_UNDO_STEPS} || count > i64{MAX_UNDO_STEPS}) {
                    return wrong_undo_steps();
                }
                settings.undoSteps = static_cast<u32>(count);
            }
            if (root.contains("undoSizeMib")) {
                const core::json::value size = root["undoSizeMib"];
                const i64 mib = size.as_i64(0);
                if (!size.is_integer() || mib < i64{MIN_UNDO_SIZE_MIB} || mib > i64{MAX_UNDO_SIZE_MIB}) {
                    return wrong_undo_size();
                }
                settings.undoSizeMib = static_cast<u32>(mib);
            }
            if (root.contains("warnUnrecorded")) {
                const core::json::value warn = root["warnUnrecorded"];
                if (!warn.is_bool()) {
                    return invalid_settings("warnUnrecorded: expected true or false");
                }
                settings.warnUnrecorded = warn.as_bool(true);
            }
            // Dragged widths (#352): a bad member or entry is dropped on its own, never making the file unusable.
            for (const core::json::member entry : root["columnWidths"].members()) {
                if (entry.item.is_number() && usable_column_width(entry.key, entry.item.as_f64())) {
                    settings.columnWidths.emplace(std::string(entry.key), entry.item.as_f32());
                }
            }
            const std::string_view rotation = root["rotationForm"].as_string();
            if (rotation == "angles" || rotation == "quaternion") {
                settings.rotationForm = rotation;
            }
            const std::string_view colour = root["colourForm"].as_string();
            if (colour == "rgba" || colour == "rgba255" || colour == "hsva" || colour == "hex" || colour == "integer") {
                settings.colourForm = colour;
            }
            for (const core::json::member entry : root["valueForms"].members()) {
                if (entry.item.is_string() && usable_value_form(entry.key, entry.item.as_string())) {
                    settings.valueForms.emplace(std::string(entry.key), std::string(entry.item.as_string()));
                }
            }
            for (const core::json::member entry : root["spriteClips"].members()) {
                if (!entry.key.empty() && entry.item.is_string() && !entry.item.as_string().empty()) {
                    settings.spriteClips.emplace(entry.key, entry.item.as_string());
                }
            }
            // A view this version does not know leaves the default, for the same reason.
            for (const assets_view view : {assets_view::LIST, assets_view::TILES}) {
                if (root["assetsView"].is_string() && root["assetsView"].as_string() == to_string(view)) {
                    settings.assetsView = view;
                }
            }
            const std::optional<box_selection> box = parse_box_selection(root["boxSelection"].as_string());
            settings.boxSelection = box.value_or(settings.boxSelection);
            settings.preciseIntersect = root["preciseIntersect"].as_bool(false);
            const auto levels = root["consoleLevels"];
            if (levels.is_integer() && levels.as_u64(ALL_CONSOLE_LEVELS + 1) <= ALL_CONSOLE_LEVELS) {
                settings.consoleLevels = static_cast<u32>(levels.as_u64());
            }
            settings.groupDuplicates = root["groupDuplicates"].as_bool(true);
            settings.checkGameStartup = root["checkGameStartup"].as_bool(true);
            for (const auto &[key, item] : root["exportTargets"].members()) {
                if (!key.empty() && item.is_string()) {
                    settings.exportTargets.emplace(key, item.as_string());
                }
            }
            settings.recompileScriptsAfterUi = root["recompileScriptsAfterUi"].as_bool(true);
            settings.scaleLock = root["scaleLock"].as_bool(false);
            settings.pictureChecker = root["pictureChecker"].as_bool(true);
            settings.pictureFrames = root["pictureFrames"].as_bool(true);
            settings.showOnPlay = root["showOnPlay"].as_bool(true);
            settings.smoothViewChange = root["smoothViewChange"].as_bool(true);
            settings.orthoOnAxisSelect = root["orthoOnAxisSelect"].as_bool(true);
            settings.sameSizeIcons = root["sameSizeIcons"].as_bool(true);
            const auto iconSize = root["sceneIconSize"];
            const i64 percent = iconSize.as_i64(100);
            if (iconSize.is_integer() && percent >= 25 && percent <= 300) {
                settings.sceneIconSize = static_cast<u32>(percent);
            }
            if (root["gamePreviews"].is_object()) {
                settings.previews = read_previews(root["gamePreviews"]);
            }
            settings.matchGameExposure = root["matchGameExposure"].as_bool(true);
            settings.graphicsBackend =
              parse_graphics_backend(root["graphicsBackend"].as_string()).value_or(settings.graphicsBackend);
            settings.gpuValidation =
              parse_gpu_validation(root["gpuValidation"].as_string()).value_or(settings.gpuValidation);
            const std::filesystem::path location =
              user_settings_path_from_utf8(root["newProjectLocation"].as_string());
            if (location.is_absolute()) {
                settings.newProjectLocation = normalise_recent_root(location);
            }
            if (!root.contains("recentProjects")) {
                return settings;
            }

            const core::json::value list = root["recentProjects"];
            if (!list.is_array()) {
                return invalid_settings("recentProjects: expected an array");
            }
            std::vector<recent_project> entries = {};
            usize index = 0;
            for (const core::json::value entry : list) {
                // operator[] of a value that is no object is an invalid value, which is no string either.
                const core::json::value rootText = entry["root"];
                const core::json::value name = entry["name"];
                if (!rootText.is_string() || !name.is_string()) {
                    return invalid_settings(
                      std::format("recentProjects[{}]: expected an object with a string root and a string name", index)
                    );
                }
                std::filesystem::path projectRoot = user_settings_path_from_utf8(rootText.as_string());
                if (!projectRoot.is_absolute()) {
                    return invalid_settings(std::format("recentProjects[{}].root: expected an absolute folder", index));
                }
                // A time that is no whole number above 0 is one nobody knows, never a file nobody can use.
                const core::json::value opened = entry["lastOpened"];
                const i64 openedAt = opened.is_integer() ? std::max(i64{0}, opened.as_i64(0)) : i64{0};
                entries.push_back({std::move(projectRoot), std::string(name.as_string()), openedAt});
                ++index;
            }
            // From the oldest to the most recent, so each entry lands in front of the older ones and a duplicate keeps
            // the place of its most recent spelling. Spellings only: each entry was compared with the others when it
            // was recorded, and a load must not wait on a drive or share that is offline now.
            for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry) {
                CONJURE_TRY(put_recent_project(
                  settings,
                  entry->root,
                  entry->name,
                  entry->lastOpened,
                  root_comparison::SPELLING
                ));
            }
            return settings;
        }

        /// <summary>
        /// Writes the members this version owns into 'document' (an object), keeping every other member.
        /// </summary>
        void fill_document(
          core::json::document &document, const editor_user_settings &settings, const editor_user_settings &original
        ) {
            core::json::document projects = core::json::document::array();
            for (const recent_project &project : settings.recentProjects) {
                core::json::document entry = core::json::object({
                  {"root", std::string_view(generic_utf8(project.root))},
                  {"name", std::string_view(project.name)},
                });
                if (project.lastOpened > 0) {
                    entry.set("lastOpened", project.lastOpened);
                }
                projects.push_back(entry);
            }
            document.set("schema_version", USER_SETTINGS_SCHEMA_VERSION);
            document.set("activeTheme", std::string_view(settings.activeTheme));
            document.set("uiScale", settings.uiScale);
            document.set("codeLigatures", settings.codeLigatures);
            document.set("undoSteps", settings.undoSteps);
            document.set("undoSizeMib", settings.undoSizeMib);
            document.set("warnUnrecorded", settings.warnUnrecorded);
            document.set("recentProjects", projects);
            // An empty member stays only where a file had one, so a key a reset forgot leaves the file.
            core::json::document widths = core::json::document::object();
            for (const auto &[key, width] : settings.columnWidths) {
                if (usable_column_width(key, static_cast<f64>(width))) {
                    widths.set(key, width);
                }
            }
            if (!settings.columnWidths.empty() || document.root().contains("columnWidths")) {
                document.set("columnWidths", widths);
            }
            if (settings.rotationForm != "angles" || document.root().contains("rotationForm")) {
                document.set("rotationForm", std::string_view(settings.rotationForm));
            }
            if (settings.colourForm != "rgba" || document.root().contains("colourForm")) {
                document.set("colourForm", std::string_view(settings.colourForm));
            }
            core::json::document forms = core::json::document::object();
            for (const auto &[key, form] : settings.valueForms) {
                if (usable_value_form(key, form)) {
                    forms.set(key, std::string_view(form));
                }
            }
            if (!settings.valueForms.empty() || document.root().contains("valueForms")) {
                document.set("valueForms", forms);
            }
            if (settings.spriteClips != original.spriteClips) {
                auto clips = core::json::document::object();
                for (const auto &[key, name] : settings.spriteClips) {
                    clips.set(key, std::string_view(name));
                }
                document.set("spriteClips", clips);
            }
            // Written once a person chose another view than the default, and from then on.
            if (settings.assetsView != assets_view::LIST || document.root().contains("assetsView")) {
                document.set("assetsView", to_string(settings.assetsView));
            }
            if (settings.boxSelection != box_selection::ENCOMPASS || document.root().contains("boxSelection")) {
                document.set("boxSelection", to_string(settings.boxSelection));
            }
            if (settings.preciseIntersect || document.root().contains("preciseIntersect")) {
                document.set("preciseIntersect", settings.preciseIntersect);
            }
            if (settings.consoleLevels != DEFAULT_CONSOLE_LEVELS || document.root().contains("consoleLevels")) {
                document.set("consoleLevels", settings.consoleLevels);
            }
            if (!settings.groupDuplicates || document.root().contains("groupDuplicates")) {
                document.set("groupDuplicates", settings.groupDuplicates);
            }
            if (!settings.checkGameStartup || document.root().contains("checkGameStartup")) {
                document.set("checkGameStartup", settings.checkGameStartup);
            }
            if (settings.exportTargets != original.exportTargets) {
                core::json::document targets = core::json::document::object();
                for (const auto &[key, choice] : settings.exportTargets) {
                    targets.set(key, std::string_view(choice));
                }
                document.set("exportTargets", targets);
            }
            if (!settings.recompileScriptsAfterUi || document.root().contains("recompileScriptsAfterUi")) {
                document.set("recompileScriptsAfterUi", settings.recompileScriptsAfterUi);
            }
            // Rebuilding an unchanged list would lose shapes and keys only a newer editor knows.
            if (settings.previews != original.previews) {
                write_previews(document, settings.previews);
            }
            if (settings.scaleLock || document.root().contains("scaleLock")) {
                document.set("scaleLock", settings.scaleLock);
            }
            if (!settings.pictureChecker || document.root().contains("pictureChecker")) {
                document.set("pictureChecker", settings.pictureChecker);
            }
            if (!settings.pictureFrames || document.root().contains("pictureFrames")) {
                document.set("pictureFrames", settings.pictureFrames);
            }
            if (!settings.showOnPlay || document.root().contains("showOnPlay")) {
                document.set("showOnPlay", settings.showOnPlay);
            }
            if (!settings.smoothViewChange || document.root().contains("smoothViewChange")) {
                document.set("smoothViewChange", settings.smoothViewChange);
            }
            if (!settings.orthoOnAxisSelect || document.root().contains("orthoOnAxisSelect")) {
                document.set("orthoOnAxisSelect", settings.orthoOnAxisSelect);
            }
            if (!settings.sameSizeIcons || document.root().contains("sameSizeIcons")) {
                document.set("sameSizeIcons", settings.sameSizeIcons);
            }
            if (settings.sceneIconSize != 100 || document.root().contains("sceneIconSize")) {
                document.set("sceneIconSize", settings.sceneIconSize);
            }
            if (!settings.matchGameExposure || document.root().contains("matchGameExposure")) {
                document.set("matchGameExposure", settings.matchGameExposure);
            }
            if (settings.graphicsBackend != engine::rhi_backend_choice::AUTO ||
                document.root().contains("graphicsBackend")) {
                document.set("graphicsBackend", engine::to_string(settings.graphicsBackend));
            }
            if (settings.gpuValidation != engine::gpu_validation_level::OFF ||
                document.root().contains("gpuValidation")) {
                document.set("gpuValidation", engine::to_string(settings.gpuValidation));
            }
            if (!settings.newProjectLocation.empty() || document.root().contains("newProjectLocation")) {
                const std::string location = generic_utf8(settings.newProjectLocation);
                document.set("newProjectLocation", std::string_view(location));
            }
        }

        /// <summary>
        /// The checks a save makes so the editor never writes a file it would refuse to read back.
        /// </summary>
        [[nodiscard]] core::result<void> validate_for_save(const editor_user_settings &settings) {
            if (settings.consoleLevels > ALL_CONSOLE_LEVELS) {
                return invalid_settings("consoleLevels: expected one bit per log level");
            }
            if (settings.activeTheme.empty()) {
                return invalid_settings("activeTheme: a theme name is required");
            }
            if (settings.uiScale < MIN_UI_SCALE || settings.uiScale > MAX_UI_SCALE) {
                return invalid_settings(
                  std::format("uiScale: expected a percentage from {} to {}", MIN_UI_SCALE, MAX_UI_SCALE)
                );
            }
            if (settings.undoSteps < MIN_UNDO_STEPS || settings.undoSteps > MAX_UNDO_STEPS) {
                return wrong_undo_steps();
            }
            if (settings.undoSizeMib < MIN_UNDO_SIZE_MIB || settings.undoSizeMib > MAX_UNDO_SIZE_MIB) {
                return wrong_undo_size();
            }
            if (!parse_graphics_backend(engine::to_string(settings.graphicsBackend)).has_value()) {
                return invalid_settings("graphicsBackend: expected auto, d3d12, or vulkan");
            }
            for (usize index = 0; index < settings.recentProjects.size(); ++index) {
                if (!settings.recentProjects[index].root.is_absolute()) {
                    return invalid_settings(std::format("recentProjects[{}].root: expected an absolute folder", index));
                }
            }
            if (!settings.newProjectLocation.empty() && !settings.newProjectLocation.is_absolute()) {
                return invalid_settings("newProjectLocation: expected an absolute folder");
            }
            return core::result<void>::success();
        }

        [[nodiscard]] settings_file read_settings_file(core::vfs::native_file_system &fileSystem) {
            settings_file file = {};
            core::result<std::vector<std::byte>> bytes = fileSystem.read_file(USER_SETTINGS_FILE_NAME);
            if (!bytes.has_value()) {
                if (bytes.get_error().is(core::error_code::NOT_FOUND)) {
                    return file;
                }
                file.load.state = user_settings_state::UNREADABLE;
                file.load.problem = bytes.get_error().to_string();
                file.readError = bytes.get_error();
                return file;
            }
            // The bytes are kept as read, so the backup of an unusable file is that file byte for byte; the JSON is
            // what follows a UTF-8 byte order mark, as file_system::read_text_file would hand it over.
            file.bytes = std::move(bytes).value();
            constexpr std::string_view UTF8_BOM = "\xEF\xBB\xBF";
            std::string_view text(reinterpret_cast<const char *>(file.bytes.data()), file.bytes.size());
            if (text.starts_with(UTF8_BOM)) {
                text.remove_prefix(UTF8_BOM.size());
            }
            core::result<core::json::document> document = core::json::document::parse(text);
            if (!document.has_value()) {
                file.load.state = user_settings_state::INVALID;
                file.load.problem = document.get_error().to_string();
                return file;
            }
            core::result<editor_user_settings> settings = settings_from_document(document.value());
            if (!settings.has_value()) {
                file.load.state = user_settings_state::INVALID;
                file.load.problem = settings.get_error().to_string();
                return file;
            }
            file.load.state = user_settings_state::LOADED;
            file.load.settings = std::move(settings).value();
            file.document = std::move(document).value();
            return file;
        }

        /// <summary>
        /// Saves 'settings' over what read_settings_file found: an unreadable file stops the save, an unusable one
        /// is copied aside first, a usable one lends its unknown members.
        /// </summary>
        [[nodiscard]] core::result<void> write_settings_file(
          core::vfs::native_file_system &fileSystem,
          const editor_user_settings &settings,
          settings_file &file
        ) {
            CONJURE_TRY(validate_for_save(settings));
            if (file.load.state == user_settings_state::UNREADABLE) {
                // Writing over a file that could not be read could destroy settings that are fine (a file another
                // program holds locked for a moment): the save is refused instead.
                return file.readError;
            }
            core::json::document document = file.load.state == user_settings_state::LOADED ?
              std::move(file.document) :
              core::json::document::object();
            if (file.load.state == user_settings_state::INVALID) {
                // The bytes this save judged, not a rename of whatever file is there now: another editor may have
                // backed up the same file and saved a usable one meanwhile, and a rename would put that one over the
                // user's original in the backup.
                CONJURE_TRY(fileSystem.write_file_atomic(USER_SETTINGS_BACKUP_FILE_NAME, file.bytes));
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "user settings: {} was not usable ({}); it was copied to {} before the new settings were saved",
                  generic_utf8(fileSystem.root() / USER_SETTINGS_FILE_NAME),
                  file.load.problem,
                  USER_SETTINGS_BACKUP_FILE_NAME
                );
            }
            fill_document(document, settings, file.load.settings);
            std::string text = document.to_string(true);
            if (text.empty()) {
                return invalid_settings("the settings hold text that is not UTF-8");
            }
            text += '\n';
            return fileSystem.write_file_atomic(USER_SETTINGS_FILE_NAME, std::as_bytes(std::span(text)));
        }
    }

    std::filesystem::path normalise_recent_root(const std::filesystem::path &root) {
        std::filesystem::path normal = root.lexically_normal();
        // "C:/Games/Sweeper/" normalises to a path whose last element is empty; the list keeps one spelling of a
        // folder, so the trailing separator goes (a bare root such as "C:/" or "/" keeps it).
        if (!normal.has_filename() && normal.has_relative_path()) {
            normal = normal.parent_path();
        }
        return normal;
    }

    bool same_recent_root(const std::filesystem::path &first, const std::filesystem::path &second) {
        const std::filesystem::path firstRoot = normalise_recent_root(first);
        const std::filesystem::path secondRoot = normalise_recent_root(second);
        if (firstRoot == secondRoot) {
            return true;
        }
        // Only another letter case asks the disk, which knows whether the volume ignores case. Any other pair is two
        // projects without a look at the disk: opening a folder on a drive or share that is offline blocks for the
        // network's timeout, and the list is compared whenever a project is recorded. equivalent() fails when either
        // folder is missing, and two missing folders are only the same when they are spelled the same.
        if (!core::str::iequals(generic_utf8(firstRoot), generic_utf8(secondRoot))) {
            return false;
        }
        std::error_code error = {};
        const bool equivalent =
          std::filesystem::equivalent(core::native_path(firstRoot), core::native_path(secondRoot), error);
        return equivalent && !error;
    }

    core::result<void> add_recent_project(
      editor_user_settings &settings,
      const std::filesystem::path &root,
      std::string_view name,
      i64 openedAt
    ) {
        return put_recent_project(settings, root, name, openedAt, root_comparison::FOLDER);
    }

    std::string_view to_string(assets_view view) noexcept {
        switch (view) {
            case assets_view::LIST:
                return "list";
            case assets_view::TILES:
                return "tiles";
        }
        return {};
    }

    std::string_view to_string(box_selection style) noexcept {
        switch (style) {
            case box_selection::INTERSECT:
                return "intersect";
            case box_selection::ORIGIN:
                return "origin";
            case box_selection::ENCOMPASS:
                return "encompass";
        }
        return {};
    }

    std::optional<box_selection> parse_box_selection(std::string_view text) noexcept {
        for (const box_selection style : {box_selection::INTERSECT, box_selection::ORIGIN, box_selection::ENCOMPASS}) {
            if (text == to_string(style)) {
                return style;
            }
        }
        return std::nullopt;
    }

    void set_column_width(editor_user_settings &settings, std::string_view key, std::optional<f32> width) {
        if (const auto found = settings.columnWidths.find(key); found != settings.columnWidths.end()) {
            settings.columnWidths.erase(found);
        }
        if (width.has_value() && usable_column_width(key, static_cast<f64>(*width))) {
            settings.columnWidths.emplace(std::string(key), *width);
        }
    }

    void set_value_form(editor_user_settings &settings, std::string_view key, std::string_view form) {
        if (const auto found = settings.valueForms.find(key); found != settings.valueForms.end()) {
            settings.valueForms.erase(found);
        }
        if (usable_value_form(key, form)) {
            settings.valueForms.emplace(std::string(key), std::string(form));
        }
    }

    std::optional<engine::rhi_backend_choice> parse_graphics_backend(std::string_view text) {
        for (const engine::rhi_backend_choice choice : {
            engine::rhi_backend_choice::AUTO, engine::rhi_backend_choice::D3D12, engine::rhi_backend_choice::VULKAN
        }) {
            if (text == engine::to_string(choice)) {
                return choice;
            }
        }
        return std::nullopt;
    }

    std::optional<engine::gpu_validation_level> parse_gpu_validation(std::string_view text) {
        for (const engine::gpu_validation_level level : {
            engine::gpu_validation_level::OFF, engine::gpu_validation_level::DEBUG_LAYER,
            engine::gpu_validation_level::GPU_BASED
        }) {
            if (text == engine::to_string(level)) {
                return level;
            }
        }
        return std::nullopt;
    }

    core::result<editor_user_settings> parse_user_settings(std::string_view text) {
        CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse(text));
        return settings_from_document(document);
    }

    std::string serialise_user_settings(const editor_user_settings &settings) {
        core::json::document document = core::json::document::object();
        fill_document(document, settings, {});
        std::string text = document.to_string(true);
        text += '\n';
        return text;
    }

    user_settings_load load_user_settings(const std::filesystem::path &configDirectory) {
        if (configDirectory.empty()) {
            return {};
        }
        core::vfs::native_file_system fileSystem(configDirectory, true);
        settings_file file = read_settings_file(fileSystem);
        if (file.load.state == user_settings_state::INVALID) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "user settings: {} is not usable ({}); the defaults apply, and the next save copies the file to {} first",
              generic_utf8(configDirectory / USER_SETTINGS_FILE_NAME),
              file.load.problem,
              USER_SETTINGS_BACKUP_FILE_NAME
            );
        } else if (file.load.state == user_settings_state::UNREADABLE) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "user settings: {} cannot be read ({}); the defaults apply and nothing is saved over it",
              generic_utf8(configDirectory / USER_SETTINGS_FILE_NAME),
              file.load.problem
            );
        }
        return std::move(file.load);
    }

    editor_user_settings peek_user_settings(const std::filesystem::path &configDirectory) {
        if (configDirectory.empty()) {
            return {};
        }
        core::vfs::native_file_system fileSystem(configDirectory, true);
        return std::move(read_settings_file(fileSystem).load.settings);
    }

    core::result<bool> save_preview_list(
      const std::filesystem::path &folder, const game_previews &original, const game_previews &next
    ) {
        if (folder.empty()) {
            return invalid_settings("there is no user configuration folder to save the settings in");
        }
        core::vfs::native_file_system fileSystem(folder);
        settings_file file = read_settings_file(fileSystem);
        auto settings = file.load.settings;
        const auto &current = settings.previews;
        if (file.load.state == user_settings_state::LOADED &&
          (current.hidden != original.hidden || current.custom != original.custom)) {
            return false;
        }
        settings.previews = next;
        CONJURE_TRY(write_settings_file(fileSystem, settings, file));
        return true;
    }

    core::result<void> save_user_settings(
      const std::filesystem::path &configDirectory,
      const editor_user_settings &settings
    ) {
        CONJURE_TRY(update_user_settings(configDirectory, [&settings](editor_user_settings &target) {
            target = settings;
        }));
        return core::result<void>::success();
    }

    core::result<editor_user_settings> update_user_settings(
      const std::filesystem::path &configDirectory,
      const user_settings_change &change
    ) {
        if (configDirectory.empty()) {
            return invalid_settings("there is no user configuration folder to save the settings in");
        }
        core::vfs::native_file_system fileSystem(configDirectory);
        settings_file file = read_settings_file(fileSystem);
        editor_user_settings settings = file.load.settings;
        if (change) {
            change(settings);
        }
        CONJURE_TRY(write_settings_file(fileSystem, settings, file));
        return settings;
    }

    core::result<editor_user_settings> record_recent_project(
      const std::filesystem::path &configDirectory,
      const std::filesystem::path &root,
      std::string_view name,
      i64 openedAt
    ) {
        // Checked before the file is touched: an argument that cannot be recorded writes nothing.
        editor_user_settings probe = {};
        CONJURE_TRY(add_recent_project(probe, root, name, openedAt));
        return update_user_settings(configDirectory, [&root, name, openedAt](editor_user_settings &settings) {
            (void) add_recent_project(settings, root, name, openedAt);
        });
    }
}
