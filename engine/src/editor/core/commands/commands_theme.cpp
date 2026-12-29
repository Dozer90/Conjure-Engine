#include "editor/core/commands/command_support.h"
#include "editor/core/game_shapes.h"

#include "conjure/editor/log_category.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor.theme.* (docs/design/04_editor.md D18, 3.15, 4.4): list, read, choose, save and delete themes; and
// editor.preferences.* (04b_editor_widget_kit.md 3.16.2): read the user's other preferences and change them, as the
// Preferences window does (Edit > Preferences...). Themes and preferences
// are per-user UI state like the selection and the layout: nothing here changes the scene or the project, so nothing
// is recorded for undo and the revision stays. Choosing a theme needs the windowed UI (NOT_AVAILABLE headless, as
// editor.layout.reset); listing, reading, saving and deleting work everywhere, and so do the preferences.

namespace conjure::editor::support {

    namespace {
        constexpr std::string_view PROBLEMS_SCHEMA =
          R"({"type":"array","items":{"type":"object","properties":{"rule":{"type":"string","enum":["document",)"
          R"("name","fonts","metrics","gradient","alpha","contrast","distinction"]},"path":{"type":"string"},)"
          R"("message":{"type":"string"}}}})";

        constexpr std::string_view ENTRY_PROPERTIES =
          R"("name":{"type":"string"},"builtIn":{"type":"boolean"},"valid":{"type":"boolean","description":)"
          R"("false: listed with its problems, never applied"},"file":{"type":"string","description":"user themes: )"
          R"(the file in <user config>/themes"})";

        /// <summary>
        /// What the paths of a theme's problems name.
        /// </summary>
        enum class theme_problem_paths : u8 {
            THEME = 0,          // the theme's own members ("colours.text")
            THEME_ARGUMENT,     // the members of the theme argument ("args.theme.colours.text")
            RENAMED_ARGUMENT    // as THEME_ARGUMENT, but the name came from the name argument ("args.name")
        };

        [[nodiscard]] std::string argument_path(std::string_view prefix, std::string_view path) {
            if (path.empty()) {
                return std::string(prefix);
            }
            return std::format("{}.{}", prefix, path);
        }

        /// <summary>
        /// The path of one problem: each problem names the argument it came from, so with a name argument only a
        /// name problem moves to args.name and every other one stays below args.theme.
        /// </summary>
        [[nodiscard]] std::string problem_path(const theme_problem &problem, theme_problem_paths paths) {
            if (paths == theme_problem_paths::THEME) {
                return problem.path;
            }
            if (paths == theme_problem_paths::RENAMED_ARGUMENT && problem.rule == theme_rule::NAME) {
                return argument_path("args", problem.path);
            }
            return argument_path("args.theme", problem.path);
        }

        /// <summary>
        /// The problems as JSON, each path as problem_path() gives it.
        /// </summary>
        [[nodiscard]] core::json::document problems_json(
          const std::vector<theme_problem> &problems,
          theme_problem_paths paths
        ) {
            core::json::document list = core::json::document::array();
            for (const theme_problem &problem : problems) {
                const std::string path = problem_path(problem, paths);
                list.push_back(core::json::object({
                  {"rule", to_string(problem.rule)},
                  {"path", std::string_view(path)},
                  {"message", std::string_view(problem.message)},
                }));
            }
            return list;
        }

        /// <summary>
        /// {name, builtIn, valid, file?, problems?}: one row of editor.theme.list.
        /// </summary>
        [[nodiscard]] core::json::document entry_json(const theme_entry &entry) {
            core::json::document row = core::json::object({
              {"name", std::string_view(entry.name)},
              {"builtIn", entry.builtIn},
              {"valid", entry.valid()},
            });
            if (!entry.builtIn) {
                row.set("file", std::string_view(entry.fileName));
            }
            if (!entry.valid()) {
                row.set("problems", problems_json(entry.problems, theme_problem_paths::THEME));
            }
            return row;
        }

        /// <summary>
        /// INVALID_ARGS for a theme argument that cannot be saved: the message names the first problem by its argument
        /// path ("args.theme.colours.text: ..."), errorDetails.problems lists every one.
        /// </summary>
        [[nodiscard]] core::error refuse_theme(
          command_invocation &invocation,
          const std::vector<theme_problem> &problems,
          theme_problem_paths paths
        ) {
            invocation.errorDetails.set("problems", problems_json(problems, paths));
            const theme_problem &first = problems.front();
            std::string message = std::format("{}: {}", problem_path(first, paths), first.message);
            if (problems.size() > 1) {
                message += std::format(" (and {} more problems, listed in the error details)", problems.size() - 1);
            }
            return invalid_args(std::move(message));
        }

        /// <summary>
        /// INVALID_ARGS for a name no theme has; errorDetails.themes lists the names there are.
        /// </summary>
        [[nodiscard]] core::error unknown_theme(command_invocation &invocation, std::string_view name) {
            core::json::document names = core::json::document::array();
            for (const theme_entry &entry : invocation.context.themes().entries()) {
                names.push_back(std::string_view(entry.name));
            }
            invocation.errorDetails.set("themes", names);
            return invalid_args(std::format("args.name: there is no theme named '{}'", name));
        }

        /// <summary>
        /// Changes the user's settings: the context's at once and, when there is a user configuration folder,
        /// editor_settings.json (a read-modify-write, as other editors share the file). False when the change is kept
        /// in memory only: without a folder, or when the file could not be written (one WARN, "<what> could not be
        /// saved (...); it lasts for this session").
        /// </summary>
        bool persist_user_settings(editor_context &context, const user_settings_change &change, std::string_view what) {
            change(context.user_settings());
            if (context.user_config_directory().empty()) {
                return false;
            }
            const core::result<editor_user_settings> written = update_user_settings(
              context.user_config_directory(),
              change
            );
            if (!written.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "{} could not be saved ({}); it lasts for this session",
                  what,
                  written.get_error().to_string()
                );
                return false;
            }
            return true;
        }

        /// <summary>
        /// Makes 'name' the user's theme (persist_user_settings).
        /// </summary>
        bool persist_active_theme(editor_context &context, std::string_view name) {
            const std::string chosen(name);
            const user_settings_change change = [&chosen](editor_user_settings &settings) {
                settings.activeTheme = chosen;
            };
            return persist_user_settings(context, change, std::format("themes: the choice of '{}'", chosen));
        }

        /// <summary>
        /// The user's preferences as this editor holds them.
        /// </summary>
        [[nodiscard]] core::json::document preferences_json(const editor_user_settings &settings) {
            const auto &menu = settings.previews;
            auto choices = core::json::document::array();
            const auto append = [&](const game_shape &shape) {
                if (preview_visible(menu, shape.name)) {
                    choices.push_back(core::json::object({
                      {"name", std::string_view(shape.name)}, {"width", shape.width},
                      {"height", shape.height}, {"pixels", shape.pixels}
                    }));
                }
            };
            append({"free"});
            for (const auto &preset : game_presets()) {
                append(preset.shape);
            }
            for (const auto &row : menu.custom) {
                append(row);
            }
            return core::json::object({
              {"gameShape", std::string_view(menu.selected)},
              {"gameShapes", choices},
              {"activeTheme", std::string_view(settings.activeTheme)},
              {"uiScale", settings.uiScale},
              {"codeLigatures", settings.codeLigatures},
              {"boxSelection", to_string(settings.boxSelection)},
              {"preciseIntersect", settings.preciseIntersect},
              {"rotationForm", std::string_view(settings.rotationForm)},
              {"colourForm", std::string_view(settings.colourForm)},
              {"undoSteps", settings.undoSteps},
              {"undoSizeMib", settings.undoSizeMib},
              {"warnUnrecorded", settings.warnUnrecorded},
              {"graphicsBackend", engine::to_string(settings.graphicsBackend)},
              {"gpuValidation", engine::to_string(settings.gpuValidation)},
              {"matchGameExposure", settings.matchGameExposure},
            });
        }

        [[nodiscard]] const theme_entry *find_user_theme(const theme_library &library, std::string_view name) {
            for (const theme_entry &entry : library.entries()) {
                if (!entry.builtIn && core::str::iequals(entry.name, name)) {
                    return &entry;
                }
            }
            return nullptr;
        }

        core::result<command_outcome> theme_list(command_invocation &invocation) {
            const theme_library &library = invocation.context.themes();
            core::json::document themes = core::json::document::array();
            for (const theme_entry &entry : library.entries()) {
                themes.push_back(entry_json(entry));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"active", std::string_view(library.active().name)},
              {"requested", std::string_view(library.requested())},
            });
            outcome.result.set("themes", themes);
            return outcome;
        }

        core::result<command_outcome> theme_get(command_invocation &invocation) {
            const theme_library &library = invocation.context.themes();
            command_outcome outcome = {};
            if (!invocation.args.contains("name")) {
                // The theme as the editor shows it, which is valid by definition (a theme whose file turned invalid
                // keeps showing its last valid version).
                const theme &active = library.active();
                const theme_entry *entry = library.find(active.name);
                outcome.result = core::json::object({
                  {"name", std::string_view(active.name)},
                  {"builtIn", find_builtin_theme(active.name) != nullptr},
                  {"valid", true},
                });
                if (entry != nullptr && !entry->builtIn) {
                    outcome.result.set("file", std::string_view(entry->fileName));
                }
                outcome.result.set("theme", theme_to_json(active));
                outcome.result.set("problems", core::json::document::array());
                return outcome;
            }

            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            const theme_entry *entry = library.find(name);
            if (entry == nullptr) {
                return unknown_theme(invocation, name);
            }
            outcome.result = entry_json(*entry);
            if (entry->parsed) {
                outcome.result.set("theme", theme_to_json(entry->value));
            } else {
                outcome.result.set_null("theme");
            }
            outcome.result.set("problems", problems_json(entry->problems, theme_problem_paths::THEME));
            return outcome;
        }

        core::result<command_outcome> theme_set(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            const theme_entry *entry = context.themes().find(name);
            if (entry == nullptr) {
                return unknown_theme(invocation, name);
            }
            if (!entry->valid()) {
                invocation.errorDetails.set("problems", problems_json(entry->problems, theme_problem_paths::THEME));
                return invalid_args(std::format(
                  "args.name: the theme '{}' cannot be applied: {}{}",
                  entry->name,
                  to_string(entry->problems.front()),
                  entry->problems.size() > 1 ? " (and more problems, listed in the error details)" : ""
                ));
            }
            if (context.ui_host() == nullptr) {
                return not_available(
                  "editor.theme.set: no workspace is attached (headless, or no UI layer); the active theme is a "
                  "setting of the windowed editor"
                );
            }
            const std::string chosen = entry->name;
            const bool persisted = persist_active_theme(context, chosen);
            context.sync_themes();
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"active", std::string_view(context.themes().active().name)},
              {"persisted", persisted},
            });
            return outcome;
        }

        core::result<command_outcome> theme_save(command_invocation &invocation) {
            editor_context &context = invocation.context;
            theme_parse_result parsed = parse_theme(invocation.args["theme"]);
            if (!parsed.ok()) {
                return refuse_theme(invocation, parsed.problems, theme_problem_paths::THEME_ARGUMENT);
            }
            theme value = std::move(parsed.value);
            const bool renamed = invocation.args.contains("name");
            if (renamed) {
                CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
                value.name = std::string(name);
            }
            const std::vector<theme_problem> problems = validate_theme(value);
            if (!problems.empty()) {
                return refuse_theme(
                  invocation,
                  problems,
                  renamed ? theme_problem_paths::RENAMED_ARGUMENT : theme_problem_paths::THEME_ARGUMENT
                );
            }
            if (find_builtin_theme(value.name) != nullptr) {
                return invalid_args(std::format(
                  "{}: '{}' is a built-in theme: built-in themes are read-only; save a copy under another name",
                  renamed ? "args.name" : "args.theme.name",
                  value.name
                ));
            }
            if (context.themes().directory().empty()) {
                return not_available(
                  "editor.theme.save: there is no user configuration folder to keep themes in (pass --user-config "
                  "<dir>)"
                );
            }
            const core::result<std::string> saved = context.themes().save(value);
            if (!saved.has_value()) {
                return io_error(
                  std::format("the theme '{}' could not be saved: {}", value.name, saved.get_error().message())
                );
            }
            context.sync_themes();
            // 'active' is the active theme (never the Theme editor's preview), as in every other theme command and
            // theme.changed.
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"name", std::string_view(value.name)},
              {"file", std::string_view(saved.value())},
              {"active", std::string_view(context.themes().active().name)},
            });
            return outcome;
        }

        core::result<command_outcome> theme_delete(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            if (find_builtin_theme(name) != nullptr) {
                return invalid_args(
                  std::format("args.name: '{}' is a built-in theme: built-in themes are read-only", name)
                );
            }
            const theme_entry *entry = find_user_theme(context.themes(), name);
            if (entry == nullptr) {
                core::json::document names = core::json::document::array();
                for (const theme_entry &candidate : context.themes().entries()) {
                    if (!candidate.builtIn) {
                        names.push_back(std::string_view(candidate.name));
                    }
                }
                invocation.errorDetails.set("themes", names);
                return invalid_args(std::format("args.name: there is no user theme named '{}'", name));
            }
            const std::string deleted = entry->name;
            const bool wasChosen = core::str::iequals(context.user_settings().activeTheme, deleted);
            const core::result<std::string> removed = context.themes().remove(deleted);
            if (!removed.has_value()) {
                return io_error(
                  std::format("the theme '{}' could not be deleted: {}", deleted, removed.get_error().message())
                );
            }
            if (wasChosen) {
                // Deleting the chosen theme chooses Midnight, here and in the settings file.
                (void) persist_active_theme(context, DEFAULT_THEME_NAME);
            }
            context.sync_themes();
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"name", std::string_view(deleted)},
              {"file", std::string_view(removed.value())},
              {"active", std::string_view(context.themes().active().name)},
            });
            return outcome;
        }

        core::result<command_outcome> preferences_get(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = preferences_json(invocation.context.user_settings());
            return outcome;
        }

        core::result<command_outcome> preferences_set(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const core::json::value &args = invocation.args;
            if (args.size() == 0) {
                return invalid_args("args: give at least one preference");
            }
            // The schema holds each one to its type, range and names, and refuses any other member. Only those given
            // change: another editor may have written the rest.
            std::optional<bool> ligatures = std::nullopt;
            const std::optional<box_selection> box = parse_box_selection(args["boxSelection"].as_string());
            std::optional<bool> precise = std::nullopt;
            if (args.contains("preciseIntersect")) {
                precise = args["preciseIntersect"].as_bool();
            }
            const bool selection = box.has_value() || precise.has_value();
            std::optional<u32> steps = std::nullopt;
            std::optional<u32> sizeMib = std::nullopt;
            std::optional<bool> warn = std::nullopt;
            std::optional<bool> exposure = std::nullopt;
            const std::optional<engine::rhi_backend_choice> backend =
              parse_graphics_backend(args["graphicsBackend"].as_string());
            const std::optional<engine::gpu_validation_level> validation =
              parse_gpu_validation(args["gpuValidation"].as_string());
            if (args.contains("codeLigatures")) {
                ligatures = args["codeLigatures"].as_bool(true);
            }
            if (args.contains("undoSteps")) {
                steps = static_cast<u32>(args["undoSteps"].as_i64(i64{DEFAULT_UNDO_STEPS}));
            }
            if (args.contains("undoSizeMib")) {
                sizeMib = static_cast<u32>(args["undoSizeMib"].as_i64(i64{DEFAULT_UNDO_SIZE_MIB}));
            }
            if (args.contains("warnUnrecorded")) {
                warn = args["warnUnrecorded"].as_bool(true);
            }
            if (args.contains("matchGameExposure")) {
                exposure = args["matchGameExposure"].as_bool(true);
            }
            const auto shape = args["gameShape"].as_string();
            if (args.contains("gameShape") && shape != "free") {
                const auto *row = find_game_shape(context.user_settings().previews, shape);
                if (row == nullptr) {
                    return invalid_args("args.gameShape: choose a visible name from editor.preferences.get gameShapes");
                }
                if (const auto problem = game_shape_problem(context, *row); !problem.empty()) {
                    return invalid_args(problem);
                }
            }
            const auto rotation = args["rotationForm"].as_string();
            const auto colour = args["colourForm"].as_string();
            const user_settings_change change = [=](editor_user_settings &settings) {
                if (!shape.empty()) {
                    // A second editor can hide or remove the row between our last read and this save.
                    settings.previews.selected = find_game_shape(settings.previews, shape) != nullptr ? shape : "free";
                }
                if (!rotation.empty()) {
                    settings.rotationForm = rotation;
                }
                if (!colour.empty()) {
                    settings.colourForm = colour;
                }
                settings.codeLigatures = ligatures.value_or(settings.codeLigatures);
                settings.boxSelection = box.value_or(settings.boxSelection);
                settings.preciseIntersect = precise.value_or(settings.preciseIntersect);
                settings.undoSteps = steps.value_or(settings.undoSteps);
                settings.undoSizeMib = sizeMib.value_or(settings.undoSizeMib);
                settings.warnUnrecorded = warn.value_or(settings.warnUnrecorded);
                settings.matchGameExposure = exposure.value_or(settings.matchGameExposure);
                settings.graphicsBackend = backend.value_or(settings.graphicsBackend);
                settings.gpuValidation = validation.value_or(settings.gpuValidation);
            };
            const bool limits = steps.has_value() || sizeMib.has_value();
            const bool forms = !rotation.empty() || !colour.empty();
            const bool graphics = backend.has_value() || validation.has_value();
            const usize changed = usize{limits} + usize{ligatures.has_value()} + usize{selection} +
              usize{warn.has_value()} + usize{forms} + usize{graphics} + usize{exposure.has_value()} +
              usize{!shape.empty()};
            std::string_view what = "preferences: the changed settings";
            if (changed == 1 && !shape.empty()) {
                what = "preferences: the Game preview";
            } else if (changed == 1 && forms) {
                what = "preferences: the default Inspector mode";
            } else if (changed == 1 && limits) {
                what = "preferences: the undo limits";
            } else if (changed == 1 && selection) {
                what = "preferences: the box selection setting";
            } else if (changed == 1 && graphics) {
                what = "preferences: the graphics settings";
            } else if (changed == 1 && exposure.has_value()) {
                what = "preferences: the game exposure setting";
            } else if (changed == 1) {
                what = ligatures.has_value() ? "preferences: the code ligatures setting" :
                  "preferences: the warning before changes that can't be undone";
            }
            const bool persisted = persist_user_settings(context, change, what);
            if (limits) {
                context.apply_undo_limits();
            }
            command_outcome outcome = {};
            outcome.result = preferences_json(context.user_settings());
            outcome.result.set("persisted", persisted);
            return outcome;
        }
    }

    void register_theme_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "editor.theme.list",
            "List Themes",
            "Every theme: the built-ins (read-only) and the user themes of <user config>/themes, each valid or listed "
            "with its problems, and the active and requested theme names.",
            R"({"type":"object","additionalProperties":false})",
            std::format(
              R"({{"type":"object","properties":{{"active":{{"type":"string","description":"the theme the editor )"
              R"(shows"}},"requested":{{"type":"string","description":"the theme the user chose; differs from )"
              R"(active while it cannot be applied"}},"themes":{{"type":"array","items":{{"type":"object",)"
              R"("properties":{{{},"problems":{}}}}}}}}}}})",
              ENTRY_PROPERTIES,
              PROBLEMS_SCHEMA
            ),
            command_flags::NONE,
            &theme_list
          )
        );
        add_command(
          registry,
          make_command(
            "editor.theme.get",
            "Get Theme",
            "One theme as a theme document with its problems, or without a name the active theme as the editor shows "
            "it. theme is null for a user file that is not a theme document.",
            R"({"type":"object","properties":{"name":{"type":"string","description":"a theme name (any letter )"
            R"(case); default: the active theme"}},"additionalProperties":false})",
            std::format(
              R"({{"type":"object","properties":{{{},"theme":{{"type":["object","null"],"description":"the theme )"
              R"(document (04_editor.md 3.15), every member written"}},"problems":{}}}}})",
              ENTRY_PROPERTIES,
              PROBLEMS_SCHEMA
            ),
            command_flags::NONE,
            &theme_get
          )
        );
        add_command(
          registry,
          make_command(
            "editor.theme.set",
            "Change Theme",
            "Chooses the active theme and saves the choice in the user settings (in memory only without a user "
            "configuration folder); theme.changed follows when the active theme changes. An invalid theme cannot be "
            "chosen. NOT_AVAILABLE without a workspace UI (headless). Per-user UI state, not undoable.",
            R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],)"
            R"("additionalProperties":false})",
            R"({"type":"object","properties":{"active":{"type":"string"},"persisted":{"type":"boolean",)"
            R"("description":"false: kept for this session only"}}})",
            command_flags::NONE,
            &theme_set
          )
        );
        add_command(
          registry,
          make_command(
            "editor.theme.save",
            "Save Theme",
            "Validates a theme document and writes it as a user theme to <user config>/themes (atomically; a theme of "
            "the same name keeps its file, a file that names no theme is never replaced); theme.changed follows when "
            "it is the active theme. Built-in names are refused (read-only: save a copy under another name); "
            "NOT_AVAILABLE without a user configuration folder.",
            R"({"type":"object","properties":{"theme":{"type":"object","description":"a theme document )"
            R"((04_editor.md 3.15); missing members take its base's values"},"name":{"type":"string",)"
            R"("description":"saves the theme under this name instead of its own"}},"required":["theme"],)"
            R"("additionalProperties":false})",
            R"({"type":"object","properties":{"name":{"type":"string"},"file":{"type":"string","description":)"
            R"("the file in <user config>/themes"},"active":{"type":"string","description":"the active theme )"
            R"(afterwards: the saved theme's name when it is the one the editor shows"}}})",
            command_flags::NONE,
            &theme_save
          )
        );
        add_command(
          registry,
          make_command(
            "editor.theme.delete",
            "Delete Theme",
            "Deletes a user theme's file (built-in themes are read-only); deleting the chosen theme chooses Midnight "
            "and theme.changed follows.",
            R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],)"
            R"("additionalProperties":false})",
            R"({"type":"object","properties":{"name":{"type":"string"},"file":{"type":"string"},"active":)"
            R"({"type":"string","description":"the active theme afterwards"}}})",
            command_flags::NONE,
            &theme_delete
          )
        );
    }

    void register_preference_commands(command_registry &registry) {
        constexpr std::string_view PREFERENCES_PROPERTIES =
          R"("gameShape":{"type":"string","description":"selected name or free"},)"
          R"("gameShapes":{"type":"array","description":"available Game previews. Zero dimensions mean Free Aspect. )"
          R"(Other dimensions are pixels when pixels is true, otherwise a ratio.","items":{"type":"object"}},)"
          R"("activeTheme":{"type":"string","description":"the theme the user chose with editor.theme.set"},)"
          R"("uiScale":{"type":"integer","description":"the UI scale in percent, 50 to 300"},)"
          R"("codeLigatures":{"type":"boolean","description":"the code font's ligatures are drawn"},)"
          R"("boxSelection":{"type":"string","enum":["intersect","origin","encompass"],"description":"what a box )"
          R"(drawn in the Scene view selects: what it touches, what has its origin in it, what lies in it whole"},)"
          R"("preciseIntersect":{"type":"boolean","description":"test triangles and visible pixels on the edge )"
          R"(of the box in Intersect mode, off by default"},)"
          R"("rotationForm":{"type":"string","enum":["angles","quaternion"]},)"
          R"("colourForm":{"type":"string","enum":["rgba","rgba255","hsva","hex","integer"]},)"
          R"("undoSteps":{"type":"integer","description":"the most steps the undo history keeps"},)"
          R"("undoSizeMib":{"type":"integer","description":"the most MiB it takes, in memory and on disk together"},)"
          R"("warnUnrecorded":{"type":"boolean","description":"the editor window asks before a change that is too )"
          R"(large to undo; it asks before one that deletes either way"},)"
          R"("graphicsBackend":{"type":"string","enum":["auto","d3d12","vulkan"],"description":"what the editor )"
          R"(window draws with, from its next start or project on; another one where this PC lacks it"},)"
          R"("gpuValidation":{"type":"string","enum":["off","debug_layer","gpu_based"],"description":"how much the )"
          R"(editor window's graphics device checks, from its next start or project on"},)"
          R"("matchGameExposure":{"type":"boolean","description":"the lit Scene view is as bright as the game )"
          R"(camera's picture"})";
        add_command(
          registry,
          make_command(
            "editor.preferences.get",
            "Get Preferences",
            "The user's editor preferences as this editor holds them: the chosen theme, the UI scale, the code "
            "ligatures switch, default rotation and colour forms, what a box in the Scene view selects and whether "
            "the view matches the game's exposure, Game preview and choices, the limits of the undo history, "
            "the question before a change that "
            "cannot be undone, and the graphics backend and GPU validation of the editor window.",
            R"({"type":"object","additionalProperties":false})",
            std::format(R"({{"type":"object","properties":{{{}}}}})", PREFERENCES_PROPERTIES),
            command_flags::NONE,
            &preferences_get
          )
        );
        add_command(
          registry,
          make_command(
            "editor.preferences.set",
            "Change Preferences",
            "Changes the preferences given, at least one, and saves them in the user settings: codeLigatures switches "
            "the code font's ligatures, boxSelection chooses what a box in the Scene view selects, and "
            "preciseIntersect tests triangles and visible pixels for Intersect. gameShape selects a Game preview "
            "by name from editor.preferences.get gameShapes. Use free to fit the panel. matchGameExposure "
            "makes the lit Scene view as bright as the game camera's picture, undoSteps and undoSizeMib limit the "
            "undo history, and lowering one drops the oldest undo steps at once. graphicsBackend and gpuValidation "
            "choose what the editor window draws with from its next start, or the next project it opens, on: a "
            "backend this PC lacks falls back to another, --rhi and --gpu-validation win, and exported games keep "
            "their project's own. rotationForm and colourForm set the "
            "default Inspector modes for rows without their own choice. warnUnrecorded switches the question the "
            "editor window asks before a change of its own that is too large to undo (off, such a change runs at once "
            "and clears the undo history, but one that deletes still asks). In memory only without a user "
            "configuration folder, or when the file cannot be written (one warning). Works headless too. Per-user UI "
            "state, not undoable.",
            std::format(
              R"({{"type":"object","properties":{{"codeLigatures":{{"type":"boolean"}},)"
              R"("boxSelection":{{"type":"string","enum":["intersect","origin","encompass"]}},)"
              R"("preciseIntersect":{{"type":"boolean"}},)"
              R"("gameShape":{{"type":"string"}},)"
              R"("rotationForm":{{"type":"string","enum":["angles","quaternion"]}},)"
              R"("colourForm":{{"type":"string","enum":["rgba","rgba255","hsva","hex","integer"]}},)"
              R"("undoSteps":{{"type":"integer","minimum":{},"maximum":{}}},)"
              R"("undoSizeMib":{{"type":"integer","minimum":{},"maximum":{}}},)"
              R"("warnUnrecorded":{{"type":"boolean"}},)"
              R"("matchGameExposure":{{"type":"boolean"}},)"
              R"("graphicsBackend":{{"type":"string","enum":["auto","d3d12","vulkan"]}},)"
              R"("gpuValidation":{{"type":"string","enum":["off","debug_layer","gpu_based"]}}}},)"
              R"("additionalProperties":false}})",
              MIN_UNDO_STEPS,
              MAX_UNDO_STEPS,
              MIN_UNDO_SIZE_MIB,
              MAX_UNDO_SIZE_MIB
            ),
            std::format(
              R"({{"type":"object","properties":{{{},"persisted":{{"type":"boolean","description":"false: kept for )"
              R"(this session only"}}}}}})",
              PREFERENCES_PROPERTIES
            ),
            command_flags::NONE,
            &preferences_set
          )
        );
    }
}
