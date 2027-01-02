#include "conjure/editor/ui/editor_workspace.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/project_rename.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/script_build.h"
#include "editor/ui/display_text.h"
#include "editor/ui/folder_picker.h"
#include "editor/ui/new_project_form.h"
#include "editor/ui/panels/asset_drop.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/path_text.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/project_flow.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/ui/panels/console_panel.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/preferences_panel.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <system_error>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The menus and dialogs of editor_workspace (docs/design/04_editor.md 3.14, code sweep F105): the main menu bar, the
// global shortcuts, Save scene as, the unsaved-changes prompt and the dialogs the menus open. Every action is a
// command sent from the UI client; the dialogs check what was typed first, so a typo gets a sentence, not an error.
//
// The menu bar, its menus and the dialogs are the widget kit's (docs/design/04b_editor_widget_kit.md 3.16.5, 3.16.11):
// kit::menu_bar, kit::menu, kit::menu_item and kit::modal_dialog draw them, so ImGui draws nothing of its own here. A
// menu or item keeps its original key when its label changes, preserving the old BeginMenu and MenuItem ids
// for automation. A disabled item never presses, even by id. Edit and Entity use Title Case on the revised actions.
// A menu whose items are all disabled shows its title disabled (3.16.12). The global shortcuts are kit::shortcut's,
// on ImGui's global route. The file includes
// no ImGui (the kit-only rule, 3.16.7). The Assets menu's script items, the Entity menu's Attach script and Create
// prefab, their dialogs and the answers they wait for are editor_workspace_script_menus.cpp's.

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME = "assets://";

        // Where the file a person typed (full, or relative to assets) lies in the assets, relative to them. Nothing for
        // a file outside of them or one that isn't there.
        [[nodiscard]] std::optional<std::filesystem::path> file_in_assets(
          editor_context &context, std::string_view typed
        ) {
            if (typed.starts_with(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME)) {
                typed.remove_prefix(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME.size());
            }
            if (context.project() == nullptr || typed.empty() || typed.find("://") != std::string_view::npos) {
                return std::nullopt;
            }
            std::error_code error = {};
            const auto assets = core::canonical_path(context.project()->assets_directory(), error);
            if (error) {
                return std::nullopt;
            }
            const auto file = core::canonical_path(assets / support::path_from_utf8(typed), error);
            if (error || !std::filesystem::is_regular_file(core::native_path(file), error)) {
                return std::nullopt;
            }
            const auto inside = file.lexically_relative(assets);
            if (inside.empty() || inside.is_absolute() || *inside.begin() == "..") {
                return std::nullopt;
            }
            return inside;
        }

        // The kit keys of the dialogs' fields and of Open scene's list; a field's ImGui id is kit::field_id(key).
        constexpr std::string_view FOLDER_FIELD = "folder";
        constexpr std::string_view FILE_FIELD = "file";

        /// <summary>
        /// A dialog's popup key, hashed in the workspace's id stack as an ImGui label is, and its title.
        /// </summary>
        struct dialog_text {
            std::string_view key = {};
            std::string_view title = {};
        };

        constexpr dialog_text SAVE_AS_DIALOG = {.key = "save_scene_as", .title = "Save Scene As"};

        // By dialog_kind: NONE, OPEN_PROJECT, NEW_PROJECT, OPEN_SCENE, IMPORT_ASSET, CREATE_FOLDER, CREATE_MATERIAL,
        // CREATE_UI, IMPORT_MUSIC, IMPORT_SOUND, NEW_SCRIPT, SCRIPT_ERRORS, ATTACH_SCRIPT, WHICH_SCRIPT, COPY_SCRIPT,
        // CREATE_PREFAB, UNSAVED_CHANGES, STOP_EXPORT, IMPORT_SETTINGS, ABOUT, MESSAGE
        // (draw_dialogs asserts the count).
        constexpr std::array<dialog_text, 21> DIALOGS = {{
            {},
            {.key = "open_project", .title = "Open Project"},
            {.key = "new_project", .title = "New Project"},
            {.key = "open_scene", .title = "Open Scene"},
            {.key = "import_asset", .title = "Import Asset"},
            {.key = "new_folder", .title = "New Folder"},
            {.key = "new_material", .title = "New Material"},
            {.key = "new_ui", .title = "New UI"},
            {.key = "new_music", .title = "New Music"},
            {.key = "new_sound", .title = "New Sound"},
            {.key = "new_script", .title = "New Script"},
            {.key = "script_errors", .title = "Script Errors"},
            {.key = "attach_script", .title = "Attach Script"},
            {.key = "which_script", .title = "Locate Script"},
            {.key = "copy_script", .title = "Copy Script"},
            {.key = "create_prefab", .title = "Create Prefab"},
            {.key = "unsaved_changes", .title = "Unsaved Changes"},
            {.key = "stop_export", .title = "Cancel Export"},
            {.key = "import_settings", .title = "Unsaved Settings"},
            {.key = "about", .title = "About Conjure"},
            {.key = "message", .title = "Conjure"},
        }};

        [[nodiscard]] project_settings_panel *workspace_lists(editor_workspace &workspace) noexcept {
            return dynamic_cast<project_settings_panel *>(workspace.find_panel("project_settings"));
        }

        [[nodiscard]] asset_properties_panel *workspace_properties(editor_workspace &workspace) noexcept {
            return dynamic_cast<asset_properties_panel *>(workspace.find_panel(asset_properties_panel::REGISTRY_NAME));
        }

        /// <summary>
        /// The fixed-argument menu items: one table so the menus, the shortcuts and menu_requests() cannot disagree.
        /// </summary>
        struct menu_command {
            const char *command = "";
            const char *argsJson = "{}";
        };

        // New scene, Show Start Screen and Quit run once the unsaved-changes prompt has been answered (guard_action,
        // perform), so they carry discard: the user chose Discard there, or saved, and the commands refuse a dirty
        // scene without it.
        constexpr menu_command NEW_SCENE_ITEM = {"scene.new", R"({"name":"Untitled","discard":true})"};
        constexpr menu_command SAVE_SCENE_ITEM = {"scene.save", "{}"};
        constexpr std::string_view CHANGES_STAY = "Your changes are still open in the editor.";
        constexpr menu_command SAVE_PROJECT_ITEM = {"project.save", "{}"};
        constexpr menu_command LIST_SCENES_ITEM = {"project.list_scenes", "{}"};
        constexpr menu_command CLOSE_PROJECT_ITEM = {"project.close", R"({"discard":true})"};
        constexpr menu_command QUIT_ITEM = {"editor.quit", R"({"discard":true})"};
        constexpr menu_command UNDO_ITEM = {"history.undo", "{}"};
        constexpr menu_command REDO_ITEM = {"history.redo", "{}"};
        // The root request exposed by menu_requests(). Both menus send it through entity_menu::create
        // so they can select the guid in the reply.
        constexpr menu_command CREATE_ENTITY_ITEM = {"entity.create", R"({"name":"Entity"})"};
        constexpr menu_command FOCUS_ITEM = {"view.focus", "{}"};
        constexpr menu_command PLAY_ITEM = {"play.start", "{}"};
        constexpr menu_command PAUSE_ITEM = {"play.pause", "{}"};
        constexpr menu_command RESUME_ITEM = {"play.resume", "{}"};
        constexpr menu_command STEP_ITEM = {"play.step", "{}"};        // one fixed update, as the toolbar's Step (after
                                                                        // PAUSE_ITEM while playing)
        constexpr menu_command STOP_ITEM = {"play.stop", "{}"};

        constexpr std::array<menu_command, 15> MENU_ITEMS = {
            NEW_SCENE_ITEM, SAVE_SCENE_ITEM, SAVE_PROJECT_ITEM, LIST_SCENES_ITEM, CLOSE_PROJECT_ITEM, QUIT_ITEM,
            UNDO_ITEM, REDO_ITEM, CREATE_ENTITY_ITEM, FOCUS_ITEM, PLAY_ITEM, PAUSE_ITEM, RESUME_ITEM, STEP_ITEM,
            STOP_ITEM,
        };

        /// <summary>
        /// What Play does in a play state, one rule for the Play menu's Play and for F5 and the toolbar's Play toggle,
        /// which also pause while playing (04b 3.16.12): it starts the scene while editing and resumes a paused game.
        /// nullptr while playing, and while editing without a scene or in Safe Mode.
        /// </summary>
        [[nodiscard]] const menu_command *play_action(const editor_context &context) noexcept {
            const play_state state = context.play().state();
            if (state == play_state::PAUSED) {
                return &RESUME_ITEM;
            }
            if (state == play_state::EDITING && context.has_scene() && !context.safe_mode()) {
                return &PLAY_ITEM;
            }
            return nullptr;
        }

        [[nodiscard]] core::json::document menu_args(const menu_command &item) {
            core::result<core::json::document> parsed = core::json::document::parse(item.argsJson);
            // The table holds literals; a typo there is a programmer error caught by the menu test.
            return parsed.has_value() ? std::move(parsed).value() : core::json::document::object();
        }

        void fire_menu_item(editor_context &context, const menu_command &item) {
            if (item.command == PLAY_ITEM.command) {
                support::start_play(context);
                return;
            }
            support::fire_command(context, item.command, menu_args(item));
        }

        [[nodiscard]] core::result<void> run_menu_item(editor_context &context, const menu_command &item) {
            return support::run_status(context, item.command, menu_args(item));
        }

        /// <summary>
        /// A scene cannot be replaced while a local drag is still active.
        /// </summary>
        [[nodiscard]] core::result<void> grouped_change_open() {
            return core::make_error(
              core::error_code::INVALID_STATE,
              "Finish the drag before changing scenes."
            );
        }

        /// <summary>
        /// scene.open, after the unsaved-changes prompt (guard_action): the user saved or chose Discard. A scene that
        /// uses files whose import the start put off opens once they are imported. The dialog that asked for it is gone
        /// by then: when it does not open, a message says why. A client's requests go first, and what they leave
        /// unsaved in the open scene is not what the person decided about: 'askAgain' gets the path then.
        /// </summary>
        [[nodiscard]] core::result<void> open_scene_once_imported(
          editor_context &context,
          const std::string &path,
          const std::shared_ptr<std::string> &askAgain
        ) {
            const auto open = [&context, path]() {
                return support::run_status(
                  context,
                  "scene.open",
                  core::json::object({{"path", path}, {"discard", true}})
                );
            };
            const assets::asset_database *database = context.asset_database();
            const std::optional<assets::asset_id> scene = database != nullptr ?
              database->find_by_path(editor_context::normalise_scene_path(path)) :
              std::nullopt;
            background_imports &imports = context.imports();
            if (!scene.has_value() || !imports.needs_imports(*scene)) {
                return open();
            }
            const auto open_late = [&context, open, path, askAgain, asked = context.moment(),
                                     edits = context.scene_edits()]() {
                if (context.scene_dirty() && (context.moment() != asked || context.scene_edits() != edits)) {
                    *askAgain = path;
                    return;
                }
                const core::result<void> opened = context.is_dragging() ?
                  grouped_change_open() : open();
                if (!opened.has_value()) {
                    context.imports().refuse_action(opened.get_error().message());
                }
            };
            (void) imports.wait_for("Importing assets before opening the scene", *scene, open_late);
            return core::result<void>::success();
        }

        /// <summary>
        /// Destroys every selected entity in one undoable step (entity.destroy_many from the UI client).
        /// </summary>
        void destroy_selection(editor_context &context) {
            core::json::document guids = core::json::document::array();
            for (const core::uuid &guid : context.selection().guids()) {
                guids.push_back(guid.to_string());
            }
            support::fire_command(context, "entity.destroy_many", core::json::object({{"entities", guids}}));
        }

        [[nodiscard]] bool project_switch_busy(editor_context &context) {
            return context.host() != nullptr && context.host()->has_pending_project_open();
        }

        [[nodiscard]] u16 protocol_port(editor_context &context) {
            const protocol_server *server = context.server();
            return server != nullptr ? server->bound_port() : u16{0};
        }

        /// <summary>
        /// True when any of a menu's items is enabled: a menu shows its title disabled when every item in it is, so
        /// a title never opens onto disabled rows alone (3.16.12; the Play menu on the start screen).
        /// </summary>
        [[nodiscard]] bool any_enabled(std::initializer_list<bool> items) noexcept {
            return std::any_of(items.begin(), items.end(), [](bool enabled) {
                return enabled;
            });
        }

        /// <summary>
        /// A recent project's row of File > Recent projects: its name, and its folder as the row's detail (muted, in
        /// the shortcut column: never a faint hint, since it tells two projects apart) shown so its end stays
        /// (display::elide_path). The two share what the menu's greatest width (kit::MENU_MAX_WIDTH) leaves inside
        /// its padding, the row's and the shortcut's gap; the folder keeps at least half of it, so the menu never
        /// grows past that width for a long path (the name gives way first, in an ellipsis). True in the frame it is
        /// pressed.
        /// </summary>
        [[nodiscard]] bool recent_project_item(std::string_view name, std::string_view folder) {
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const kit::text_metrics &metrics = kit.metrics();
            const f32 shared = kit::popup_px(kit::MENU_MAX_WIDTH, tokens) -
              kit::popup_px(kit::POPUP_PADDING, tokens) * 2.0f - tokens.px(kit::metric::PAD_CONTROL) * 2.0f -
              kit::popup_px(kit::MENU_SHORTCUT_GAP, tokens);
            const f32 nameWidth = metrics.measure(kit::type_role::CONTROL, name).x;
            const f32 room = std::max(shared - nameWidth, shared * 0.5f);
            const std::string shown = display::elide_path(folder, room, kit::type_role::CONTROL, metrics);
            return kit::menu_item("project", {.label = name, .detail = shown});
        }

        /// <summary>
        /// A menu item keyed by its label (the id ImGui's MenuItem gives the label), with a shortcut hint and the
        /// state that enables it. True in the frame it is pressed; never while disabled.
        /// </summary>
        [[nodiscard]] bool item(std::string_view label, std::string_view shortcut = {}, bool enabled = true) {
            return kit::menu_item(label, {.label = label, .shortcut = shortcut, .enabled = enabled});
        }

        /// <summary>
        /// The files a path field's picker offers: their name there and their extensions, a space apart; none: any.
        /// </summary>
        struct file_type {
            std::string_view name = {};
            std::string_view extensions = {};
        };

        // What the audio importer reads (audio::CLIP_EXTENSIONS), said again here since a build can leave the audio
        // module out.
        constexpr file_type AUDIO_FILES = {.name = "Audio", .extensions = "wav ogg mp3 flac"};

        [[nodiscard]] bool is_audio_file(std::string_view path) noexcept {
            constexpr std::array<std::string_view, 4> ENDINGS = {".wav", ".ogg", ".mp3", ".flac"};
            return std::any_of(ENDINGS.begin(), ENDINGS.end(), [path](std::string_view ending) {
                return path.size() > ending.size() &&
                  core::str::iequals(path.substr(path.size() - ending.size()), ending);
            });
        }

        /// <summary>
        /// A dialog's field for a file or folder anywhere on the computer: a field with a "..." button after it,
        /// which chooses one with the system's dialog (kit::path_field). A path chosen there only fills the field.
        /// </summary>
        void system_path_field(
          kit::modal_dialog &dialog,
          std::string_view key,
          std::string_view label,
          std::string &value,
          std::string_view hint,
          kit::path_kind kind,
          bool takeFocus = false,
          const file_type &files = {}
        ) {
            dialog.form_row(label);
            const kit::path_field_props props = {
              .kind = kind,
              .filterName = files.name,
              .extensions = files.extensions,
              .placeholder = hint,
              .height = kit::field_height::REGULAR,
              .takeFocus = takeFocus,
            };
            (void) kit::path_field(key, value, props);
        }

        /// <summary>
        /// The props of a workspace dialog: its title, and at least DIALOG_WIDTH wide (Script errors grows with its
        /// list's widest line from there, and New Project is as wide as the start screen's form with its margins).
        /// </summary>
        [[nodiscard]] kit::dialog_props dialog_props_of(const dialog_text &text) noexcept {
            f32 width = 420.0f;
            if (text.key == "script_errors") {
                width = 520.0f;
            } else if (text.key == "new_project") {
                width = 544.0f;
            }
            return {.minWidth = width, .prompt = true};
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menu requests, saving

    std::vector<menu_request> editor_workspace::menu_requests() {
        std::vector<menu_request> requests = {};
        requests.reserve(MENU_ITEMS.size());
        for (const menu_command &item : MENU_ITEMS) {
            menu_request request = {};
            request.command = item.command;
            request.args = menu_args(item);
            requests.push_back(std::move(request));
        }
        return requests;
    }

    void editor_workspace::request_save_scene(editor_context &context) {
        if (!context.has_scene() || !context.play().is_editing()) {
            return;
        }
        if (context.scene_path().empty()) {
            request_save_scene_as(context);
            return;
        }
        if (const auto saved = run_menu_item(context, SAVE_SCENE_ITEM); !saved.has_value()) {
            show_message(support::scene_save_problem(context.scene_path(), saved.get_error(), CHANGES_STAY));
        }
    }

    void editor_workspace::request_save_scene_as(editor_context &context) {
        // A second request while the dialog is up (Ctrl+S in the dialog) must not reset what the user typed.
        if (!context.has_scene() || !context.play().is_editing() || mSaveAsPending) {
            return;
        }
        const std::string_view name = context.scene().name();
        if (!context.scene_path().empty()) {
            open_save_as(context, context.scene_path(), false);
        } else {
            const bool plain = name.find('/') == std::string_view::npos;
            open_save_as(context, std::format("scenes/{}", name.empty() ? "untitled" : name), plain);
        }
    }

    void editor_workspace::open_save_as(editor_context &context, std::string path, bool allowMissing) {
        mSaveAsPath = std::move(path);
        std::string_view relative = mSaveAsPath;
        if (relative.starts_with(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME)) {
            relative.remove_prefix(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME.size());
        }
        if (core::str::iends_with(relative, ".scene.json")) {
            relative.remove_suffix(std::string_view(".scene.json").size());
        }
        const usize slash = relative.rfind('/');
        mSaveName = slash == std::string_view::npos ? relative : relative.substr(slash + 1);
        const auto folder = slash == std::string_view::npos ? std::string_view() : relative.substr(0, slash);
        mSaveLocation->reset(context, folder, allowMissing);
        mSaveAsError.clear();
        mSaveAsPending = true;
        mSaveAsOpenRequested = true;
    }

    bool editor_workspace::save_scene_as(editor_context &context, std::string_view path) {
        const core::result<core::json::document> saved = support::run_command(
          context,
          "scene.save_as",
          core::json::object({{"path", path}})
        );
        if (!saved.has_value()) {
            mSaveAsError = support::scene_save_problem(path, saved.get_error());
            return false;
        }
        mSaveAsError.clear();
        mSaveAsPending = false;
        mSaveAsOpenRequested = false;
        // The unsaved-changes prompt sent the user here first: what it held follows the save.
        if (mPending.has_value()) {
            pending_action action = *std::exchange(mPending, std::nullopt);
            action.sceneSettled = true;
            const core::result<void> done = guard_action(context, std::move(action));
            if (!done.has_value()) {
                show_message(done.get_error().message());
            }
        }
        return true;
    }

    bool editor_workspace::save_recovered_as(editor_context &context) {
        if (context.moment().generation != mRecoveryScene) {
            return false;   // another scene was opened in this very frame, and draw_recovery() closes the prompt
        }
        if (!mRecovery->keep) {
            // It is the open scene.
            if (!save_scene_as(context, mSaveAsPath)) {
                return false;
            }
        } else {
            std::string path = editor_context::normalise_scene_path(mSaveAsPath);
            if (!support::succeeded(scene_autosave::get(context)->save_copy(context, path), mSaveAsError)) {
                return false;
            }
            mSaveAsPending = false;
        }
        mRecovery.reset();
        mRecoverySaving = false;
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Switching projects and scenes

    core::result<void> editor_workspace::request_open_project(editor_context &context, std::string_view folder) {
        core::result<std::filesystem::path> resolved = project_flow::resolve_project_folder(folder);
        if (!resolved.has_value()) {
            return resolved.get_error();
        }
        if (!context.play().is_editing()) {
            return core::make_error(core::error_code::INVALID_STATE, "Stop playing before you open another project.");
        }
        CONJURE_TRY_ASSIGN(const auto rename, project_rename::inspect(resolved.value()));
        if (rename) {
            return context.offer_project_rename(rename);
        }
        // A project nobody answered for is asked about first (D27), where the window can ask: Trust and open then
        // goes through the unsaved-changes prompt (answer_trust_prompt), so each question is asked once.
        const project_trust *trust = context.trust();
        if (context.trust_prompt_enabled() && trust != nullptr && !trust->is_trusted(resolved.value()) &&
            context.raise_trust_prompt(resolved.value())) {
            return core::result<void>::success();
        }
        pending_action action(pending_kind::OPEN_PROJECT);
        action.path = support::utf8_from_path(resolved.value());
        return guard_action(context, std::move(action));
    }

    core::result<void> editor_workspace::request_create_project(
      editor_context &context,
      std::string_view parentFolder,
      std::string_view name
    ) {
        core::result<std::filesystem::path> resolved = project_flow::resolve_new_project(parentFolder, name);
        if (!resolved.has_value()) {
            return resolved.get_error();
        }
        if (!context.play().is_editing()) {
            return core::make_error(core::error_code::INVALID_STATE, "Stop playing before you make another project.");
        }
        pending_action action(pending_kind::CREATE_PROJECT);
        action.projectTemplate = mNewProject->template_id();
        action.starterItems = mNewProject->starter_items();
        action.path = support::utf8_from_path(resolved.value());
        action.name = std::string(core::str::trim(name));
        return guard_action(context, std::move(action));
    }

    core::result<void> editor_workspace::request_open_scene(editor_context &context, std::string_view path) {
        const std::string_view trimmed = core::str::trim(path);
        if (trimmed.empty()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "Choose a scene to open.");
        }
        if (!context.play().is_editing()) {
            return core::make_error(core::error_code::INVALID_STATE, "Stop playing before you open another scene.");
        }
        pending_action action(pending_kind::OPEN_SCENE);
        action.path = std::string(trimmed);
        return guard_action(context, std::move(action));
    }

    void editor_workspace::take_asset_scene_request(editor_context &context) {
        editor_panel *found = find_panel(asset_browser_panel::REGISTRY_NAME);
        asset_browser_panel *assets = dynamic_cast<asset_browser_panel *>(found);
        if (assets == nullptr) {
            return;
        }
        const std::optional<std::string> scene = assets->take_open_scene_request();
        if (!scene.has_value()) {
            return;
        }
        const core::result<void> opened = request_open_scene(context, *scene);
        if (!opened.has_value()) {
            show_message(opened.get_error().message());
        }
    }

    void editor_workspace::take_asset_properties_request() {
        // Keep the model in its tab. Its materials open in the ordinary Properties panel.
        if (auto *properties = workspace_properties(*this)) {
            const auto part = properties->take_material_request();
            if (!part.is_null() && bring_forward(asset_properties_panel::REGISTRY_NAME)) {
                properties->show(part, true);
                return;
            }
        }
        auto *assets = dynamic_cast<asset_browser_panel *>(find_panel(asset_browser_panel::REGISTRY_NAME));
        if (assets == nullptr) {
            return;
        }
        const auto request = assets->take_properties_request();
        if (!request.has_value()) {
            return;
        }
        const auto id = core::uuid::parse(request->uuid);
        if (id && (request->picture || request->sound || request->model)) {
            using panel = asset_properties_panel;
            const auto prefix = request->model ? panel::MODEL_PREFIX :
              request->sound ? panel::SOUND_PREFIX : panel::PICTURE_PREFIX;
            const auto name = std::format("{}{}", prefix, request->uuid);
            if (find_panel(name) == nullptr) {
                // The ordinary Properties panel owns pending edits, even when closed. File tabs have
                // no registry descriptor so neither Window nor the next session reopens a file.
                auto *properties = workspace_properties(*this);
                if (properties == nullptr) {
                    if (!open_panel(asset_properties_panel::REGISTRY_NAME)) {
                        return;
                    }
                    properties = workspace_properties(*this);
                    if (properties == nullptr) {
                        return;
                    }
                    properties->set_open(false);
                }
                const auto kind = request->model ? panel::preview_kind::MODEL :
                  request->sound ? panel::preview_kind::SOUND : panel::preview_kind::PICTURE;
                auto tab = std::make_unique<panel>(*properties, *id, kind);
                tab->set_registry_name(name);
                tab->mSharedPicker = mAssetPicker.get();
                mInstances.push_back({name, std::move(tab)});
            }
            (void) show_panel(name);
            return;
        }
        if (!id || (request->open && !bring_forward(asset_properties_panel::REGISTRY_NAME))) {
            return;
        }
        if (auto *panel = workspace_properties(*this); panel != nullptr) {
            panel->show(*id, request->open);
        }
    }

    void editor_workspace::drop_files(std::span<const std::string> paths) {
        mDroppedFiles.insert(mDroppedFiles.end(), paths.begin(), paths.end());
    }

    bool editor_workspace::offer_dropped_files(std::span<const std::string> paths) {
        editor_panel *found = find_panel(asset_browser_panel::REGISTRY_NAME);
        asset_browser_panel *assets = dynamic_cast<asset_browser_panel *>(found);
        if (assets == nullptr) {
            return false;
        }
        assets->offer_drop(paths);
        return true;
    }

    bool editor_workspace::withdraw_dropped_files() {
        editor_panel *found = find_panel(asset_browser_panel::REGISTRY_NAME);
        asset_browser_panel *assets = dynamic_cast<asset_browser_panel *>(found);
        return assets != nullptr && assets->withdraw_drop();
    }

    bool editor_workspace::offer_drop_if_placed() {
        if (mDroppedFiles.empty()) {
            mDropWaitFrames = 0;
            return false;
        }
        // Wayland reports no pointer position with a drop, only with the next motion: the drop waits a few draws
        // for it, so the panel under the pointer decides, and is let go after them.
        if (!kit::mouse_position().has_value()) {
            if (mDropWaitFrames < DROP_POSITION_WAIT_FRAMES) {
                ++mDropWaitFrames;
                return false;
            }
            mDroppedFiles.clear();
            mDropWaitFrames = 0;
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", DROP_NOT_TAKEN_LINE);
            return false;
        }
        const bool offered = offer_dropped_files(mDroppedFiles);
        mDroppedFiles.clear();
        mDropWaitFrames = 0;
        if (!offered) {
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", DROP_NOT_TAKEN_LINE);
        }
        return offered;
    }

    bool editor_workspace::assets_importing() noexcept {
        editor_panel *found = find_panel(asset_browser_panel::REGISTRY_NAME);
        const asset_browser_panel *assets = dynamic_cast<const asset_browser_panel *>(found);
        return assets != nullptr && assets->importing();
    }

    std::string editor_workspace::open_assets_folder(editor_context &context) {
        const asset_browser_panel *assets =
          dynamic_cast<const asset_browser_panel *>(find_panel(asset_browser_panel::REGISTRY_NAME));
        return assets != nullptr ? assets->import_folder(context) : std::string();
    }

    void editor_workspace::request_new_scene(editor_context &context) {
        if (!context.has_project() || !context.play().is_editing()) {
            return;
        }
        const core::result<void> done = guard_action(context, pending_action(pending_kind::NEW_SCENE));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
    }

    void editor_workspace::request_start_screen(editor_context &context) {
        if (!context.has_project() || !context.play().is_editing()) {
            return;
        }
        const core::result<void> done = guard_action(context, pending_action(pending_kind::CLOSE_PROJECT));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
    }

    void editor_workspace::request_quit(editor_context &context) {
        const core::result<void> done = guard_action(context, pending_action(pending_kind::QUIT));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
    }

    bool editor_workspace::request_close(editor_context &context) {
        if (context.viewed_prefab()) {
            if (!mAfterPrefab) {
                request_quit(context);
            }
            return true;
        }
        if (mPending.has_value() || mSaveAsPending) {
            // A question is up already: the user answers it first.
            return true;
        }
        const bool isUnsaved = context.has_scene() && context.scene_dirty();
        if (!isUnsaved && context.export_cancel_flag() == nullptr) {
            auto *properties = workspace_properties(*this);
            if ((properties == nullptr || properties->close_question(context).empty()) &&
                context.pending_list_question().empty()) {
                return false;
            }
        }
        request_quit(context);
        return true;
    }

    core::result<void> editor_workspace::resolve_unsaved_prompt(editor_context &context, unsaved_choice choice) {
        if (!unsaved_prompt_pending()) {
            return core::make_error(core::error_code::INVALID_STATE, "no unsaved-changes prompt is waiting");
        }
        if (choice == unsaved_choice::CANCEL) {
            mPending.reset();
            if (mDialog == dialog_kind::UNSAVED_CHANGES) {
                mDialog = dialog_kind::NONE;
            }
            return core::result<void>::success();
        }
        const bool needsSave = choice == unsaved_choice::SAVE && context.has_scene() && context.scene_dirty();
        if (needsSave && !context.play().is_editing()) {
            // Saving is an editing-state command (D21): the scene to keep is the edited one, which play.stop
            // restores with the values pinned during play applied to it (D16), as editor.quit {saveChanges} does.
            const core::result<void> stopped = run_menu_item(context, STOP_ITEM);
            if (!stopped.has_value()) {
                mDialogProblem = stopped.get_error().message();
                return stopped;
            }
        }
        if (needsSave && context.scene_path().empty()) {
            // A scene without a file is saved through Save scene as; save_scene_as() carries out the action after it.
            request_save_scene_as(context);
            if (!mSaveAsPending) {
                // No dialog will carry the action: the prompt stays up rather than hold it with nothing to answer.
                mDialogProblem = "The Save Scene As dialog cannot open now. Choose Don't Save or Cancel.";
                return core::make_error(core::error_code::INVALID_STATE, "{}", mDialogProblem);
            }
            if (mDialog == dialog_kind::UNSAVED_CHANGES) {
                mDialog = dialog_kind::NONE;
            }
            return core::result<void>::success();
        }
        if (needsSave) {
            const core::result<void> saved = run_menu_item(context, SAVE_SCENE_ITEM);
            if (!saved.has_value()) {
                // The prompt stays up with the reason: nothing was lost and nothing was switched.
                mDialogProblem = support::scene_save_problem(context.scene_path(), saved.get_error(), CHANGES_STAY);
                return saved;
            }
        }
        pending_action action = *std::exchange(mPending, std::nullopt);
        if (mDialog == dialog_kind::UNSAVED_CHANGES) {
            mDialog = dialog_kind::NONE;
        }
        action.sceneSettled = true;
        const core::result<void> done = guard_action(context, std::move(action));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
        return done;
    }

    core::result<void> editor_workspace::resolve_export_question(editor_context &context, bool stop) {
        if (!export_question_pending()) {
            return core::make_error(core::error_code::INVALID_STATE, "no question about an export is waiting");
        }
        pending_action action = *std::exchange(mPending, std::nullopt);
        mDialog = dialog_kind::NONE;
        if (!stop) {
            return core::result<void>::success();
        }
        // Nothing is cancelled here: the quit or the project switch ends the export with the engine it runs on, and
        // the person may still take the action back in the unsaved-changes prompt.
        action.mayStopExport = true;
        const core::result<void> done = guard_action(context, std::move(action));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
        return done;
    }

    core::result<void> editor_workspace::guard_action(editor_context &context, pending_action action) {
        if (context.viewed_prefab()) {
            if (!ends_engine(action.kind) || mAfterPrefab) {
                return core::make_error(core::error_code::INVALID_STATE, "Finish editing the prefab first.");
            }
            if (!mPrefabScreen) {
                mPrefabScreen = std::make_unique<prefab_screen>();
            }
            mAfterPrefab = std::move(action);
            mPrefabScreen->request_exit();
            return core::status::success();
        }
        const bool replacesScene = action.kind == pending_kind::OPEN_SCENE || action.kind == pending_kind::NEW_SCENE;
        if (replacesScene && context.is_dragging()) {
            return grouped_change_open();
        }
        // What waits for the imports or the scripts gives way to what the person asks for now, rather than start behind
        // a question.
        context.imports().cancel_wait();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (context.scripts() != nullptr) {
            context.scripts()->cancel_play();
        }
#endif
        mSceneToAskAgain->clear();
        // Asked anew after each answer: a client may start an export while the unsaved-changes prompt is up.
        if (ends_engine(action.kind) && !action.mayStopExport && context.export_cancel_flag() != nullptr) {
            mPending = std::move(action);
            open_dialog(context, dialog_kind::STOP_EXPORT);
            return core::result<void>::success();
        }
        if (ends_engine(action.kind) && action.imports == import_step::ASK) {
            std::string question = context.pending_list_question();
            mListsQuestion = !question.empty();
            std::string files = {};
            if (auto *properties = workspace_properties(*this); properties != nullptr) {
                files = properties->waiting_files(context);
                if (!mListsQuestion && !files.empty()) {
                    question = std::format("Apply the import settings for {}?", std::exchange(files, {}));
                }
            }
            if (!question.empty()) {
                mPending = std::move(action);
                open_dialog(context, dialog_kind::IMPORT_SETTINGS);
                mDialogField = std::move(question);
                // Both at once: the lists are asked about, and the files show below the question.
                mDialogSecondField = std::move(files);
                return core::result<void>::success();
            }
        }
        if (!action.sceneSettled && context.has_scene() && context.scene_dirty()) {
            mPending = std::move(action);
            open_dialog(context, dialog_kind::UNSAVED_CHANGES);
            return core::result<void>::success();
        }
        const auto done = perform(context, action);
        // The scene question and Save scene as can still be cancelled after Discard. Even project.open can
        // succeed by raising a trust question, without having queued a switch.
        if (done.has_value() && action.imports == import_step::DISCARD &&
            (action.kind == pending_kind::QUIT || action.kind == pending_kind::CLOSE_PROJECT ||
              !context.trust_prompt().has_value())) {
            if (auto *properties = workspace_properties(*this); properties != nullptr) {
                properties->discard_all();
            }
            if (auto *settings = workspace_lists(*this); settings != nullptr) {
                settings->discard_lists();
            }
        }
        return done;
    }

    bool editor_workspace::ends_engine(pending_kind trigger) noexcept {
        switch (trigger) {
            case pending_kind::OPEN_PROJECT:
            case pending_kind::CREATE_PROJECT:
            case pending_kind::CLOSE_PROJECT:
            case pending_kind::QUIT:
                return true;
            case pending_kind::OPEN_SCENE:
            case pending_kind::NEW_SCENE:
                return false;
        }
        CONJURE_UNREACHABLE();
    }

    core::result<void> editor_workspace::perform(editor_context &context, const pending_action &action) {
        switch (action.kind) {
            case pending_kind::OPEN_PROJECT:
                if (action.rename) {
                    if (context.host() == nullptr) {
                        return core::make_error(core::error_code::INVALID_STATE, "The editor cannot switch projects.");
                    }
                    return context.host()->request_project_rename(action.rename, action.mode);
                }
                if (action.trustsFirst) {
                    CONJURE_TRY(support::run_status(
                      context,
                      "project.trust",
                      core::json::object({{"path", action.path}})
                    ));
                }
                return project_flow::open_project(context, support::path_from_utf8(action.path), action.mode);
            case pending_kind::CREATE_PROJECT:
                return project_flow::create_project(
                  context,
                  support::path_from_utf8(action.path),
                  action.name,
                  action.projectTemplate,
                  action.starterItems
                );
            case pending_kind::OPEN_SCENE:
                return open_scene_once_imported(context, action.path, mSceneToAskAgain);
            case pending_kind::NEW_SCENE:
                return run_menu_item(context, NEW_SCENE_ITEM);
            case pending_kind::CLOSE_PROJECT:
                return run_menu_item(context, CLOSE_PROJECT_ITEM);
            case pending_kind::QUIT:
                return run_menu_item(context, QUIT_ITEM);
        }
        return core::result<void>::success();
    }

    editor_workspace::pending_action::pending_action(pending_kind trigger) : kind(trigger) {}

    /*===========================================================================*/
    /*===========================================================================*/
    // Shortcuts and Save scene as

    void editor_workspace::take_console_goal(editor_context &context) {
        auto *console = dynamic_cast<console_panel *>(find_panel("console"));
        const std::optional<console_goal> goal = console != nullptr ? console->take_goal() : std::nullopt;
        if (!goal.has_value()) {
            return;
        }
        if (!goal->object.is_null()) {
            // The Console keeps the focus: the next message is one double click away.
            context.selection().set(std::array{goal->object});
            context.selection().rebuild(context.scene());
            (void) bring_forward("viewport");
            fire_menu_item(context, FOCUS_ITEM);
            return;
        }
        constexpr auto name = asset_browser_panel::REGISTRY_NAME;
        auto *browser = bring_forward(name) ? dynamic_cast<asset_browser_panel *>(find_panel(name)) : nullptr;
        if (browser != nullptr) {
            browser->reveal_path(context, goal->path);
        }
    }

    void editor_workspace::handle_global_shortcuts(editor_context &context, bool modalAtStart) {
        const play_state state = context.play().state();
        const bool hasScene = context.has_scene();
        const bool undoFrozen = context.undo().frozen();
        // Every shortcut is submitted each frame, pressed or not: ImGui honours a route the frame after it is claimed.
        using platform::key;
        using platform::key_modifier_flags;
        constexpr kit::shortcut_route GLOBAL = kit::shortcut_route::GLOBAL;
        const bool undoPressed = kit::shortcut(key::Z, key_modifier_flags::CONTROL, GLOBAL);
        const bool redoPressed = kit::shortcut(key::Y, key_modifier_flags::CONTROL, GLOBAL);
        const bool savePressed = kit::shortcut(key::S, key_modifier_flags::CONTROL, GLOBAL);
        const bool duplicatePressed = kit::shortcut(key::D, key_modifier_flags::CONTROL, GLOBAL);
        const bool focusPressed = kit::shortcut(key::F, key_modifier_flags::NONE, GLOBAL);
        const bool playPressed = kit::shortcut(key::F5, key_modifier_flags::NONE, GLOBAL);
        const bool stopPressed = kit::shortcut(key::F5, key_modifier_flags::SHIFT, GLOBAL);
        const bool releasePressed = kit::shortcut(key::F1, key_modifier_flags::SHIFT, GLOBAL);
        // Before the dialogs below: a question that comes up over a game that holds the mouse needs a pointer.
        if (releasePressed) {
            support::release_game_cursor(context);
        }
        auto *view = dynamic_cast<viewport_panel *>(find_panel("viewport"));
        if (view != nullptr && view->mNavigationKeys) {
            return;
        }
        // ImGui routes global shortcuts through modal popups. A panel's question owns its opening frame too.
        if (modalAtStart || kit::any_modal_open()) {
            return;
        }
        // A workspace or context question can already be pending before its popup opens.
        if (mDialog != dialog_kind::NONE || mSaveAsPending || asks_person(context)) {
            return;
        }
        // Nor while the Assets panel imports a drop: an undo, a save or Play would act on half-imported files. Nor
        // while Play, a scene or a prefab waits for its imports or Play for the scripts: the dialog holds its Cancel.
        if (assets_importing() || context.imports().has_waiting_action()) {
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (context.scripts() != nullptr && context.scripts()->has_waiting_play()) {
            return;
        }
#endif
        if (undoPressed) {
            undo_from_workspace(context);
        }
        if (redoPressed && context.undo().can_redo_locally() && !undoFrozen) {
            fire_menu_item(context, REDO_ITEM);
        }
        const bool gameKeys = game_takes_keys();
        if (focusPressed && !gameKeys && !kit::text_input_active() && !kit::any_popup_open()) {
            for (const auto &entry : mInstances) {
                auto *properties = dynamic_cast<asset_properties_panel *>(entry.panel.get());
                if (properties && properties->fit_picture()) {
                    return;
                }
            }
        }
        if (hasScene && !gameKeys && !kit::text_input_active()) {
            if (duplicatePressed && entity_menu::duplicate(context)) {
                reveal_created(context);
            }
            if (focusPressed) {
                fire_menu_item(context, FOCUS_ITEM);
            }
            if (view != nullptr && view->mSceneKeys && !context.selection().empty()) {
                if (kit::key_chord_pressed(key::F2)) {
                    view->mMenuMoment = context.moment();
                    view->mMenuTarget = context.selection().primary();
                    view->mRequestRename = true;
                } else if (kit::key_chord_pressed(key::DEL)) {
                    entity_menu::destroy_selection(context);
                }
            }
        }
        if (savePressed && hasScene) {
            request_save_scene(context);
        }
        // A script can release the pointer during Update in response to this very press.
        const bool gameHasF5 = mGameOwnsF5;
        const menu_command *play =
          state == play_state::PLAYING && !gameHasF5 ? &PAUSE_ITEM : play_action(context);
        if (playPressed && play != nullptr && !kit::any_modal_open()) {
            fire_menu_item(context, *play);
        }
        if (stopPressed && state != play_state::EDITING) {
            fire_menu_item(context, STOP_ITEM);
        }
    }

    void editor_workspace::draw_save_as_modal(editor_context &context) {
        // A stock ImGui widget in the dialog would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // The menu item that asks for the dialog runs inside the File menu's popup, so the modal opens here, at the
        // workspace's own id stack level, on the next draw.
        if (mSaveAsOpenRequested) {
            kit::open_popup(SAVE_AS_DIALOG.key);
            mSaveAsOpenRequested = false;
        }
        if (!kit::is_popup_open(SAVE_AS_DIALOG.key)) {
            // Closed by ImGui itself: an action the unsaved-changes prompt held for this save goes with it.
            if (mSaveAsPending) {
                mPending.reset();
            }
            mSaveAsPending = false;
            return;
        }
        kit::modal_dialog dialog(SAVE_AS_DIALOG.key, dialog_props_of(SAVE_AS_DIALOG));
        if (!dialog.open()) {
            return;
        }
        // Saved through save_scene_as() from elsewhere, or the scene went away while the dialog was up: then an action
        // the unsaved-changes prompt held for this save goes with it, rather than follow some later save.
        // A recovery copy can be saved without a scene.
        if (!mSaveAsPending || (!context.has_scene() && !mRecoverySaving)) {
            if (mSaveAsPending) {
                mPending.reset();
            }
            mSaveAsPending = false;
            dialog.close();
            return;
        }
        prompt question(SAVE_AS_DIALOG.title);
        question.add_widgets([&] {
            const auto previous = mSaveName;
            const bool valid = mSaveLocation->named(
              context, dialog, open_assets_folder(context), support::new_item::SCENE, mSaveName, mSaveAsError
            );
            const auto trimmed = core::str::trim(mSaveName, " ");
            if (previous != mSaveName || mSaveLocation->chosen() || trimmed != mSaveName) {
                mSaveAsPath = mSaveLocation->child(trimmed);
            }
            question.set_button_enabled("Save", valid);
        });
        question.add_button("Save", button_look::PRIMARY, [&] {
            return mRecoverySaving ? save_recovered_as(context) : save_scene_as(context, mSaveAsPath);
        });
        question.add_button("Cancel", button_look::PLAIN, [&] {
            // Cancelling the save also cancels what the unsaved-changes prompt held for it.
            mSaveAsPending = false;
            mPending.reset();
        });
        if (question.draw(dialog)) {
            dialog.close();
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menu bar

    void editor_workspace::draw_menu_bar(editor_context &context) {
        // Read the last panel draw before an opening menu can take its focus. Keep it through the popup.
        if (!kit::any_popup_open()) {
            mPropertiesFocus.clear();
            for (const auto &entry : mInstances) {
                const auto *properties = dynamic_cast<const asset_properties_panel *>(entry.panel.get());
                if (properties && properties->focused()) {
                    mPropertiesFocus = entry.name;
                    break;
                }
            }
            const auto *settings = workspace_lists(*this);
            mListsFocused = settings != nullptr && settings->lists_focused() && context.play().is_editing();
        }
        // A stock ImGui widget in the bar or its menus would show the canary (3.16.7): they are drawn with the kit
        // alone. The title area of 3.15 is the menu bar: the kit paints its title chrome under the menus.
        const kit::stock_canary_scope canary;
        const kit::menu_bar bar;
        if (!bar.open()) {
            return;
        }
        draw_file_menu(context);
        draw_edit_menu(context);
        draw_assets_menu(context);
        draw_entity_menu(context);
        draw_play_menu(context);
        draw_window_menu(context);
        draw_help_menu(context);
    }

    void editor_workspace::draw_file_menu(editor_context &context) {
        const bool hasProject = context.has_project();
        const bool editing = context.play().is_editing();
        // A project switch restarts the engine at the end of the frame: nothing else is started meanwhile.
        const bool canSwitch = editing && !project_switch_busy(context);
        const std::vector<recent_project> &recent = context.user_settings().recentProjects;
        const bool canReopen = canSwitch && !recent.empty();
        // scene.new, scene.open, scene.save and scene.save_as are editing-state commands: while playing the scene
        // holds the play session's state.
        const bool canOpenScene = hasProject && editing;
        const bool canSaveScene = context.has_scene() && editing;
        // Quit is always there: the title never goes disabled, by the rule every title follows.
        const bool anyItem = any_enabled({canSwitch, canReopen, canOpenScene, canSaveScene, hasProject, true});
        const kit::menu menu("File", {.label = "File", .enabled = anyItem});
        if (!menu.open()) {
            mRecentPaths.clear();
            return;
        }
        if (item("New project...", {}, canSwitch)) {
            open_dialog(context, dialog_kind::NEW_PROJECT);
        }
        if (item("Open project...", {}, canSwitch)) {
            ask_for_project(context);
        }
        const kit::menu_props recentProps = {.label = "Recent projects", .enabled = canReopen};
        if (const kit::menu projects("Recent projects", recentProps); projects.open()) {
            // A file may have been renamed since the last opening. The folder stands in until the disk has answered,
            // which a drive that is away does only after many seconds.
            mStartScreen.follow_recent(context, mRecentPaths.size() != recent.size());
            mRecentPaths.resize(recent.size());
            const auto entries = mStartScreen.entries();
            for (usize index = 0; index < recent.size(); ++index) {
                const std::string root = support::utf8_from_path(recent[index].root);
                mRecentPaths[index] = entries[index].fileText.empty() ? root : entries[index].fileText;
                const std::string &name = recent[index].name.empty() ? root : recent[index].name;
                // Under its index, with the folder as its detail: two projects may share a name.
                const kit::id_scope entry(static_cast<u64>(index));
                if (recent_project_item(name, mRecentPaths[index])) {
                    // Always resolve again on selection. A file may have moved while the menu was open.
                    const auto opened = request_open_project(context, root);
                    if (!opened.has_value()) {
                        show_message(opened.get_error().message());
                        const auto file = engine::project::locate(recent[index].root);
                        if (!file.has_value() && file.get_error().is(engine::engine_error::PROJECT_NOT_FOUND)) {
                            mMissingRecent = recent[index].root;
                            mMessage = name;
                        }
                    }
                }
            }
        } else {
            mRecentPaths.clear();
        }
        if (item("Show Start Screen", {}, canSwitch && hasProject)) {
            request_start_screen(context);
        }
        kit::menu_separator();
        if (const auto *view = context.viewed_prefab()) {
            if (item("Save prefab", "Ctrl+S", view->writable || view->dirty)) {
                if (mPrefabScreen) {
                    mPrefabScreen->request_save();
                }
            }
            kit::menu_separator();
            if (item("Quit")) {
                request_quit(context);
            }
            return;
        }
        if (item("New scene", {}, canOpenScene)) {
            request_new_scene(context);
        }
        if (item("Open scene...", {}, canOpenScene)) {
            open_dialog(context, dialog_kind::OPEN_SCENE);
        }
        if (item("Save scene", "Ctrl+S", canSaveScene)) {
            request_save_scene(context);
        }
        if (item("Save scene as...", {}, canSaveScene)) {
            request_save_scene_as(context);
        }
        if (item("Save project", {}, hasProject)) {
            fire_menu_item(context, SAVE_PROJECT_ITEM);
        }
        kit::menu_separator();
        if (item("Export...", {}, hasProject && !context.safe_mode())) {
            (void) show_panel("export");
        }
        kit::menu_separator();
        if (item("Quit")) {
            request_quit(context);
        }
    }

    void editor_workspace::ask_for_project(editor_context &context) {
        if (!project_flow::can_pick_project()) {
            // Without the system's file window there is still a path to type.
            open_dialog(context, dialog_kind::OPEN_PROJECT);
            return;
        }
        const std::optional<std::string> picked = project_flow::pick_project(context);
        if (!picked.has_value()) {
            return;
        }
        const auto opened = request_open_project(context, *picked);
        if (!opened.has_value()) {
            show_message(opened.get_error().message());
        }
    }

    void editor_workspace::undo_from_workspace(editor_context &context) {
        if (auto *panel = workspace_lists(*this); mListsFocused && panel != nullptr &&
            context.play().is_editing() && panel->undo_list_edit()) {
            return;
        }
        auto *properties = dynamic_cast<asset_properties_panel *>(find_panel(mPropertiesFocus));
        if (properties != nullptr && properties->undo_focused(context, true)) {
            return;
        }
        if (context.undo().can_undo_locally() && !context.undo().frozen()) {
            fire_menu_item(context, UNDO_ITEM);
        }
    }

    void editor_workspace::draw_edit_menu(editor_context &context) {
        // Preferences keep the menu available even with no project open.
        const kit::menu menu("Edit", {.label = "Edit"});
        if (!menu.open()) {
            return;
        }
        const auto *view = context.viewed_prefab();
        const prefab_target target(context, view ? view->address() : prefab_address{});
        const kit::disabled_scope readOnly(!target && prefab_menu_notice(context));
        const bool undoFrozen = context.undo().frozen();
        const auto *properties = dynamic_cast<asset_properties_panel *>(find_panel(mPropertiesFocus));
        const bool localUndo = !view && (mListsFocused || (properties && properties->can_undo_waiting(context)));
        const bool canUndo = localUndo || (context.undo().can_undo_locally() && !undoFrozen);
        const bool canRedo = context.undo().can_redo_locally() && !undoFrozen;
        const bool hasScene = context.has_scene();
        const bool canDelete = hasScene && !context.selection().empty() && !entity_menu::includes_root(context);
        if (item("Undo", "Ctrl+Z", canUndo)) {
            if (target) {
                fire_menu_item(context, UNDO_ITEM);
            } else {
                undo_from_workspace(context);
            }
        }
        if (item("Redo", "Ctrl+Y", canRedo)) {
            fire_menu_item(context, REDO_ITEM);
        }
        kit::menu_separator();
        if (kit::menu_item("Create entity", {.label = "Create Entity", .enabled = hasScene}) &&
            entity_menu::create(context)) {
            reveal_created(context);
        }
        const kit::menu_item_props remove = {
          .label = "Delete Selection", .shortcut = "Del", .emphasis = kit::tone::ERR, .enabled = canDelete,
        };
        if (kit::menu_item("Delete selection", remove)) {
            destroy_selection(context);
        }
        kit::menu_separator();
        if (item("Preferences...", {}, !view)) {
            (void) show_panel(preferences_panel::REGISTRY_NAME);
        }
        if (target) {
            (void) kit::tooltip("Return to the scene to change preferences.");
        }
    }

    void editor_workspace::draw_assets_menu(editor_context &context) {
        // asset.import, asset.create_folder, asset.create_material and script.create change the project's files, which
        // play.stop keeps (D21), so they stay available while playing; they need a project.
        const bool hasProject = context.has_project();
        const kit::menu menu("Assets", {.label = "Assets", .enabled = any_enabled({hasProject})});
        if (!menu.open()) {
            return;
        }
        const kit::disabled_scope readOnly(prefab_menu_notice(context));
        if (const kit::menu create("Create", {.label = "Create", .enabled = hasProject}); create.open()) {
            if (item("Folder...", {}, hasProject)) {
                open_dialog(context, dialog_kind::CREATE_FOLDER);
            }
            if (item("Material...", {}, hasProject)) {
                open_dialog(context, dialog_kind::CREATE_MATERIAL);
            }
            if (item("Script...", {}, hasProject)) {
                open_dialog(context, dialog_kind::NEW_SCRIPT);
            }
            if (item("UI...", {}, hasProject)) {
                open_dialog(context, dialog_kind::CREATE_UI);
            }
            // An audio file of the project's, and what it is there: its kind decides its icon, not how it plays (#383).
            if (const kit::menu audio("Audio", {.label = "Audio", .enabled = hasProject}); audio.open()) {
                if (item("Music...", {}, hasProject)) {
                    open_dialog(context, dialog_kind::IMPORT_MUSIC);
                }
                if (item("Sound...", {}, hasProject)) {
                    open_dialog(context, dialog_kind::IMPORT_SOUND);
                }
            }
        }
        if (item("Import...", {}, hasProject)) {
            open_dialog(context, dialog_kind::IMPORT_ASSET);
        }
        // Compile scripts (editor_workspace_script_menus.cpp).
        draw_script_items(context);
    }

    void editor_workspace::draw_entity_menu(editor_context &context) {
        const auto *view = context.viewed_prefab();
        const bool hasScene = view || context.has_scene();
        const kit::menu menu("Entity", {.label = "Entity", .enabled = hasScene});
        if (!menu.open()) {
            return;
        }
        const prefab_target target(context, view ? view->address() : prefab_address{});
        const kit::disabled_scope readOnly(!target && prefab_menu_notice(context));
        const bool selected = hasScene && !context.selection().empty() && !entity_menu::includes_root(context);
        const core::uuid primary = context.selection().primary();
        if (kit::menu_item("Create empty", {.label = "Create Empty", .enabled = hasScene}) &&
            entity_menu::create(context)) {
            reveal_created(context);
        }
        const bool canCreateChild = hasScene && !primary.is_null();
        if (kit::menu_item("Create child", {.label = "Create Child", .enabled = canCreateChild}) &&
            entity_menu::create(context, primary)) {
            reveal_created(context);
        }
        if (hasScene && entity_menu::draw_kinds(context)) {
            reveal_created(context);
        }
        kit::menu_separator();
        if (item("Duplicate", "Ctrl+D", selected) && entity_menu::duplicate(context)) {
            reveal_created(context);
        }
        const kit::menu_item_props remove = {
          .label = "Delete", .shortcut = "Del", .emphasis = kit::tone::ERR, .enabled = selected,
        };
        if (kit::menu_item("Delete", remove)) {
            destroy_selection(context);
        }
        kit::menu_separator();
        // Attach script... and Create prefab... (editor_workspace_script_menus.cpp), a group of their own.
        draw_entity_script_items(context);
        kit::menu_separator();
        // view.focus without an entity frames the selection, or the whole scene when nothing is selected.
        if (item("Focus", "F", hasScene)) {
            fire_menu_item(context, FOCUS_ITEM);
        }
    }

    void editor_workspace::draw_play_menu(editor_context &context) {
        const play_state state = context.play().state();
        // Play is disabled while it has nothing to do; without a scene to play, every item is, and so the title. So it
        // is in Safe Mode.
        const menu_command *play = play_action(context);
        const bool playing = state == play_state::PLAYING;
        const bool paused = state == play_state::PAUSED;
        const bool stoppable = state != play_state::EDITING;
        const bool anyItem = context.viewed_prefab() || any_enabled({play != nullptr, playing, paused, stoppable});
        const kit::menu menu("Play", {.label = "Play", .enabled = anyItem});
        if (!menu.open()) {
            return;
        }
        if (context.viewed_prefab()) {
            (void) kit::menu_item("prefab_reason", {.label = "Choose Back to play the scene.", .enabled = false});
            kit::menu_separator();
        }
        const kit::disabled_scope readOnly(context.viewed_prefab() != nullptr);
        if (item("Play", "F5", play != nullptr) && play != nullptr) {
            fire_menu_item(context, *play);
        }
        if (item("Pause", "F5", playing)) {
            fire_menu_item(context, PAUSE_ITEM);
        }
        if (item("Resume", {}, paused)) {
            fire_menu_item(context, RESUME_ITEM);
        }
        // Step in Play mode, as the toolbar's Step (editor UX round 2, item 4): a running game is paused first (pause
        // is synchronous, so the step finds it paused), then advanced by one fixed update.
        if (item("Step", {}, stoppable) && (paused || run_menu_item(context, PAUSE_ITEM).has_value())) {
            fire_menu_item(context, STEP_ITEM);
        }
        if (item("Stop", "Shift+F5", stoppable)) {
            fire_menu_item(context, STOP_ITEM);
        }
        kit::menu_separator();
        if (item("Release Mouse", "Shift+F1", support::game_holds_cursor(context))) {
            support::release_game_cursor(context);
        }
    }

    void editor_workspace::draw_window_menu(editor_context &context) {
        // The panels and their layout are a project's: without one, every item is disabled, and so the title.
        const bool hasProject = context.has_project();
        const kit::menu menu("Window", {.label = "Window", .enabled = any_enabled({hasProject})});
        if (!menu.open()) {
            return;
        }
        // Keyed by the registry name, which is unique where a module panel's title may not be; checked while open.
        for (const panel_descriptor &descriptor : mPanels.descriptors()) {
            if (!descriptor.listed) {
                continue;
            }
            editor_panel *instance = find_panel(descriptor.name);
            const bool open = instance != nullptr && instance->is_open();
            // As File > Export...: there is no export in Safe Mode. A window that is still open can be closed here.
            const bool off = !open && context.safe_mode() && descriptor.name == "export";
            const kit::menu_item_props props = {
              .label = descriptor.title, .checked = open, .enabled = hasProject && !off
            };
            if (!kit::menu_item(descriptor.name, props)) {
                continue;
            }
            if (!open) {
                if (open_panel(descriptor.name) && descriptor.name == asset_properties_panel::REGISTRY_NAME) {
                    const auto *browser = dynamic_cast<const asset_browser_panel *>(
                      find_panel(asset_browser_panel::REGISTRY_NAME)
                    );
                    const auto *database = context.asset_database();
                    auto *properties = workspace_properties(*this);
                    if (browser != nullptr && database != nullptr && properties != nullptr) {
                        if (const auto id = database->find_by_path(browser->selected_path())) {
                            properties->show(*id, false);
                        }
                    }
                }
            } else {
                // Hidden once the panels drew this frame (hide_requested_panels): the menu runs before them.
                mPanelsToHide.push_back(descriptor.name);
            }
        }
        kit::menu_separator();
        const kit::disabled_scope readOnly(context.viewed_prefab() != nullptr);
        if (item("Reset layout", {}, hasProject)) {
            request_layout_reset();
        }
    }

    void editor_workspace::draw_help_menu(editor_context &context) {
        // About is always there, so the title is too.
        const kit::menu menu("Help", {.label = "Help", .enabled = any_enabled({true})});
        if (!menu.open()) {
            return;
        }
        if (item("About Conjure...")) {
            open_dialog(context, dialog_kind::ABOUT);
        }
        const u16 port = protocol_port(context);
        const std::string protocol = port != 0 ? std::format("AI protocol on port {}", port) : "AI protocol off";
        // A line to read, never to click: a disabled item, under a key of its own as its label changes with the port.
        (void) kit::menu_item("ai_protocol", {.label = protocol, .enabled = false});
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Dialogs

    // A replacement is permission for these two files and this sidecar only. Keep the command's original options
    // and destination while the question is up. Only Import and Replace read the files, never a passing frame.
    struct editor_workspace::import_replacement {
        struct file {
            std::filesystem::path path = {};
            core::vfs::native_file_identity identity = {};
            std::string contents = {};

            [[nodiscard]] bool operator==(const file &other) const noexcept {
                return path == other.path && identity.same_file_and_time(other.identity) &&
                  identity.changeTime == other.identity.changeTime && contents == other.contents;
            }
        };

        scene_moment moment = {};
        std::filesystem::path project = {};
        dialog_kind form = dialog_kind::NONE;
        protocol_request request = {};
        std::array<file, 3> files = {};
        std::string destination = "";       // the existing file, from the assets folder

        [[nodiscard]] static bool read(file &entry, bool optional) {
            std::error_code error = {};
            const auto status = std::filesystem::symlink_status(core::native_path(entry.path), error);
            if (optional && status.type() == std::filesystem::file_type::not_found) {
                return true;
            }
            if (error || !std::filesystem::is_regular_file(status)) {
                return false;
            }
            const auto before = core::vfs::identify_native_file(entry.path);
            const auto contents = core::runtime_loading::file_identity(entry.path);
            const auto after = core::vfs::identify_native_file(entry.path);
            if (!before.has_value() || !contents.has_value() || !after.has_value() ||
              !before->same_file_and_time(*after) || before->changeTime != after->changeTime) {
                return false;
            }
            entry.identity = *after;
            entry.contents = contents.value();
            return true;
        }

        // A relative path that becomes an asset would reimport it in place instead of copying the approved file.
        [[nodiscard]] bool source_is_copy(editor_context &context) const {
            const auto source = request.args.root()["source"].as_string();
            return source.find("://") == std::string_view::npos && (support::path_from_utf8(source).is_absolute() ||
              !context.filesystem().exists(std::string(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME) + std::string(source)));
        }

        [[nodiscard]] bool capture(editor_context &context, std::string_view existing) {
            if (!context.has_project() || !context.play().is_editing() || !source_is_copy(context)) {
                return false;
            }
            moment = context.moment();
            project = context.project()->file_path();
            const auto typed = support::path_from_utf8(request.args.root()["source"].as_string());
            files[0].path = context.project()->root_directory() / typed;
            destination = existing;
            files[1].path = context.project()->assets_directory() / support::path_from_utf8(existing);
            files[2].path = context.project()->assets_directory() /
              support::path_from_utf8(assets::meta_path_of(existing));
            std::error_code error = {};
            const bool same = std::filesystem::equivalent(
              core::native_path(files[0].path), core::native_path(files[1].path), error
            );
            return !same && !error && read(files[0], false) && read(files[1], false) && read(files[2], true);
        }

        [[nodiscard]] bool current(editor_context &context, std::string &problem) const {
            if (!context.has_project() || context.project()->file_path() != project ||
              context.moment() != moment || !context.play().is_editing() || !source_is_copy(context)) {
                problem = "The project, Play state, or source changed. Check the paths and try again.";
                return false;
            }
            for (usize i = 0; i < files.size(); ++i) {
                file now = {.path = files[i].path};
                if (!read(now, i == 2) || now != files[i]) {
                    problem = std::format(
                      "The file changed or could not be checked. Check {} and try again.",
                      support::native_path_text(now.path)
                    );
                    return false;
                }
            }
            return true;
        }
    };

    bool editor_workspace::recheck_import(editor_context &context, const protocol_request &request) {
        const auto held = std::move(mUnrecordedImport);
        if (!held || held->request.id != request.id || held->current(context, mDialogProblem)) {
            return true;
        }
        // Continue is a second dispatch. The original form still owns both path fields.
        mDialog = held->form;
        mDialogOpenRequested = true;
        return false;
    }

    void editor_workspace::open_dialog(editor_context &context, dialog_kind kind) {
        mReplaceImport.reset();
        mDialog = kind;
        mDialogOpenRequested = true;
        mDialogProblem.clear();
        mDialogField.clear();
        mDialogSecondField.clear();
        if (kind == dialog_kind::NEW_SCRIPT) {
            mScriptTemplate = 0;
            mLocation->reset(context, "scripts", true);
        } else if (kind == dialog_kind::CREATE_UI) {
            mLocation->reset(context, "ui", true);
            mShowUiOnStart = false;
            const auto registry = editor::support::read_ui_registry(context);
            mPreviousStartScreen = registry.has_value() ? registry->startScreen : std::string{};
            mUiRegistryRevision = registry.has_value() ? registry->revision : std::string{};
        } else if (kind == dialog_kind::CREATE_PREFAB) {
            mLocation->reset(context, "prefabs", true);
        } else if (kind == dialog_kind::CREATE_MATERIAL || kind == dialog_kind::CREATE_FOLDER ||
                   kind == dialog_kind::IMPORT_ASSET || kind == dialog_kind::IMPORT_MUSIC ||
                   kind == dialog_kind::IMPORT_SOUND) {
            mLocation->reset(context, open_assets_folder(context));
        }
        if (kind == dialog_kind::ATTACH_SCRIPT || kind == dialog_kind::WHICH_SCRIPT ||
          kind == dialog_kind::COPY_SCRIPT) {
            const auto *draft = context.editing_prefab();
            mScriptDocument = draft ? draft->token : 0;
            mScriptDocumentRevision = draft ? draft->revision : 0;
        }
        if (kind == dialog_kind::ATTACH_SCRIPT || kind == dialog_kind::CREATE_PREFAB) {
            prepare_entity_dialog(context, kind);
        }
        if (kind == dialog_kind::NEW_PROJECT) {
            mNewProject->reset(context);
        }
        if (kind == dialog_kind::OPEN_SCENE) {
            // Read once when the dialog opens, not every frame it is up.
            mSceneList.clear();
            mSceneChoice = 0;
            const core::result<core::json::document> listed = support::run_command(
              context,
              LIST_SCENES_ITEM.command,
              menu_args(LIST_SCENES_ITEM)
            );
            if (listed.has_value()) {
                const core::json::value scenes = listed.value().root()["scenes"];
                for (usize index = 0; index < scenes.size(); ++index) {
                    mSceneList.emplace_back(scenes[index].as_string());
                }
            } else {
                mDialogProblem = listed.get_error().message();
            }
        }
    }

    void editor_workspace::show_message(std::string message) {
        mMissingRecent.clear();
        mMessage = std::move(message);
        mDialog = dialog_kind::MESSAGE;
        mDialogOpenRequested = true;
    }

    void editor_workspace::draw_dialogs(editor_context &context) {
        static_assert(DIALOGS.size() == static_cast<usize>(dialog_kind::MESSAGE) + 1, "one key and title per dialog");
        // A stock ImGui widget in a dialog would show the canary (3.16.7): they are drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // Once per frame, before the dialogs: a compile's answer may open Script errors or a message now.
        poll_script_requests(context);
        // A dialog that ended outside its popup (resolve_unsaved_prompt from a protocol-driven test, a switch to
        // another dialog) still has its popup up: it is closed first.
        if (mShownDialog != dialog_kind::NONE && mShownDialog != mDialog) {
            const dialog_text &stale = DIALOGS[static_cast<usize>(mShownDialog)];
            kit::modal_dialog dialog(stale.key, dialog_props_of(stale));
            dialog.close();
            mShownDialog = dialog_kind::NONE;
        }
        if (mDialog == dialog_kind::NONE) {
            return;
        }
        const dialog_kind drawn = mDialog;
        const std::string_view key = DIALOGS[static_cast<usize>(drawn)].key;
        if (mDialogOpenRequested) {
            kit::open_popup(key);
            mDialogOpenRequested = false;
        }
        if (!kit::is_popup_open(key)) {
            // Closed by ImGui itself: whatever the prompt held is dropped with it.
            mReplaceImport.reset();
            if (drawn == dialog_kind::UNSAVED_CHANGES || drawn == dialog_kind::STOP_EXPORT ||
                drawn == dialog_kind::IMPORT_SETTINGS) {
                mPending.reset();
            }
            mDialog = dialog_kind::NONE;
            return;
        }
        const bool close = draw_dialog_body(context, drawn);
        if (close || mDialog != drawn) {
            if (mDialog == drawn) {
                mDialog = dialog_kind::NONE;
            }
            mShownDialog = dialog_kind::NONE;
        }
    }

    void editor_workspace::draw_import_question(editor_context &context, kit::modal_dialog &dialog) {
        auto *properties = workspace_properties(*this);
        auto *settings = workspace_lists(*this);
        if (!mPending.has_value() || (properties == nullptr && settings == nullptr)) {
            mPending.reset();
            mDialog = dialog_kind::NONE;
            return;
        }
        if (mPending->imports == import_step::ASK) {
            prompt question("Unsaved Settings");
            question.add_text_line(mDialogField);
            if (!mDialogSecondField.empty()) {
                question.begin_content_box();
                question.add_label_line("Import Settings", mDialogSecondField);
                question.end_content_box();
            }
            question.add_button("Apply", button_look::PRIMARY, [&] {
                mPending->imports = import_step::SHOW_PROGRESS;
                return false;
            });
            question.add_button("Discard", button_look::PLAIN, [&] {
                mPending->imports = import_step::DISCARD;
                return false;
            });
            question.add_button("Cancel", button_look::PLAIN, [&] {
                mPending.reset();
                mDialog = dialog_kind::NONE;
                return false;
            });
            (void) question.draw(dialog);
            if (!mPending.has_value() || mPending->imports != import_step::DISCARD) {
                return;
            }
        }
        if (mPending->imports == import_step::SHOW_PROGRESS) {
            const auto files = properties != nullptr ? properties->apply_progress(context) : std::string{};
            prompt question("Applying Settings");
            if (!files.empty()) {
                question.add_text_line(files);
            }
            question.add_progress();
            (void) question.draw(dialog);
            mPending->imports = import_step::APPLY;
            return;
        }
        pending_action action = *std::exchange(mPending, std::nullopt);
        mDialog = dialog_kind::NONE;
        if (action.imports == import_step::APPLY && settings != nullptr && !settings->apply_lists(context)) {
            (void) show_panel("project_settings");
            return;
        }
        if (action.imports == import_step::APPLY && properties != nullptr && !properties->apply_all(context)) {
            // The changes stay beside the error, even if Properties was hidden when the window was closed.
            (void) show_panel(asset_properties_panel::REGISTRY_NAME);
            return;
        }
        const auto done = guard_action(context, std::move(action));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
    }

    bool editor_workspace::draw_dialog_body(editor_context &context, dialog_kind kind) {
        const dialog_text &text = DIALOGS[static_cast<usize>(kind)];
        kit::modal_dialog dialog(text.key, dialog_props_of(text));
        if (!dialog.open()) {
            // Open, but not drawn this frame (ImGui clipped it): it stays up.
            return false;
        }
        mShownDialog = kind;
        // A dialog's first field has the keyboard as the dialog appears, so the user can type at once.
        const bool appearing = dialog.appearing();
        bool close = false;
        prompt question(text.title);
        switch (kind) {
            case dialog_kind::OPEN_PROJECT: {
                question.add_widgets([&] {
                    system_path_field(
                      dialog, FOLDER_FIELD, "Project File", mDialogField, "full path of the project file or its folder",
                      kit::path_kind::OPEN_FILE, appearing, {.name = "Conjure Project", .extensions = "cnjr"}
                    );
                });
                question.add_problem(mDialogProblem);
                question.add_button("Open", button_look::PRIMARY, [&] {
                    return support::succeeded(request_open_project(context, mDialogField), mDialogProblem);
                });
                question.add_button("Cancel");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::NEW_PROJECT: {
                question.add_widgets([&] {
                    // Enter in a field also presses Create, so what draw() says about it is not needed.
                    mNewProject->refresh(context);
                    (void) mNewProject->draw(kit::layout_cursor(), kit::available_width(), appearing);
                });
                question.add_problem(mDialogProblem);
                question.add_button("Create", button_look::PRIMARY, [&] {
                    const auto created = request_create_project(context, mNewProject->location(), mNewProject->name());
                    return support::succeeded(created, mDialogProblem);
                });
                question.add_button("Cancel");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::OPEN_SCENE: {
                const bool hasScenes = !mSceneList.empty();
                if (!hasScenes) {
                    question.add_text_line("This project has no scene yet. File > New Scene makes one.");
                } else {
                    mSceneChoice = std::min(mSceneChoice, mSceneList.size() - 1);
                    std::vector<prompt_option> scenes = {};
                    for (const std::string_view label : display::prompt_choices(mSceneList, '/')) {
                        scenes.push_back({.text = std::string(label)});
                    }
                    question.add_dropdown(
                      "Scene", std::move(scenes), mSceneChoice, [&](usize chosen) { mSceneChoice = chosen; }
                    );
                }
                question.add_problem(mDialogProblem);
                question.add_button("Open", button_look::PRIMARY, [&] {
                    return support::succeeded(request_open_scene(context, mSceneList[mSceneChoice]), mDialogProblem);
                }, hasScenes);
                question.add_button("Cancel");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::IMPORT_ASSET:
            case dialog_kind::IMPORT_MUSIC:
            case dialog_kind::IMPORT_SOUND: {
                const bool audio = kind != dialog_kind::IMPORT_ASSET;
                if (mReplaceImport) {
                    const auto held = mReplaceImport;
                    question.set_title("Replace File");
                    question.set_title_icon(icons::of_asset(held->destination));
                    question.add_text_line("Replace the existing file with the new one?");
                    question.add_label_line("Existing File", string_builder().append_asset_ref(held->destination));
                    question.add_label_line("New File", support::native_path_text(held->files[0].path));
                    question.add_button("Replace", button_look::DESTRUCTIVE, [&] {
                        mReplaceImport.reset();
                        if (!held->current(context, mDialogProblem)) {
                            return false;
                        }
                        mDialogProblem.clear();
                        held->request.args.set("overwrite", true);
                        const auto imported = support::run_request(context, held->request);
                        if (imported.has_value()) {
                            return true;
                        }
                        const auto &asked = context.unrecorded_prompt();
                        if (asked && asked->request.id == held->request.id) {
                            mUnrecordedImport = held;
                            return true;
                        }
                        mDialogProblem = imported.get_error().message();
                        return false;
                    });
                    question.add_button("Cancel", button_look::PLAIN, [&] {
                        mReplaceImport.reset();
                        mDialogProblem.clear();
                        return false;
                    });
                    close = question.draw(dialog);
                    break;
                }
                question.add_widgets([&] {
                    system_path_field(
                      dialog,
                      FILE_FIELD,
                      "File",
                      mDialogField,
                      "full path, or relative to assets",
                      kit::path_kind::OPEN_FILE,
                      appearing,
                      audio ? AUDIO_FILES : file_type{}
                    );
                    // Left empty, the file goes to the Assets panel's open folder, which the hint names.
                    const bool valid = mLocation->draw(context, dialog, open_assets_folder(context), mDialogProblem);
                    if (valid) {
                        support::problem_line(mDialogProblem);
                    }
                    question.set_button_enabled("Import", valid);
                });
                question.add_button("Import", button_look::PRIMARY, [&] {
                    const std::string_view source = support::trim_path_text(mDialogField);
                    if (source.empty()) {
                        mDialogProblem = "Enter the file to import.";
                        return false;
                    }
                    if (audio && !is_audio_file(source)) {
                        mDialogProblem = "Choose an audio file: .wav, .ogg, .mp3, or .flac.";
                        return false;
                    }
                    const std::string spelledSource = spelled_asset_path(context, source);
                    core::json::document args = core::json::object({{"source", std::string_view(spelledSource)}});
                    if (audio) {
                        const std::string_view chosen = kind == dialog_kind::IMPORT_MUSIC ? "music" : "sound";
                        args.set("options", core::json::object({{"kind", chosen}}));
                    }
                    const auto inside = file_in_assets(context, source);
                    const auto name = support::utf8_from_path(
                      inside ? inside->filename() : support::path_from_utf8(source).filename()
                    );
                    if (mLocation->chosen()) {
                        // A file that is in the chosen folder already is imported where it is.
                        if (!inside || support::utf8_from_path(inside->parent_path()) != mLocation->folder()) {
                            args.set("destination", spelled_asset_path(context, mLocation->child(name)));
                            if (inside) {
                                // Only by its full path is a file of the project copied to another folder.
                                const auto file = context.project()->assets_directory() / *inside;
                                args.set("source", support::utf8_from_path(file));
                            }
                        }
                    } else {
                        const auto to = import_destination(context, source, mLocation->folder());
                        if (to.has_value()) {
                            args.set("destination", std::string_view(*to));
                        }
                    }
                    const auto destination = args.root()["destination"].as_string();
                    const auto target = std::format(
                      "{}{}", EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME, destination.empty() ? name : destination
                    );
                    const bool copies = !inside || !destination.empty();
                    if (copies && !name.empty() && context.filesystem().exists(target)) {
                        mDialogProblem = "There is already a file with this name in that folder.";
                        auto offer = std::make_shared<import_replacement>();
                        offer->form = kind;
                        offer->request.id = make_id(std::format("replace-import-{}", mFramesDrawn));
                        offer->request.command = "asset.import";
                        offer->request.args = std::move(args);
                        const auto relative =
                          std::string_view(target).substr(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME.size());
                        if (offer->capture(context, relative)) {
                            mReplaceImport = std::move(offer);
                        } else {
                            mDialogProblem += " Check both files in Edit mode and try again.";
                        }
                        return false;
                    }
                    seed_model_collision(context, args);
                    const auto imported = support::run_status(context, "asset.import", std::move(args));
                    return support::succeeded(imported, mDialogProblem);
                });
                question.add_button("Cancel");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::CREATE_FOLDER:
            case dialog_kind::CREATE_UI:
            case dialog_kind::CREATE_MATERIAL: {
                const bool folder = kind == dialog_kind::CREATE_FOLDER;
                const bool screen = kind == dialog_kind::CREATE_UI;
                const auto item = screen ? support::new_item::UI :
                  (folder ? support::new_item::FOLDER : support::new_item::MATERIAL);
                question.add_widgets([&] {
                    const bool valid = mLocation->named(
                      context, dialog, open_assets_folder(context), item, mDialogField, mDialogProblem
                    );
                    question.set_button_enabled("Create", valid);
                }, screen);
                if (screen) {
                    question.add_checkbox("Show this screen when the game starts", mShowUiOnStart, [this](bool show) {
                        mShowUiOnStart = show;
                    });
                    if (mShowUiOnStart && !mPreviousStartScreen.empty()) {
                        const auto replaced = std::format("Replaces {} as the start screen.", mPreviousStartScreen);
                        question.add_label_line({}, string_builder(replaced));
                    }
                }
                question.add_button("Create", button_look::PRIMARY, [&] {
                    const std::string_view command = screen ? "ui.create" :
                      (folder ? "asset.create_folder" : "asset.create_material");
                    const auto name = core::str::trim(mDialogField, " ");
                    const std::string target = spelled_asset_path(context, mLocation->child(name));
                    core::json::document args = core::json::object({{"path", std::string_view(target)}});
                    if (screen) {
                        args.set("kind", "SCREEN");
                        args.set("register", true);
                        args.set("showOnStart", mShowUiOnStart);
                        args.set("expectedRevision", mUiRegistryRevision);
                    }
                    return support::succeeded(support::run_status(context, command, std::move(args)), mDialogProblem);
                });
                question.add_button("Cancel");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::NEW_SCRIPT:
                close = draw_new_script_dialog(context, dialog);
                break;
            case dialog_kind::SCRIPT_ERRORS:
                close = draw_script_errors_dialog(context, dialog);
                break;
            case dialog_kind::ATTACH_SCRIPT:
            case dialog_kind::WHICH_SCRIPT:
            case dialog_kind::COPY_SCRIPT: {
                const auto *front = context.viewed_prefab();
                const prefab_target target(context, front ? front->address() : prefab_address{});
                if (front ? !target || front->token != mScriptDocument || front->revision != mScriptDocumentRevision :
                  mScriptDocument != 0) {
                    show_message("The document changed. Choose the script again.");
                    close = true;
                } else {
                    close = mDialog == dialog_kind::ATTACH_SCRIPT ? draw_attach_script_dialog(context, dialog) :
                      draw_locate_dialog(context, dialog);
                }
                break;
            }
            case dialog_kind::CREATE_PREFAB:
                close = draw_create_prefab_dialog(context, dialog);
                break;
            case dialog_kind::UNSAVED_CHANGES: {
                if (!mPending.has_value()) {
                    // The prompt opens with its action and goes with it: with nothing held there is nothing to ask.
                    close = true;
                    break;
                }
                string_builder line("Save your changes to ");
                support::append_open_scene(line, context);
                question.add_text_line(std::move(line.append("?")));
                // What a prefab file and the scene's file would say together, if the scene is not saved (#395).
                for (const std::string &consequence : context.unsaved_file_lines()) {
                    question.add_text_line(string_builder(consequence));
                }
                question.add_problem(mDialogProblem);
                // resolve_unsaved_prompt ends the dialog (mDialog moves on), which closes the popup below; a failed
                // save keeps it up with the reason.
                const auto answer = [&](unsaved_choice choice) {
                    return [&, choice] {
                        (void) resolve_unsaved_prompt(context, choice);
                        return false;
                    };
                };
                question.add_button("Save", button_look::PRIMARY, answer(unsaved_choice::SAVE));
                question.add_button("Don't Save", button_look::PLAIN, answer(unsaved_choice::DISCARD));
                question.add_button("Cancel", button_look::PLAIN, answer(unsaved_choice::CANCEL));
                (void) question.draw(dialog);
                break;
            }
            case dialog_kind::STOP_EXPORT: {
                if (context.export_cancel_flag() == nullptr) {
                    // The export ended by itself: nothing is left to ask. The action is dropped rather than carried
                    // out, so an editor nobody answered stays open with the export's result.
                    (void) resolve_export_question(context, false);
                    break;
                }
                question.add_text_line(
                  context.replacing_export() ? "Your previously exported game remains unchanged." :
                    "You will need to start a new export later."
                );
                const auto answer = [&](bool stop) {
                    return [&, stop] {
                        (void) resolve_export_question(context, stop);
                        return false;
                    };
                };
                question.add_button("Cancel Export", button_look::DESTRUCTIVE, answer(true));
                question.add_button("Keep Going", button_look::PLAIN, answer(false));
                (void) question.draw(dialog);
                break;
            }
            case dialog_kind::IMPORT_SETTINGS:
                draw_import_question(context, dialog);
                break;
            case dialog_kind::ABOUT: {
                const std::string adapter = support::gpu_adapter_name(context);
                const u16 port = protocol_port(context);
                question.set_title(std::format("Conjure {}", engine::engine_release_version_string()));
                question.begin_content_box();
                question.add_label_line("Build", CONJURE_CONFIGURATION_NAME);
                question.add_label_line("Graphics Card", adapter.empty() ? std::string_view("None") : adapter);
                question.add_label_line("AI Port", port != 0 ? std::to_string(port) : std::string("Off"));
                question.end_content_box();
                question.add_button("Close");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::MESSAGE: {
                if (mMissingRecent.empty()) {
                    question.set_title("Something Went Wrong");
                    question.set_title_icon(icons::FAILED);
                    question.add_text_line(support::message_line(mMessage));
                    question.add_button("Close", button_look::PRIMARY);
                    close = question.draw(dialog);
                    break;
                }
                question.set_title("Project Not Found");
                question.set_title_icon(icons::FAILED);
                question.add_text_line(std::format("There is no project called {} in this folder anymore:", mMessage));
                question.begin_content_box();
                question.add_text_line(string_builder().append_strong(support::native_path_text(mMissingRecent)));
                question.end_content_box();
                question.add_button("Remove from List", button_look::PRIMARY, [&] {
                    const auto removed = mStartScreen.remove_recent(context, mMissingRecent);
                    if (!removed) {
                        show_message(removed.get_error().message());
                    }
                    return removed.has_value();
                });
                question.add_button("Close");
                close = question.draw(dialog);
                break;
            }
            case dialog_kind::NONE:
                close = true;
                break;
        }
        if (close || mDialog != kind) {
            dialog.close();
        }
        return close;
    }
}
