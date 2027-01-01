#include "conjure/editor/ui/editor_workspace.h"

#include "editor/core/commands/script_files.h"
#include "editor/core/component_access.h"
#include "editor/ui/prefab_screen.h"
#include "editor/core/script_build.h"
#include "editor/core/script_source.h"
#include "editor/core/script_move.h"
#include "editor/ui/display_text.h"
#include "editor/ui/folder_picker.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/script_attachment.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/scene/scene.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/document_scripts.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The scripts of editor_workspace's Assets menu (code sweep W5-EDITOR-MENUS-B): the dialog of Create > Script..., which
// sends script.create, and Compile scripts, which sends script.compile and, once the build succeeded, script.reload;
// with them the New script and Script errors dialogs. The compile's answer comes frames later (the command parks): a
// support::tracked_command waits for it, and poll_script_requests() takes it once per frame, before the dialogs draw. A
// build that failed with an error to list opens Script errors; any other refusal is a message; a compile cancelled by
// the engine going away is neither. What the answer opens waits while another dialog is up.
//
// The Entity menu's Attach script... and Create prefab... (code sweep W5-EDITOR-MENUS-C) and their dialogs, which act
// on the selection when the dialog opened: Attach script sends script.attach for each missing class
// chosen from script.list's, Create prefab sends prefab.create through a second tracker, whose answer comes once the
// new prefab loaded. While the dialog is up a refusal stays in it and a success closes it; once it was cancelled a
// refusal is a message (held like a compile's), unless the engine cancelled the request as it went away.
//
// Drawn with the widget kit alone, so the file includes no ImGui (the kit-only rule,
// docs/design/04b_editor_widget_kit.md 3.16.7).

namespace conjure::editor::ui {

    namespace script_files = conjure::editor::support;

    namespace {
        // Compile scripts is drawn only in a build with the scripting module: without it script.compile can only
        // answer NOT_AVAILABLE. Create > Script... is drawn in every build (script.create writes files alone).
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        constexpr bool SCRIPTING_BUILT = true;
#else
        constexpr bool SCRIPTING_BUILT = false;
#endif

        // New Script's template dropdown and Script Errors' list.
        constexpr std::string_view ERRORS_LIST_KEY = "errors";

        // The question about scripts outside the assets folder, and its list of files.
        constexpr std::string_view SCRIPT_MOVE_DIALOG_KEY = "move_scripts";

        // The kit keys of Attach script's class dropdown and of its list.

        /// <summary>
        /// What the person is told when a change they let run without undo is refused after all, because something
        /// changed while the question was up; "" when it ran. The commands' own messages are for programs.
        /// </summary>
        [[nodiscard]] std::string unrecorded_refusal(std::string_view label, const protocol_response &answer) {
            // Cancelled: the engine went away (a project switch, the editor closing).
            if (answer.ok || answer.errorCode == protocol_error_code::CANCELLED) {
                return "";
            }
            std::string_view cause = answer.errorMessage;
            if (answer.errorCode == protocol_error_code::STALE_STATE) {
                cause = "The scene or what it was about changed meanwhile, or Play started or stopped.";
            } else if (answer.errorCode == protocol_error_code::WRONG_PLAY_STATE) {
                cause = "The game was started meanwhile. Stop playing first.";
            } else if (answer.errorDetails.root()["unsaved"].as_bool(false)) {
                cause = "The open scene was changed meanwhile. Save it first.";
            }
            return std::format("{} was not carried out. {}", label, cause);
        }

        // What Attach script and Create prefab say when the entity they act on was destroyed while they were up.
        constexpr std::string_view ENTITY_GONE = "The entity is gone: select another one.";

        // Suggested name when the selected entity has no usable name.
        constexpr std::string_view DEFAULT_PREFAB_NAME = "prefab";

        // script.create's templates, by editor_workspace::mScriptTemplate; the first is its default.
        constexpr std::array<std::string_view, 2> SCRIPT_TEMPLATES = {"Behaviour", "Empty"};

        // The most rows the Script errors list shows before it scrolls.
        constexpr usize MAX_ERROR_ROWS = 10;

        /// <summary>
        /// True when the project's assets hold a C# file. Called only from a branch a build without the scripting
        /// module discards (if constexpr), hence maybe_unused: Clang's -Wunneeded-internal-declaration would fail that
        /// build.
        /// </summary>
        [[nodiscard, maybe_unused]] bool has_scripts(editor_context &context) {
            const engine::project *project = context.project();
            const assets::asset_database *database = context.asset_database();
            return project != nullptr && database != nullptr &&
              !engine::find_project_scripts(*database, project->assets_directory()).empty();
        }

        /// <summary>
        /// A Script errors line's message: "<location>: <message>", or the message alone without a location.
        /// </summary>
        [[nodiscard]] std::string diagnostic_text(std::string_view location, std::string_view message) {
            return location.empty() ? std::string(message) : std::format("{}: {}", location, message);
        }

        /// <summary>
        /// 'file' relative to 'folder', when it is absolute and lies inside the folder as spelt (lexically, so a file
        /// the build named through another spelling of the folder does not); empty otherwise.
        /// </summary>
        [[nodiscard]] std::filesystem::path relative_inside(
          std::string_view file,
          const std::filesystem::path &folder
        ) {
            const std::filesystem::path path = support::path_from_utf8(file);
            if (folder.empty() || !path.is_absolute()) {
                return {};
            }
            const std::filesystem::path relative = path.lexically_normal().lexically_relative(
              folder.lexically_normal()
            );
            const bool inside = !relative.empty() && relative != std::filesystem::path(".") &&
              *relative.begin() != std::filesystem::path("..");
            return inside ? relative : std::filesystem::path();
        }

        /// <summary>
        /// A diagnostic's 'file' when it is a script, as script.open takes it; "" for a file that would be refused (the
        /// project file, one the build generated) and for none.
        /// </summary>
        [[nodiscard]] std::string diagnostic_script(
          std::string_view file,
          const std::filesystem::path &assetsFolder
        ) {
            const bool isScript = core::str::iends_with(file, ".cs") && !relative_inside(file, assetsFolder).empty();
            return isScript ? std::string(file) : std::string();
        }

        /// <summary>
        /// Where a diagnostic of script.compile's answer points: "<file>(<line>,<column>)", "<file>(<line>)" without
        /// a column and "<file>" without a line; "" when it names no file. A file inside 'projectFolder'
        /// (relative_inside) is shown relative to it, with forward slashes; any other file as the build named it.
        /// </summary>
        [[nodiscard]] std::string diagnostic_location(
          const core::json::value &diagnostic,
          const std::filesystem::path &projectFolder
        ) {
            const std::string_view file = diagnostic["file"].as_string();
            if (file.empty()) {
                return {};
            }
            std::string shown(file);
            const std::filesystem::path relative = relative_inside(file, projectFolder);
            if (!relative.empty()) {
                shown = support::utf8_from_path(relative);
            }
            const u64 line = diagnostic["line"].as_u64();
            const u64 column = diagnostic["column"].as_u64();
            if (line == 0) {
                return shown;
            }
            if (column == 0) {
                return std::format("{}({})", shown, line);
            }
            return std::format("{}({},{})", shown, line, column);
        }

        /// <summary>
        /// True when 'guid' names a live entity of the open scene; false without a scene.
        /// </summary>
        [[nodiscard]] bool entity_exists(editor_context &context, std::string_view guid) {
            if (!context.has_scene()) {
                return false;
            }
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            if (!parsed.has_value() || parsed->is_null()) {
                return false;
            }
            return context.scene().resolve_guid(*parsed).has_value();
        }

        /// <summary>
        /// An entity's name as the last segment of a prefab path: every character but an ASCII letter, a digit,
        /// '-', '_' and a space becomes one '_' (a UTF-8 sequence is one character), and a name that is empty or
        /// all spaces becomes DEFAULT_PREFAB_NAME.
        /// </summary>
        [[nodiscard]] std::string prefab_file_name(std::string_view name) {
            std::string out = {};
            out.reserve(name.size());
            for (const char character : name) {
                const u8 byte = static_cast<u8>(character);
                const bool kept = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                  (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == ' ';
                if (kept) {
                    out.push_back(character);
                    continue;
                }
                // A UTF-8 continuation byte belongs to the character its lead byte already replaced.
                if ((byte & 0xC0) == 0x80) {
                    continue;
                }
                out.push_back('_');
            }
            if (core::str::trim(out).empty()) {
                return std::string(DEFAULT_PREFAB_NAME);
            }
            return out;
        }

        /// <summary>
        /// The classes Attach script offers: the sorted, de-duplicated union of the scripts among script.list's
        /// scripts[].classes (read from the project's sources) and its loadedClasses (the running runtime's).
        /// </summary>
        [[nodiscard, maybe_unused]] std::vector<std::string> listed_classes(const core::json::value &listed) {
            std::vector<std::string> classes = {};
            const core::json::value scripts = listed["scripts"];
            for (usize index = 0; index < scripts.size(); ++index) {
                const core::json::value declared = scripts[index]["classes"];
                for (usize entry = 0; entry < declared.size(); ++entry) {
                    if (declared[entry]["script"].as_bool()) {
                        classes.emplace_back(declared[entry]["className"].as_string());
                    }
                }
            }
            const core::json::value loaded = listed["loadedClasses"];
            for (usize index = 0; index < loaded.size(); ++index) {
                const std::string_view name = loaded[index].as_string();
                if (!name.empty()) {
                    classes.emplace_back(name);
                }
            }
            std::sort(classes.begin(), classes.end());
            classes.erase(std::unique(classes.begin(), classes.end()), classes.end());
            return classes;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Scripts

    usize editor_workspace::script_error_count() const noexcept {
        return static_cast<usize>(std::count_if(
          mScriptDiagnostics.begin(),
          mScriptDiagnostics.end(),
          [](const script_diagnostic &diagnostic) {
              return diagnostic.isError;
          }
        ));
    }

    void editor_workspace::draw_script_items(editor_context &context) {
        if constexpr (SCRIPTING_BUILT) {
            const bool hasProject = context.has_project();
            kit::menu_separator();
            // One build at a time, the editor's or a protocol client's. The list of scripts is read last, and only
            // while this menu is open.
            const bool waiting = mCompileRequest != nullptr && mCompileRequest->waiting();
            const bool canCompile = hasProject && !context.safe_mode() && !context.script_compile_pending() &&
              !waiting && has_scripts(context);
            if (kit::menu_item("Compile scripts", {.label = "Compile scripts", .enabled = canCompile})) {
                start_script_compile(context);
            }
        }
    }

    void editor_workspace::draw_entity_script_items(editor_context &context) {
        const bool hasPrimary = context.has_scene() && !context.selection().primary().is_null();
        if constexpr (SCRIPTING_BUILT) {
            // script.attach is a scene edit allowed while playing (the play-edit log keeps it); it needs a runtime.
            const bool canAttach = hasPrimary && context.can_run_scripts();
            if (kit::menu_item("Attach script...", {.label = "Attach Script...", .enabled = canAttach})) {
                open_dialog(context, dialog_kind::ATTACH_SCRIPT);
            }
        }
        // prefab.create is an editing-state command and needs the asset database, which a cooked project lacks; one
        // request at a time.
        const bool waiting = mPrefabRequest != nullptr && mPrefabRequest->waiting();
        const bool canCreatePrefab = hasPrimary && context.play().is_editing() && context.asset_database() != nullptr &&
          context.assets() != nullptr && !waiting && !context.editing_prefab();
        if (kit::menu_item("Create prefab...", {.label = "Create Prefab...", .enabled = canCreatePrefab})) {
            open_dialog(context, dialog_kind::CREATE_PREFAB);
        }
        if (context.editing_prefab()) {
            (void) kit::tooltip("Return to the scene to create a prefab from a part.");
        }
    }

    void editor_workspace::prepare_entity_dialog(editor_context &context, dialog_kind kind) {
        mDialogEntity.clear();
        mDialogEntityName.clear();
        const core::uuid primary = context.has_scene() ? context.selection().primary() : core::uuid();
        if (!primary.is_null()) {
            mDialogEntity = primary.to_string();
            const core::result<ecs::entity> entity = context.scene().resolve_guid(primary);
            if (entity.has_value()) {
                mDialogEntityName = std::string(context.scene().name_of(entity.value()).view());
            }
        }
        if (kind == dialog_kind::CREATE_PREFAB) {
            mDialogField = prefab_file_name(mDialogEntityName);
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        mScriptChoice = 0;
        mAttachment = std::exchange(context.script_request(), {});
        if (!mAttachment) {
            mAttachment = std::make_shared<script_attachment>();
            mAttachment->prepare(context);
        } else if (!mAttachment->targets.empty()) {
            mDialogEntity = mAttachment->targets.front().guid.to_string();
            mDialogEntityName = mAttachment->targets.front().name;
        }
        mDialogProblem = mAttachment->problem;
#endif
    }

    /*-----------------------------------------------------------------------*/
    // Missing Script

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    namespace {
        /// <summary>
        /// Read the selected file together with its possible base classes. The picker can beat the asset watcher.
        /// Without a picker offer the scripts in the project, including ones only the loaded build knows about.
        /// </summary>
        [[nodiscard]] core::result<std::vector<std::string>> locate_choices(
          editor_context &context,
          const std::filesystem::path &picked
        ) {
            if (picked.empty()) {
                CONJURE_TRY_ASSIGN(const auto listed, support::run_command(
                  context, "script.list", core::json::document::object()
                ));
                std::vector<std::string> names = listed_classes(listed.root());
                // A build from before the loss can still be loaded. It offers no file to repair the entry with.
                if (script_build *scripts = context.scripts(); scripts != nullptr) {
                    std::erase_if(names, [scripts](const std::string &name) {
                        const script_section &section = scripts->section(scripting::script_name_hash(name), name);
                        return section.state == engine::script_section_state::MISSING;
                    });
                }
                return names;
            }
            CONJURE_TRY_ASSIGN(const auto project, script_files::require_script_project(context));
            CONJURE_TRY_ASSIGN(const auto text, script_files::read_file_if_there(picked));
            if (!text.has_value()) {
                return core::error(core::error_code::IO_FAILURE, "The selected file has gone. Try Locate again.");
            }
            std::vector<csharp::source_file> files = {};
            for (const engine::project_script &script : project.scripts()) {
                std::error_code error = {};
                if (!std::filesystem::equivalent(core::native_path(script.file), core::native_path(picked), error)) {
                    files.push_back(csharp::read_project_source(script));
                }
            }
            files.push_back(csharp::read_source(*text));
            csharp::find_script_classes(files);
            std::vector<std::string> choices = {};
            for (const csharp::class_declaration &type : files.back().classes) {
                const u64 hash = scripting::script_name_hash(type.fullName);
                const bool known = !type.baseNames.empty() && context.scripts() != nullptr &&
                  context.scripts()->class_info(hash) != nullptr;
                if (!type.isFileLocal && !type.isGeneric && !type.isAbstract && (type.isScript || known)) {
                    choices.push_back(type.fullName);
                }
            }
            std::ranges::sort(choices);
            choices.erase(std::unique(choices.begin(), choices.end()), choices.end());
            return choices;
        }

        [[nodiscard]] bool in_script_folder(const std::filesystem::path &file, const std::filesystem::path &folder) {
            std::error_code error = {};
            const std::filesystem::path parent = core::canonical_path(folder, error);
            if (error) {
                return false;
            }
            const std::filesystem::path relative = file.lexically_relative(parent);
            return !relative.empty() && !relative.has_root_path() && *relative.begin() != "..";
        }
    }

    void editor_workspace::start_locate(editor_context &context, u64 hash) {
        script_build *scripts = context.scripts();
        if (scripts == nullptr || context.project() == nullptr) {
            return;
        }
        const script_section &lost = scripts->section(hash, {});
        if (lost.state != engine::script_section_state::MISSING) {
            return;
        }
        mLocate = {.scene = context.scene_generation(), .hash = hash, .name = lost.name};
        const engine::project &project = *context.project();
        const std::filesystem::path assets = project.assets_directory();
        const kit::path_picker &picker = kit::require_kit().picker();
        if (picker.pick && picker.unavailable.empty()) {
            const std::filesystem::path previous = lost.lastFile.parent_path();
            std::error_code error = {};
            const bool exists = !previous.empty() && std::filesystem::is_directory(core::native_path(previous), error);
            const std::string folder = support::utf8_from_path(exists ? previous : assets);
            const std::optional<std::string> chosen = picker.pick({
              .kind = kit::path_kind::OPEN_FILE, .filterName = "C# scripts", .extensions = "cs", .folder = folder,
            });
            if (!chosen.has_value()) {
                return;
            }
            mLocate.picked = core::canonical_path(support::path_from_utf8(*chosen), error);
            if (error || !core::str::iends_with(support::utf8_from_path(mLocate.picked), ".cs") ||
                !std::filesystem::is_regular_file(core::native_path(mLocate.picked), error)) {
                show_message("Choose a C# script file ending in .cs.");
                return;
            }
            if (!in_script_folder(mLocate.picked, assets)) {
                if (in_script_folder(mLocate.picked, engine::old_scripts_folder(project.root_directory()))) {
                    context.look_for_old_scripts();
                    if (context.script_move_prompt() != nullptr) {
                        return;
                    }
                }
                const std::filesystem::path destination = previous.empty() ? engine::default_scripts_folder(assets) :
                  previous;
                mLocate.target = destination / mLocate.picked.filename();
                const std::string relative = support::utf8_from_path(
                  mLocate.target.lexically_relative(project.root_directory())
                );
                if (std::filesystem::exists(core::native_path(mLocate.target), error)) {
                    show_message(std::format("{} already exists. Nothing was copied.", relative));
                    return;
                }
                mLocate.folder = support::utf8_from_path(mLocate.target.parent_path().lexically_relative(
                  project.root_directory()
                ));
            }
        }

        auto choices = locate_choices(context, mLocate.picked);
        if (!choices.has_value()) {
            show_message(std::string(choices.get_error().message()));
            return;
        }
        mScriptClasses = std::move(choices).value();
        if (mScriptClasses.empty() && !mLocate.picked.empty()) {
            show_message(std::format(
              "{} holds no script. A script is a class that derives from ScriptBehaviour.",
              support::utf8_from_path(mLocate.picked.filename())
            ));
            return;
        }
        const auto same = std::ranges::find(mScriptClasses, mLocate.name);
        mScriptChoice = same == mScriptClasses.end() ? 0 : static_cast<usize>(same - mScriptClasses.begin());
        if (mScriptClasses.size() != 1 || mLocate.picked.empty()) {
            open_dialog(context, dialog_kind::WHICH_SCRIPT);
        } else {
            finish_locate(context, false);
        }
    }

    void editor_workspace::finish_locate(editor_context &context, bool confirmed) {
        if (!context.has_scene() || context.scene_generation() != mLocate.scene || !context.play().is_editing()) {
            show_message("The scene changed or Play started. Stop the game and try Locate again.");
            return;
        }
        const bool copying = !mLocate.target.empty();
        if (copying && !confirmed) {
            open_dialog(context, dialog_kind::COPY_SCRIPT);
            return;
        }
        const std::string &chosen = mScriptClasses[mScriptChoice];
        if (!copying) {
            const auto current = locate_choices(context, mLocate.picked);
            if (!current.has_value() || std::ranges::find(current.value(), chosen) == current.value().end()) {
                show_message(std::format("{} is no longer there. Try Locate again.", chosen));
                return;
            }
        }
        const core::result<void> linked = script_files::locate_script(
          context,
          mLocate.hash,
          mLocate.name,
          chosen,
          copying ? mLocate.picked : std::filesystem::path(),
          mLocate.target
        );
        if (!linked.has_value()) {
            show_message(std::string(linked.get_error().message()));
            return;
        }
        start_script_compile(context);
    }
#endif

    bool editor_workspace::draw_locate_dialog(editor_context &context, kit::modal_dialog &dialog) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const bool copying = mDialog == dialog_kind::COPY_SCRIPT;
        bool valid = !mScriptClasses.empty();
        prompt question(copying ? "Copy Script" : "Locate Script");
        if (copying) {
            const auto folder = context.project() == nullptr ? std::string("assets") :
              support::utf8_from_path(context.project()->description().assetsRoot);
            string_builder line = {};
            line.append_strong(support::utf8_from_path(mLocate.picked.filename()));
            line.append(" is outside ").append_name(folder, icons::FOLDER);
            line.append(". Conjure only uses scripts in there, so a copy goes to ");
            question.add_text_line(std::move(line.append_asset_ref(mLocate.folder, icons::FOLDER).append(".")));
        } else if (!valid) {
            question.add_text_line("There are no scripts in this project.");
        } else {
            question.add_widgets([&] {
                valid = mLocateTree->scripts(mScriptClasses, mScriptChoice, dialog.appearing());
                question.set_button_enabled("Use", valid);
            });
        }
        question.add_button(copying ? "Copy" : "Use", button_look::PRIMARY, [&] {
            finish_locate(context, copying);
        }, copying || valid);
        question.add_button("Cancel");
        return question.draw(dialog);
#else
        (void) context;
        (void) dialog;
        return true;
#endif
    }

    void editor_workspace::start_script_compile(editor_context &context) {
        if (context.safe_mode()) {
            // Scripts that were just moved or located compile once the project is trusted. Asking now would only show
            // a refusal, as if the move had failed.
            return;
        }
        if (mCompileRequest == nullptr) {
            mCompileRequest = std::make_unique<support::tracked_command>();
        }
        // What an earlier compile left for the dialogs belongs to the build this one replaces.
        mScriptDiagnostics.clear();
        mOpenDiagnostic = 0;
        mScriptErrorsWaiting = false;
        mScriptMessageWaiting.clear();
        mScriptOpenRefusal.clear();
        // The twin of the protocol's script.compile, then script.reload (poll_script_requests, once the build
        // answered).
        const core::result<void> started = mCompileRequest->start(
          context,
          "script.compile",
          core::json::document::object()
        );
        if (!started.has_value()) {
            mScriptMessageWaiting = started.get_error().message();
        }
    }

    void editor_workspace::poll_script_requests(editor_context &context) {
        if (mCompileRequest != nullptr) {
            const std::optional<protocol_response> answer = mCompileRequest->take();
            if (answer.has_value()) {
                take_compile_answer(context, *answer);
            }
        }
        auto *settings = dynamic_cast<project_settings_panel *>(find_panel("project_settings"));
        if (settings != nullptr && settings->take_compile_request(context)) {
            start_script_compile(context);
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A Play that did not start because its build failed says so as Compile scripts does.
        if (script_build *scripts = context.scripts(); scripts != nullptr) {
            const std::optional<protocol_response> failure = scripts->take_play_failure();
            if (failure.has_value()) {
                take_compile_answer(context, *failure);
            }
        }
#endif
        if (mPrefabRequest != nullptr) {
            const std::optional<protocol_response> answer = mPrefabRequest->take();
            if (answer.has_value()) {
                take_prefab_answer(*answer);
            }
        }
        if (mUnrecordedRequest != nullptr) {
            const std::optional<protocol_response> answer = mUnrecordedRequest->take();
            if (answer.has_value()) {
                mUnrecordedMessageWaiting = unrecorded_refusal(mUnrecordedLabel, *answer);
                if (mUnrecordedDuplicate && answer->ok && entity_menu::select_copy(context, answer->result)) {
                    reveal_created(context);
                }
            }
        }
        // What an answer opens waits until no other dialog is up: replacing one would drop what the user typed in
        // it, or an action the unsaved-changes prompt holds. The questions the context holds are among them (the trust
        // question, D27), as they are for the global shortcuts, and so are a drop's import, whose dialog holds its
        // Cancel, and any question a panel asks (a large drop's, a delete's). One at a time: the next waits until the
        // dialog opened here closes.
        if (mDialog != dialog_kind::NONE || mSaveAsPending || asks_person(context) ||
            assets_importing() || kit::any_popup_open()) {
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        {
            auto *front = context.viewed_prefab();
            const prefab_target target(context, front ? front->address() : prefab_address{});
            auto *inspector = front ? (target && mPrefabScreen ? mPrefabScreen->inspector(front->token) : nullptr) :
              dynamic_cast<inspector_panel *>(find_panel("inspector"));
            if (auto &request = context.script_request()) {
                if (request->failure) {
                    take_compile_answer(context, *request->failure);
                } else if (!request->problem.empty()) {
                    show_message(request->problem);
                } else if (!request->current(context)) {
                    show_message("The selection or document changed. Choose the script again.");
                } else {
                    open_dialog(context, dialog_kind::ATTACH_SCRIPT);
                }
                request.reset();
                return;
            }
            const u64 hash = inspector ? inspector->take_locate_request() : 0;
            if (hash != 0 && context.has_scene() && context.play().is_editing()) {
                start_locate(context, hash);
                return;
            }
        }
#endif
        if (!mScriptMessageWaiting.empty()) {
            show_message(std::exchange(mScriptMessageWaiting, std::string()));
            return;
        }
        if (!mScriptOpenRefusal.empty()) {
            show_message(std::exchange(mScriptOpenRefusal, std::string()));
            return;
        }
        if (!mPrefabMessageWaiting.empty()) {
            show_message(std::exchange(mPrefabMessageWaiting, std::string()));
            return;
        }
        if (!mUnrecordedMessageWaiting.empty()) {
            show_message(std::exchange(mUnrecordedMessageWaiting, std::string()));
            return;
        }
        if (std::string refusal = context.imports().take_refusal(); !refusal.empty()) {
            show_message(std::move(refusal));
            return;
        }
        if (!mSceneToAskAgain->empty()) {
            const core::result<void> asked =
              request_open_scene(context, std::exchange(*mSceneToAskAgain, std::string()));
            if (!asked.has_value()) {
                show_message(asked.get_error().message());
            }
            return;
        }
        if (mScriptErrorsWaiting) {
            mScriptErrorsWaiting = false;
            open_dialog(context, dialog_kind::SCRIPT_ERRORS);
        }
    }

    std::string editor_workspace::load_compiled_scripts(editor_context &context) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const bool isEditing = context.play().is_editing();
        const script_build *scripts = context.scripts();
        // A Play that waited for this build has loaded it, and its game runs already.
        if (isEditing || scripts == nullptr || !scripts->is_loaded()) {
            protocol_request request = {};
            request.command = "script.reload";
            const std::optional<protocol_response> reloaded = context.dispatcher().dispatch(request);
            if (reloaded.has_value() && !reloaded->ok) {
                const bool isStale = scripts != nullptr && reloaded->errorCode == protocol_error_code::STALE_STATE;
                if (isStale && !isEditing) {
                    mScriptMessageWaiting = scripts->why_game_keeps_scripts();
                } else if (!isStale || !scripts->compiles_by_itself()) {
                    mScriptMessageWaiting = reloaded->errorMessage;
                }
                // Otherwise a file was saved during the build, and the editor compiles again by itself.
                return "";
            }
        }
        const usize classes = context.scripting()->classes().size();
        return std::format(": {} {} loaded", classes, classes == 1 ? "class" : "classes");
#else
        (void) context;
        return "";
#endif
    }

    void editor_workspace::take_compile_answer(editor_context &context, const protocol_response &answer) {
        const std::filesystem::path folder =
          context.project() != nullptr ? context.project()->root_directory() : std::filesystem::path();
        if (answer.ok) {
            // No dialog lists what the compiler warns about in a build that succeeds.
            const core::json::value warnings = answer.result.root()["diagnostics"];
            for (usize index = 0; index < warnings.size(); ++index) {
                const core::json::value warning = warnings[index];
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", diagnostic_text(
                  diagnostic_location(warning, folder),
                  std::format("{} {}", warning["code"].as_string(), warning["message"].as_string())
                ));
            }
            // The running scripts become that build's. Without a scripting runtime (a build without the module, an
            // editor that started none) there is nothing to reload.
            // Not inside the log line: its arguments are evaluated only while INFO is logged.
            const std::string loaded = context.can_run_scripts() ? load_compiled_scripts(context) : std::string();
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "Scripts compiled in {:.1f} s{}.",
              answer.result.root()["durationMs"].as_f64() / 1000.0,
              loaded
            );
            return;
        }
        if (answer.errorCode == protocol_error_code::CANCELLED) {
            // The engine went away before the build ended (a project switch, the editor closing): nothing to report.
            return;
        }
        const core::json::value diagnostics = answer.errorDetails.root()["diagnostics"];
        if (answer.errorCode == protocol_error_code::COMPILE_FAILED && diagnostics.size() > 0) {
            mScriptDiagnostics.clear();
            mScriptDiagnostics.reserve(diagnostics.size());
            const std::filesystem::path assets =
              context.project() != nullptr ? context.project()->assets_directory() : std::filesystem::path();
            mOpenDiagnostic = diagnostics.size();
            for (usize index = 0; index < diagnostics.size(); ++index) {
                const core::json::value diagnostic = diagnostics[index];
                script_diagnostic entry = {};
                const auto code = diagnostic["code"].as_string();
                const auto location = diagnostic_location(diagnostic, folder);
                entry.message = std::string(diagnostic["message"].as_string());
                const auto file = diagnostic["file"].as_string();
                entry.summary = std::string(file.substr(file.find_last_of("/\\") + 1));
                if (!entry.summary.empty() && diagnostic["line"].as_u64() != 0) {
                    entry.summary += std::format(":{}", diagnostic["line"].as_u64());
                }
                entry.text = diagnostic_text(location, entry.message);
                if (!code.empty()) {
                    entry.text = std::format("{} {}", code, entry.text);
                }
                entry.script = diagnostic_script(file, assets);
                entry.isError = diagnostic["severity"].as_string() == "error";
                if (!entry.script.empty() && (mOpenDiagnostic == diagnostics.size() ||
                    (entry.isError && !mScriptDiagnostics[mOpenDiagnostic].isError))) {
                    mOpenDiagnostic = index;
                }
                mScriptDiagnostics.push_back(std::move(entry));
            }
            if (script_error_count() > 0) {
                mScriptErrorsWaiting = true;
                return;
            }
            // Warnings alone: the build failed for a reason no diagnostic names (an MSBuild or SDK failure the
            // output's parser does not read), which only the command's message says. Listing the warnings instead
            // would hide it.
            mScriptDiagnostics.clear();
        }
        // NOT_AVAILABLE (no usable .NET SDK, with where to get one), BUSY, PATH_NOT_FOUND, TIMEOUT, and a failed build
        // without an error among its diagnostics ("dotnet build exited with 1 (0 error(s))"): the message says it all.
        mScriptMessageWaiting = answer.errorMessage;
    }

    void editor_workspace::take_prefab_answer(const protocol_response &answer) {
        const bool dialogUp = mDialog == dialog_kind::CREATE_PREFAB;
        if (answer.ok) {
            // The prefab is saved and the entity is its first instance, one undoable step (Undo deletes the file and
            // unpacks the instance through the command's inverse). The dialog, if still up, is done; draw_dialogs
            // closes its popup.
            if (dialogUp) {
                mDialog = dialog_kind::NONE;
            }
            return;
        }
        if (answer.asked) {
            // The question whether to go on without undo takes the dialog's place.
            return;
        }
        if (dialogUp) {
            // A refusal at dispatch ("already exists", the mount rule) or at completion (STALE_STATE): the dialog
            // stays up with the reason, and Create may be pressed again.
            mDialogProblem = answer.errorMessage;
            return;
        }
        // The user cancelled the dialog while the request waited. The engine going away (a project switch, the editor
        // closing) cancels it too, which, as for a compile, is nothing to report.
        if (answer.errorCode == protocol_error_code::CANCELLED) {
            return;
        }
        mPrefabMessageWaiting = answer.errorMessage;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Dialogs

    bool editor_workspace::draw_new_script_dialog(editor_context &context, kit::modal_dialog &dialog) {
        mScriptTemplate = std::min(mScriptTemplate, SCRIPT_TEMPLATES.size() - 1);
        prompt question("New Script");
        question.add_widgets([&] {
            const auto item = SCRIPT_TEMPLATES[mScriptTemplate] == "Empty" ?
              support::new_item::EMPTY_SCRIPT : support::new_item::SCRIPT;
            const bool valid = mLocation->named(
              context, dialog, open_assets_folder(context), item, mDialogField, mDialogProblem
            );
            question.set_button_enabled("Create", valid);
        });
        question.add_dropdown(
          "Template",
          {{std::string(SCRIPT_TEMPLATES[0])}, {std::string(SCRIPT_TEMPLATES[1])}},
          mScriptTemplate,
          [&](usize chosen) { mScriptTemplate = chosen; }
        );
        question.add_button("Create", button_look::PRIMARY, [&] {
            // The command's own check, said as a sentence first, so a typo is not an error in the log.
            core::json::document args = core::json::object({
              {"name", core::str::trim(mDialogField)},
              {"location", mLocation->folder()},
              {"template", SCRIPT_TEMPLATES[mScriptTemplate]},
            });
            return support::succeeded(support::run_status(context, "script.create", std::move(args)), mDialogProblem);
        });
        question.add_button("Cancel");
        return question.draw(dialog);
    }

    void editor_workspace::draw_script_move_prompt(editor_context &context) {
        // A stock ImGui widget in the dialog would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // The trust question goes first, and an action held for an answer of its own keeps its question.
        const bool isDue = context.script_move_prompt() != nullptr && !context.trust_prompt().has_value() &&
          !assets_importing() && !mPending.has_value() && !mSaveAsPending;
        if (isDue && !kit::is_popup_open(SCRIPT_MOVE_DIALOG_KEY)) {
            mScriptMoveProblem.clear();
            mScriptMovePair.clear();
            kit::open_popup(SCRIPT_MOVE_DIALOG_KEY);
        }
        if (!kit::is_popup_open(SCRIPT_MOVE_DIALOG_KEY)) {
            return;
        }
        const script_move_offer *offer = context.script_move_prompt();
        const std::string assetsFolder = context.project() == nullptr ? std::string("assets") :
          support::utf8_from_path(context.project()->description().assetsRoot);
        kit::modal_dialog dialog(SCRIPT_MOVE_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!isDue) {
            // A protocol client moved them, another project was opened, or the question waits.
            dialog.close();
            return;
        }
        const bool hasScripts = offer->scripts > 0;
        const bool failed = !mScriptMoveProblem.empty();
        prompt question(hasScripts ? "Move Scripts" : "Move Game.csproj", failed ? icons::FAILED : icons::NONE);
        if (failed) {
            question.add_text_line(
              mScriptMovePair.empty() ? std::string_view(mScriptMoveProblem) :
                std::string_view("These two are in each other's way. Rename or delete one, then try again:")
            );
        } else if (hasScripts) {
            string_builder line("Conjure only uses scripts in ");
            line.append_name(assetsFolder, icons::FOLDER).append(". The following files will be moved there:");
            question.add_text_line(std::move(line));
        } else {
            question.add_text_line("The following file will be moved to the project's folder:");
        }
        const auto &names = mScriptMovePair.empty() ? offer->files : mScriptMovePair;
        if (mScriptMoveList == nullptr || mScriptMoveNames != names) {
            mScriptMoveNames = names;
            mScriptMoveList = std::make_shared<prompt>();
            mScriptMoveList->begin_content_box();
            mScriptMoveList->add_asset_lines(names, names.size());
            mScriptMoveList->end_content_box();
        }
        question.add_content(mScriptMoveList);
        question.add_button(failed ? "Try Again" : "Move", button_look::PRIMARY, [&] {
            mScriptMovePair.clear();
            protocol_request request = {};
            request.command = "project.move_scripts";
            request.args = core::json::document::object();
            const auto answer = context.dispatcher().dispatch(request);
            if (answer.has_value() && !answer->ok) {
                mScriptMoveProblem = answer->errorMessage;
                const auto details = answer->errorDetails.root();
                if (details["from"].is_string() && details["to"].is_string()) {
                    mScriptMovePair.emplace_back(details["from"].as_string());
                    mScriptMovePair.emplace_back(details["to"].as_string());
                }
                if (!answer->asked) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "ui: project.move_scripts failed: {}", mScriptMoveProblem);
                }
                return false;
            }
            // The popup closes before the compile, which may ask for a prompt of its own.
            dialog.close();
            if (SCRIPTING_BUILT && hasScripts) {
                start_script_compile(context);
            }
            return false;
        });
        question.add_button("Not Now", button_look::PLAIN, [&] { context.dismiss_script_move_prompt(); });
        if (question.draw(dialog)) {
            dialog.close();
        }
    }

    bool editor_workspace::draw_script_errors_dialog(editor_context &context, kit::modal_dialog &dialog) {
        const usize errors = script_error_count();
        prompt question("Script Errors", icons::FAILED);
        question.add_text_line(std::format("Your scripts have {} error{}:", errors, errors == 1 ? "" : "s"));
        const auto open = [&](usize index) {
            mOpenDiagnostic = index;
            const auto opened = support::run_status(
              context, "script.open", core::json::object({{"path", mScriptDiagnostics[index].script}})
            );
            mScriptOpenRefusal = opened.has_value() ? std::string() : std::string(opened.get_error().message());
        };
        const auto &tokens = kit::require_kit().tokens();
        const f32 width = kit::available_width();
        const usize shownRows = std::min(mScriptDiagnostics.size(), MAX_ERROR_ROWS);
        const f32 height = tokens.px(kit::metric::LOG_ROW) * static_cast<f32>(shownRows);
        const kit::list_view_props props = {
          .rows = mScriptDiagnostics.size(),
          .look = kit::list_look::LOG,
          .size = math::vec2(width, height),
          .follow = false,
          .showTime = false,
        };
        question.add_widgets([&] {
            kit::list_view list(ERRORS_LIST_KEY, props);
            if (dialog.appearing() && mOpenDiagnostic < mScriptDiagnostics.size()) {
                list.reveal(mOpenDiagnostic);
            }
            while (list.step()) {
                for (usize index = list.first(); index < list.last(); ++index) {
                    const script_diagnostic &diagnostic = mScriptDiagnostics[index];
                    const kit::log_line line = {
                      .category = diagnostic.summary,
                      .message = diagnostic.message,
                      .level = diagnostic.isError ? core::log_level::ERR : core::log_level::WARN,
                      .pressable = !diagnostic.script.empty(),
                      .diagnostic = diagnostic.text,
                      .selected = index == mOpenDiagnostic,
                    };
                    if (list.line(index, line)) {
                        open(index);
                    }
                }
            }
        });
        question.add_button("Open Script", button_look::PRIMARY, [&] {
            open(mOpenDiagnostic);
            return false;
        }, mOpenDiagnostic < mScriptDiagnostics.size());
        question.add_button("Close");
        return question.draw(dialog);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    namespace {
        // A compiled version can still be in memory after its source disappeared or changed its class name.
        [[nodiscard]] std::vector<std::string_view> declarations(
          const core::json::value &listing, std::string_view name
        ) {
            std::vector<std::string_view> paths = {};
            for (const auto file : listing["scripts"]) {
                for (const auto type : file["classes"]) {
                    if (type["script"].as_bool() && type["className"].as_string() == name) {
                        paths.push_back(file["path"].as_string());
                    }
                }
            }
            std::sort(paths.begin(), paths.end());
            return paths;
        }
    }
#endif

    void remember_script_drag(editor_context &context, core::uuid file) {
        const auto original = context.dragged_asset_path(file);
        if (context.script_drag() || !core::str::iends_with(original, ".cs")) {
            return;
        }
        auto &drag = context.script_drag();
        drag = std::make_shared<script_attachment>();
        drag->file = file;
        drag->path = original;
        drag->moment = context.moment();
        const auto *front = context.viewed_prefab();
        if (front) {
            drag->document = front->address();
        }
        const auto selected = front ? front->selection.guids() : context.selection().guids();
        drag->selection.assign(selected.begin(), selected.end());
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (context.scripts() && context.play().is_editing()) {
            drag->inputs = context.scripts()->attachment_inputs();
        }
#endif
    }

    bool dragging_script(editor_context &context, core::uuid file) {
        const auto original = context.dragged_asset_path(file);
        if (!original.empty()) {
            return core::str::iends_with(original, ".cs");
        }
        const auto *database = context.asset_database();
        return database && core::str::iends_with(database->asset_path_of(file).value_or(""), ".cs");
    }

    void drop_script(editor_context &context, core::uuid file, core::uuid hit) {
        if (hit.is_null() || !context.has_scene() || !context.play().is_editing() || context.script_request()) {
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        auto request = std::make_shared<script_attachment>();
        request->shortcut = true;
        request->file = file;
        const auto *database = context.asset_database();
        const auto path = database ? database->asset_path_of(file) : std::nullopt;
        const auto &drag = context.script_drag();
        if (!path || !core::str::iends_with(*path, ".cs") || (drag && (drag->file != file || drag->path != *path))) {
            request->problem = "The script file moved or disappeared. Drag it again.";
        } else {
            request->path = *path;
            request->prepare(context, hit);
            if (!request->failure && request->problem.empty()) {
                if (drag && (drag->moment != request->moment || drag->document != request->document ||
                  drag->selection != request->selection || drag->inputs != request->inputs)) {
                    request->problem = "The selection, document, or scripts changed. Drag the file again.";
                } else if (request->classes.size() == 1 && request->attach(context, request->classes.front(), false)) {
                    return;
                }
            }
        }
        context.script_request() = std::move(request);
#else
        CONJURE_LOG_WARN(LOG_EDITOR, "Cannot attach '{}'. This editor lacks scripting.",
          context.dragged_asset_path(file));
#endif
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
}

namespace conjure::editor {
    void script_attachment::prepare(editor_context &context, core::uuid hit) {
        moment = context.moment();
        editing = context.play().is_editing();
        if (const auto *draft = context.editing_prefab()) {
            document = draft->address();
        }
        if (shortcut && (!editing || !context.can_run_scripts() || !context.has_project())) {
            problem = editing ? "Scripts cannot run in this project." : "Stop Play before attaching a script.";
            return;
        }
        const auto selected = context.selection().guids();
        selection.assign(selected.begin(), selected.end());
        const auto wanted = hit.is_null() || context.selection().contains(hit) ? selected : std::span(&hit, 1);
        for (const auto guid : wanted) {
            const auto target = context.scene().resolve_guid(guid);
            if (!target.has_value()) {
                problem = ui::ENTITY_GONE;
                return;
            }
            targets.push_back({guid, target->to_u64(), std::string(context.scene().name_of(*target).view())});
        }
        if (shortcut && context.scripts()) {
            auto &scripts = *context.scripts();
            inputs = scripts.attachment_inputs();
            if (const auto *failed = scripts.attachment_failure()) {
                failure = *failed;
                if (!file.is_null()) {
                    return;
                }
            }
        }
        // Read on open and confirm, never while the person is choosing.
        auto listed = ui::support::run_command(context, "script.list", core::json::document::object());
        if (!listed) {
            problem = listed.get_error().message();
            return;
        }
        listing = std::move(listed).value();
        if (!shortcut) {
            classes = ui::listed_classes(listing.root());
            return;
        }
        // A class left in the running assembly after a rename is not a source declaration.
        const bool compiled = context.scripts() && context.scripts()->is_loaded();
        for (const auto source : listing.root()["scripts"]) {
            if (!file.is_null() && source["path"].as_string() != path) {
                continue;
            }
            if (source.contains("error") || source.contains("notCompiled")) {
                if (!file.is_null()) {
                    const auto why = source.contains("error") ? source["error"] : source["notCompiled"];
                    problem = std::format("{}: {}", path, why.as_string());
                }
                continue;
            }
            for (const auto type : source["classes"]) {
                const auto name = type["className"].as_string();
                if (type["script"].as_bool() && (!compiled || context.scripting()->classes().find(name))) {
                    classes.emplace_back(name);
                }
            }
        }
        std::ranges::sort(classes);
        classes.erase(std::unique(classes.begin(), classes.end()), classes.end());
        if (!file.is_null() && classes.empty() && problem.empty()) {
            problem = std::format("'{}' has no attachable scripts.", path);
        }
    }

    bool script_attachment::current(editor_context &context) const {
        if (!context.has_scene() || !context.can_run_scripts() || context.scene_generation() != moment.generation ||
          context.play().is_editing() != editing || targets.empty()) {
            return false;
        }
        if (!shortcut) {
            return true;
        }
        const auto *draft = context.editing_prefab();
        return editing && context.moment() == moment && context.viewed_prefab() == draft &&
          (draft ? draft->writable && !draft->fromModel && draft->address() == document : document.token == 0) &&
          std::ranges::equal(selection, context.selection().guids());
    }

    std::string script_attachment::duplicate(editor_context &context, std::string_view name) const {
        const u64 hash = scripting::script_name_hash(name);
        if (current(context) && std::ranges::all_of(targets, [&](const auto &target) {
            return access::has_script(context, ecs::entity::from_u64(target.entity), hash);
        })) {
            return access::duplicate_script_message(
              context.scene(), ecs::entity::from_u64(targets.front().entity), name
            );
        }
        return {};
    }

    bool script_attachment::attach(editor_context &context, const std::string &name, bool recheck) {
        if (!current(context)) {
            problem = shortcut ? "The selection or document changed. Choose the script again." :
              "The scene or Play mode changed. Select the objects again.";
            return false;
        }
        if (shortcut) {
            auto *scripts = context.scripts();
            const auto *database = context.asset_database();
            if (context.script_compile_pending()) {
                problem = "The scripts are being compiled. Try again when the build finishes.";
                return false;
            }
            if (recheck && scripts) {
                const auto latest = scripts->attachment_inputs();
                if (const auto *failed = scripts->attachment_failure()) {
                    failure = *failed;
                    return false;
                }
                failure.reset();
                if (inputs != latest) {
                    problem = "The scripts changed. Choose the script again.";
                    return false;
                }
            }
            if (!file.is_null() && (!database || database->asset_path_of(file) != path)) {
                problem = "The script file moved or disappeared. Drag it again.";
                return false;
            }
        }
        if (recheck) {
            const auto listed = ui::support::run_command(context, "script.list", core::json::document::object());
            if (!listed.has_value()) {
                problem = listed.get_error().message();
                return false;
            }
            const auto now = listed->root();
            const auto prior = listing.root();
            if (now["project"] != prior["project"] || !std::ranges::binary_search(ui::listed_classes(now), name) ||
              ui::declarations(now, name) != ui::declarations(prior, name)) {
                problem = "The script changed. Choose it again.";
                return false;
            }
        }
        const u64 hash = scripting::script_name_hash(name);
        std::vector<command_request> steps = {};
        for (const auto &target : targets) {
            const auto entity = context.scene().resolve_guid(target.guid);
            if (!entity.has_value() || entity->to_u64() != target.entity) {
                problem = ui::ENTITY_GONE;
                return false;
            }
            if (context.scene().name_of(*entity).view() != target.name) {
                problem = "An object was renamed. Select the objects again.";
                return false;
            }
            if (!access::has_script(context, *entity, hash)) {
                steps.push_back({"script.attach", core::json::object({
                  {"entity", target.guid.to_string()}, {"className", name},
                })});
            }
        }
        if (steps.empty()) {
            problem = access::duplicate_script_message(
              context.scene(), ecs::entity::from_u64(targets.front().entity), name
            );
            return false;
        }
        auto *scripts = context.scripts();
        if (!shortcut && scripts) {
            (void) scripts->attachment_inputs();
        }
        const bool loaded = context.scripting()->classes().find(name) != nullptr;
        const bool compiled = scripts && scripts->is_loaded();
        // Only a class inferred from an old assembly needs another build. A declaration in the
        // sources stands on its own, even when the same name is still in the loaded assembly.
        if (loaded && !compiled && !support::declares_script(context, name)) {
            problem = "Compile the changed scripts before attaching this class.";
            return false;
        }
        if (shortcut && compiled && !loaded) {
            problem = "The current build does not contain this script.";
            return false;
        }
        if (targets.size() == 1) {
            return ui::support::succeeded(
              ui::support::run_status(context, "script.attach", std::move(steps.front().args)), problem
            );
        }
        if (!ui::entity_menu::edit_selection(context, std::format("Attach {}", name), steps)) {
            problem = "The script could not be attached. See the Console for details.";
            return false;
        }
        if (steps.size() != targets.size()) {
            CONJURE_LOG_INFO(
              LOG_EDITOR, "Attached {} to {}. {} already had it.",
              name, steps.size(), targets.size() - steps.size()
            );
        }
        return true;
    }
}

namespace conjure::editor::ui {
#endif

    bool editor_workspace::draw_attach_script_dialog(editor_context &context, kit::modal_dialog &dialog) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        auto &choice = *mAttachment;
        if (choice.shortcut && !choice.current(context)) {
            show_message("The selection or document changed. Choose the script again.");
            mAttachment.reset();
            return true;
        }
        prompt question("Attach Script");
        const bool hasClasses = !choice.classes.empty();
        std::string unavailable = {};
        if (hasClasses) {
            mScriptChoice = std::min(mScriptChoice, choice.classes.size() - 1);
            std::vector<prompt_option> scripts = {};
            for (const std::string_view label : display::prompt_choices(choice.classes, '.')) {
                auto detail = choice.duplicate(context, choice.classes[scripts.size()]);
                scripts.push_back({.text = std::string(label), .enabled = detail.empty(), .detail = std::move(detail)});
            }
            if (dialog.appearing() && !scripts[mScriptChoice].enabled) {
                const auto first = std::ranges::find(scripts, true, &prompt_option::enabled);
                if (first != scripts.end()) {
                    mScriptChoice = static_cast<usize>(first - scripts.begin());
                }
            }
            unavailable = scripts[mScriptChoice].detail;
            if (choice.targets.size() > 1) {
                question.add_label_line("Objects", std::to_string(choice.targets.size()));
            } else {
                question.add_label_line("Entity", mDialogEntityName.empty() ? display::short_guid(mDialogEntity) :
                  mDialogEntityName);
            }
            question.add_dropdown(
              "Script", std::move(scripts), mScriptChoice, [&](usize chosen) {
                  mScriptChoice = chosen;
                  mDialogProblem.clear();
              }
            );
        } else if (mDialogProblem.empty()) {
            question.add_text_line(
              "No script found. A script is a class that derives from ScriptBehaviour: Assets > Create > Script "
              "makes one. If its base class comes from a library, compile the scripts first."
            );
        }
        question.add_problem(unavailable.empty() ? mDialogProblem : unavailable);
        question.add_button("Attach", button_look::PRIMARY, [&] {
            if (choice.attach(context, choice.classes[mScriptChoice], true)) {
                return true;
            }
            if (choice.failure) {
                take_compile_answer(context, *choice.failure);
                return true;
            }
            if (choice.shortcut) {
                show_message(choice.problem);
                return true;
            }
            mDialogProblem = choice.problem;
            return false;
        }, hasClasses && unavailable.empty());
        question.add_button("Cancel");
        const bool closed = question.draw(dialog);
        if (closed) {
            mAttachment.reset();
        }
        return closed;
#else
        CONJURE_UNUSED(context);
        CONJURE_UNUSED(dialog);
        return false;
#endif
    }

    bool editor_workspace::draw_create_prefab_dialog(editor_context &context, kit::modal_dialog &dialog) {
        // While the request waits for its prefab to load, Create waits too; Cancel only closes the dialog (the request
        // still completes, and its success is an ordinary undoable edit).
        const bool waiting = mPrefabRequest != nullptr && mPrefabRequest->waiting();
        bool create = false;
        prompt question("Create Prefab");
        question.add_widgets([&] {
            const bool valid = mLocation->named(
              context, dialog, open_assets_folder(context), support::new_item::PREFAB, mDialogField, mDialogProblem,
              waiting
            );
            question.set_button_enabled("Create", valid && !waiting);
        });
        question.add_button("Create", button_look::PRIMARY, [&] {
            create = true;
            return false;
        });
        question.add_button("Cancel");
        if (question.draw(dialog)) {
            return true;
        }
        if (!create) {
            return false;
        }
        const auto path = mLocation->child(core::str::trim(mDialogField, " "));
        if (!entity_exists(context, mDialogEntity)) {
            mDialogProblem = ENTITY_GONE;
            return false;
        }
        if (mPrefabRequest == nullptr) {
            mPrefabRequest = std::make_unique<support::tracked_command>();
        }
        mDialogProblem.clear();
        // The twin of the protocol's prefab.create {entity, path}, never wrapped in editor.batch, which would finish it
        // with a blocking load: the tracker keeps the main thread free while the new prefab loads.
        const core::result<void> started = mPrefabRequest->start(
          context,
          "prefab.create",
          core::json::object({{"entity", mDialogEntity}, {"path", path}})
        );
        if (!started.has_value()) {
            mDialogProblem = started.get_error().message();
            return false;
        }
        // An answer that came at once (a refusal, a prefab that was loaded already) is taken now, so a refusal shows
        // in this frame and a success closes the dialog; otherwise poll_script_requests() takes it when it comes.
        const std::optional<protocol_response> answer = mPrefabRequest->take();
        if (answer.has_value()) {
            take_prefab_answer(*answer);
        }
        return false;
    }
}
