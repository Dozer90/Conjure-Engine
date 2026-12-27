#include "conjure/editor/ui/editor_workspace.h"

#include "editor/core/script_build.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/asset_drop.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/path_text.h"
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
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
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
// menu's or an item's key is its label, so ids are the ones ImGui's BeginMenu and MenuItem gave the same labels
// (automation and tests activate them by id); a kit item that is disabled never presses, not even by id. Labels and
// titles are in sentence case ("Save scene as...", "Unsaved changes"), and a menu whose items are all disabled shows
// its title disabled (3.16.12). The global shortcuts are kit::shortcut's, on ImGui's global route. The file includes
// no ImGui (the kit-only rule, 3.16.7). The Assets menu's script items, the Entity menu's Attach script and Create
// prefab, their dialogs and the answers they wait for are editor_workspace_script_menus.cpp's.

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME = "assets://";

        // The kit keys of the dialogs' fields and of Open scene's list; a field's ImGui id is kit::field_id(key).
        constexpr std::string_view PATH_FIELD = "path";
        constexpr std::string_view FOLDER_FIELD = "folder";
        constexpr std::string_view NAME_FIELD = "name";
        constexpr std::string_view FILE_FIELD = "file";
        constexpr std::string_view INTO_FIELD = "into";
        constexpr std::string_view SCENE_KEY = "scene";
        constexpr std::string_view SCENE_LIST_KEY = "scenes";
        constexpr std::string_view STEPS_FIELD = "steps";
        constexpr std::string_view SIZE_FIELD = "size";

        /// <summary>
        /// A dialog's popup key, hashed in the workspace's id stack as an ImGui label is, and its title.
        /// </summary>
        struct dialog_text {
            std::string_view key = {};
            std::string_view title = {};
        };

        constexpr dialog_text SAVE_AS_DIALOG = {.key = "save_scene_as", .title = "Save scene as"};

        /// <summary>
        /// A path typed for a new folder or material: below the Assets panel's open folder, or below the top of
        /// assets:// when it starts with '/'. One with a scheme ("assets://...") stays as it is.
        /// </summary>
        [[nodiscard]] std::string below_open_folder(std::string_view folder, std::string_view path) {
            if (folder.empty() || path.find("://") != std::string_view::npos) {
                return std::string(path);
            }
            if (path.starts_with('/')) {
                path.remove_prefix(std::min(path.find_first_not_of('/'), path.size()));
                return std::string(path);
            }
            return std::format("{}/{}", folder, path);
        }

        // By dialog_kind: NONE, OPEN_PROJECT, NEW_PROJECT, OPEN_SCENE, IMPORT_ASSET, CREATE_FOLDER, CREATE_MATERIAL,
        // IMPORT_MUSIC, IMPORT_SOUND, NEW_SCRIPT, SCRIPT_ERRORS, ATTACH_SCRIPT, WHICH_SCRIPT, COPY_SCRIPT,
        // CREATE_PREFAB, UNSAVED_CHANGES, STOP_EXPORT, IMPORT_SETTINGS, ABOUT, UNDO_HISTORY, MESSAGE
        // (draw_dialogs asserts the count).
        constexpr std::array<dialog_text, 21> DIALOGS = {{
            {},
            {.key = "open_project", .title = "Open project"},
            {.key = "new_project", .title = "New project"},
            {.key = "open_scene", .title = "Open scene"},
            {.key = "import_asset", .title = "Import asset"},
            {.key = "new_folder", .title = "New folder"},
            {.key = "new_material", .title = "New material"},
            {.key = "new_music", .title = "New music"},
            {.key = "new_sound", .title = "New sound"},
            {.key = "new_script", .title = "New script"},
            {.key = "script_errors", .title = "Script errors"},
            {.key = "attach_script", .title = "Attach script"},
            {.key = "which_script", .title = "Which script?"},
            {.key = "copy_script", .title = "Copy this script into the project?"},
            {.key = "create_prefab", .title = "Create prefab"},
            {.key = "unsaved_changes", .title = "Unsaved changes"},
            {.key = "stop_export", .title = "Export running"},
            {.key = "import_settings", .title = "Import settings"},
            {.key = "about", .title = "About Conjure"},
            {.key = "undo_history", .title = "Undo history"},
            {.key = "message", .title = "Conjure"},
        }};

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

        // New scene and Quit run once the unsaved-changes prompt has been answered (guard_scene, perform), so they
        // carry discard: the user chose Discard there, or saved, and the commands refuse a dirty scene without it.
        constexpr menu_command NEW_SCENE_ITEM = {"scene.new", R"({"name":"Untitled","discard":true})"};
        constexpr menu_command SAVE_SCENE_ITEM = {"scene.save", "{}"};
        constexpr menu_command SAVE_PROJECT_ITEM = {"project.save", "{}"};
        constexpr menu_command LIST_SCENES_ITEM = {"project.list_scenes", "{}"};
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

        constexpr std::array<menu_command, 14> MENU_ITEMS = {
            NEW_SCENE_ITEM, SAVE_SCENE_ITEM, SAVE_PROJECT_ITEM, LIST_SCENES_ITEM, QUIT_ITEM, UNDO_ITEM, REDO_ITEM,
            CREATE_ENTITY_ITEM, FOCUS_ITEM, PLAY_ITEM, PAUSE_ITEM, RESUME_ITEM, STEP_ITEM, STOP_ITEM,
        };

        /// <summary>
        /// What Play does in a play state, one rule for F5 and the Play menu's Play, which the toolbar's Play toggle
        /// follows (it also pauses while playing; 04b 3.16.12): it starts the scene while editing and resumes a paused
        /// game. nullptr while playing, and while editing without a scene.
        /// </summary>
        [[nodiscard]] const menu_command *play_action(play_state state, bool hasScene) noexcept {
            if (state == play_state::PAUSED) {
                return &RESUME_ITEM;
            }
            if (state == play_state::EDITING && hasScene) {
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
        /// Why no other scene can be opened while a client's transaction is open: the commands say it for programs.
        /// </summary>
        [[nodiscard]] core::result<void> grouped_change_open() {
            return core::make_error(
              core::error_code::INVALID_STATE,
              "A connected program is in the middle of a grouped change. Try again when it is done."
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
                const core::result<void> opened = context.undo().has_open_transaction() ?
                  grouped_change_open() : open();
                if (!opened.has_value()) {
                    context.imports().refuse_action(opened.get_error().message());
                }
            };
            (void) imports.wait_for("Importing assets before opening the scene", *scene, open_late);
            return core::result<void>::success();
        }

        [[nodiscard]] std::string_view without_assets_scheme(std::string_view path) noexcept {
            if (core::str::starts_with(path, EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME)) {
                path.remove_prefix(EDITOR_WORKSPACE_MENUS_ASSETS_SCHEME.size());
            }
            return path;
        }

        /// <summary>
        /// The scene's name as the title area shows it: its file name without folders or the assets:// scheme, the
        /// scene's own name while it has no file, "Untitled" while that is empty too.
        /// </summary>
        [[nodiscard]] std::string_view scene_title(editor_context &context) {
            const std::string_view path = without_assets_scheme(context.scene_path());
            if (!path.empty()) {
                const usize slash = path.find_last_of('/');
                return slash == std::string_view::npos ? path : path.substr(slash + 1);
            }
            const std::string_view name = context.scene().name();
            return name.empty() ? std::string_view("Untitled") : name;
        }

        /// <summary>
        /// One passive text of the title area under its key, vertically centred on the menu bar's band at 'x'; returns
        /// the x after it.
        /// </summary>
        f32 title_text(std::string_view key, std::string_view text, kit::colour_token colour, f32 x, f32 top) {
            const kit::kit_context &kit = kit::require_kit();
            const kit::label_props props = {.text = text, .role = kit::type_role::CONTROL, .colour = colour};
            const math::vec2 size = kit::measure(props, kit.metrics(), kit.tokens());
            const f32 y = kit::centre_in(top, kit.tokens().px(kit::metric::MENU_BAR), size.y);
            const kit::widget_options options = {
              .kind = kit::widget_kind::LABEL, .interactive = false, .focusable = false,
            };
            kit::widget_scope scope(key, kit::rect::at(math::vec2(x, y), size), options);
            kit::draw(scope, props);
            return x + size.x;
        }

        /// <summary>
        /// The menu bar's title area after the menus, as the board's title row (04_editor.md 3.14): the project's name
        /// (muted), "/" (faint) and the scene's file name (strong), GAP_HEADER apart, then, only while the open scene
        /// has unsaved changes, a 7 px play-tone dot GAP_ROW after the name, with the tooltip "Unsaved changes" and no
        /// text beside it (editor UX round 2, the owner's 2026-12-09 decision: the status bar's scene text is gone).
        /// Nothing without a project; the project's name alone without a scene.
        /// </summary>
        void draw_title_area(editor_context &context) {
            const engine::project *project = context.project();
            if (project == nullptr) {
                return;
            }
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            // The menus' cursor: the bar's top, after the last title and its gap.
            const math::vec2 cursor = kit::layout_cursor();
            const f32 top = cursor.y;
            const f32 gap = tokens.px(kit::metric::GAP_HEADER);
            f32 x = cursor.x + tokens.px(kit::metric::GAP_TOOLBAR);
            const std::string_view name = project->description().name;
            x = title_text(editor_workspace::TITLE_PROJECT_KEY, name, kit::colour_token::MUTED, x, top) + gap;
            if (!context.has_scene()) {
                return;
            }
            x = title_text(editor_workspace::TITLE_DIVIDER_KEY, "/", kit::colour_token::FAINT, x, top) + gap;
            x = title_text(editor_workspace::TITLE_SCENE_KEY, scene_title(context), kit::colour_token::STRONG, x, top);
            if (!context.scene_dirty()) {
                return;
            }
            const kit::dot_props dot = {.colour = kit::colour_token::PLAY, .diameter = kit::metric::STATUS_DOT};
            const math::vec2 size = kit::measure(dot, kit.metrics(), tokens);
            const f32 y = kit::centre_in(top, tokens.px(kit::metric::MENU_BAR), size.y);
            const kit::rect bounds = kit::rect::at(math::vec2(x + tokens.px(kit::metric::GAP_ROW), y), size);
            {
                // Passive but hovered, so its tooltip names what it marks.
                const kit::widget_options options = {
                  .kind = kit::widget_kind::DOT, .interactive = false, .focusable = false,
                };
                kit::widget_scope scope(editor_workspace::TITLE_UNSAVED_KEY, bounds, options);
                kit::draw(scope, dot);
            }
            (void) kit::tooltip(editor_workspace::TITLE_UNSAVED_TIP);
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
        /// A dialog's field for a path under assets://: a labelled field in MONO across the dialog. 'takeFocus' starts
        /// its edit (the dialog's first field, as the dialog appears).
        /// </summary>
        void path_field(
          std::string_view key,
          std::string_view label,
          std::string &value,
          std::string_view hint,
          bool takeFocus = false
        ) {
            (void) support::labelled_field(key, label, value, hint, kit::type_role::MONO, takeFocus);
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
        /// A dialog's field for a file or folder anywhere on the computer: path_field with a "..." button after it,
        /// which chooses one with the system's dialog (kit::path_field). A path chosen there only fills the field.
        /// </summary>
        void system_path_field(
          std::string_view key,
          std::string_view label,
          std::string &value,
          std::string_view hint,
          kit::path_kind kind,
          bool takeFocus = false,
          const file_type &files = {}
        ) {
            kit::label({.text = label, .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED});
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
        /// A whole number across the dialog's width under its label, as support::labelled_field draws a text. Only a
        /// drag stops at the ends of the range: a typed number stays as it is, marked while it is outside, for the
        /// dialog to say so.
        /// </summary>
        kit::edit_result number_row(
          std::string_view key,
          std::string_view label,
          i64 &value,
          i64 minimum,
          i64 maximum,
          kit::number_field_props props
        ) {
            kit::label({.text = label, .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED});
            props.decimals = 0;
            props.height = kit::field_height::REGULAR;
            if (value < minimum || value > maximum) {
                props.marks = kit::field_mark_flags::INVALID;
            }
            const i64 before = value;
            const kit::edit_result edited = kit::number_field(key, value, props);
            if (value != before && !edited.committed) {
                value = std::clamp(value, minimum, maximum);
            }
            return edited;
        }

        /// <summary>
        /// The props of a workspace dialog: its title, and at least DIALOG_WIDTH wide (Script errors grows with its
        /// list's widest line from there).
        /// </summary>
        [[nodiscard]] kit::dialog_props dialog_props_of(const dialog_text &text) noexcept {
            return kit::dialog_props{.title = text.title, .minWidth = support::DIALOG_WIDTH};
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
        fire_menu_item(context, SAVE_SCENE_ITEM);
    }

    void editor_workspace::request_save_scene_as(editor_context &context) {
        // A second request while the dialog is up (Ctrl+S in the dialog) must not reset what the user typed.
        if (!context.has_scene() || !context.play().is_editing() || mSaveAsPending) {
            return;
        }
        const std::string_view name = context.scene().name();
        if (!context.scene_path().empty()) {
            mSaveAsPath = context.scene_path();
        } else if (name.empty()) {
            mSaveAsPath = "scenes/untitled";
        } else {
            mSaveAsPath = std::format("scenes/{}", name);
        }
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
            mSaveAsError = support::error_text(saved.get_error());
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
        action.emptyScene = mEmptyScene;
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
        auto *assets = dynamic_cast<asset_browser_panel *>(find_panel(asset_browser_panel::REGISTRY_NAME));
        if (assets == nullptr) {
            return;
        }
        const auto request = assets->take_properties_request();
        if (!request.has_value()) {
            return;
        }
        const auto id = core::uuid::parse(request->uuid);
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

    void editor_workspace::request_quit(editor_context &context) {
        const core::result<void> done = guard_action(context, pending_action(pending_kind::QUIT));
        if (!done.has_value()) {
            show_message(done.get_error().message());
        }
    }

    bool editor_workspace::request_close(editor_context &context) {
        if (mPending.has_value() || mSaveAsPending) {
            // A question is up already: the user answers it first.
            return true;
        }
        const bool isUnsaved = context.has_scene() && context.scene_dirty();
        if (!isUnsaved && context.export_cancel_flag() == nullptr) {
            auto *properties = workspace_properties(*this);
            if (properties == nullptr || properties->close_question(context).empty()) {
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
                mDialogProblem = "The Save scene as dialog cannot open now. Choose Discard or Cancel.";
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
                mDialogProblem = saved.get_error().message();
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
        const bool replacesScene = action.kind == pending_kind::OPEN_SCENE || action.kind == pending_kind::NEW_SCENE;
        if (replacesScene && context.undo().has_open_transaction()) {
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
            if (auto *properties = workspace_properties(*this); properties != nullptr) {
                std::string question = properties->close_question(context);
                if (!question.empty()) {
                    mPending = std::move(action);
                    open_dialog(context, dialog_kind::IMPORT_SETTINGS);
                    mDialogField = std::move(question);
                    return core::result<void>::success();
                }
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
            (action.kind == pending_kind::QUIT || !context.trust_prompt().has_value())) {
            if (auto *properties = workspace_properties(*this); properties != nullptr) {
                properties->discard_all();
            }
        }
        return done;
    }

    bool editor_workspace::ends_engine(pending_kind trigger) noexcept {
        switch (trigger) {
            case pending_kind::OPEN_PROJECT:
            case pending_kind::CREATE_PROJECT:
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
                return project_flow::open_project(context, support::path_from_utf8(action.path));
            case pending_kind::CREATE_PROJECT:
                return project_flow::create_project(
                  context, support::path_from_utf8(action.path), action.name, action.emptyScene
                );
            case pending_kind::OPEN_SCENE:
                return open_scene_once_imported(context, action.path, mSceneToAskAgain);
            case pending_kind::NEW_SCENE:
                return run_menu_item(context, NEW_SCENE_ITEM);
            case pending_kind::QUIT:
                return run_menu_item(context, QUIT_ITEM);
        }
        return core::result<void>::success();
    }

    editor_workspace::pending_action::pending_action(pending_kind trigger) : kind(trigger) {}

    std::string_view editor_workspace::unsaved_prompt_action(pending_kind trigger) noexcept {
        // The owner's ruling of 2026-12-10: the question ends with what the person asked for, a lower-case gerund
        // phrase per trigger. No default and no fallback: a trigger added without its phrase does not compile.
        switch (trigger) {
            case pending_kind::OPEN_PROJECT:
                return "opening another project";
            case pending_kind::CREATE_PROJECT:
                return "creating a new project";
            case pending_kind::OPEN_SCENE:
                return "loading the new scene";
            case pending_kind::NEW_SCENE:
                return "creating a new scene";
            case pending_kind::QUIT:
                return "quitting";
        }
        CONJURE_UNREACHABLE();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Shortcuts and Save scene as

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
        if (redoPressed && context.undo().can_redo() && !undoFrozen) {
            fire_menu_item(context, REDO_ITEM);
        }
        const auto *game = dynamic_cast<const game_panel *>(find_panel("game"));
        const bool gameKeys = game != nullptr && game->is_open() && game->routes_keyboard_to_game();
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
        const menu_command *play = play_action(state, hasScene);
        if (playPressed && play != nullptr) {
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
        if (!mSaveAsPending || !context.has_scene()) {
            if (mSaveAsPending) {
                mPending.reset();
            }
            mSaveAsPending = false;
            dialog.close();
            return;
        }
        // True of a pre-filled path that ends in .scene.json and of one typed without it (the real-window run: "is
        // added" was untrue of the first).
        support::hint_line(SAVE_AS_HINT);
        path_field(PATH_FIELD, "Path", mSaveAsPath, {}, dialog.appearing());
        support::problem_line(mSaveAsError);
        switch (dialog.buttons({.confirm = "Save", .cancel = "Cancel"})) {
            case kit::dialog_choice::CONFIRM:
                if (save_scene_as(context, mSaveAsPath)) {
                    dialog.close();
                }
                break;
            case kit::dialog_choice::CANCEL:
                // Cancelling the save also cancels what the unsaved-changes prompt held for it.
                mSaveAsPending = false;
                mPending.reset();
                dialog.close();
                break;
            case kit::dialog_choice::ALTERNATIVE:
            case kit::dialog_choice::NONE:
                break;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Menu bar

    void editor_workspace::draw_menu_bar(editor_context &context) {
        // Read the last panel draw before an opening menu can take its focus. Keep it through the popup.
        if (!kit::any_popup_open()) {
            const auto *properties = workspace_properties(*this);
            mPropertiesFocused = properties != nullptr && properties->focused();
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
        draw_title_area(context);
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
            return;
        }
        if (item("New project...", {}, canSwitch)) {
            open_dialog(context, dialog_kind::NEW_PROJECT);
        }
        if (item("Open project...", {}, canSwitch)) {
            open_dialog(context, dialog_kind::OPEN_PROJECT);
        }
        const kit::menu_props recentProps = {.label = "Recent projects", .enabled = canReopen};
        if (const kit::menu projects("Recent projects", recentProps); projects.open()) {
            for (usize index = 0; index < recent.size(); ++index) {
                const std::string root = support::utf8_from_path(recent[index].root);
                const std::string &name = recent[index].name.empty() ? root : recent[index].name;
                // Under its index, with the folder as its detail: two projects may share a name.
                const kit::id_scope entry(static_cast<u64>(index));
                if (recent_project_item(name, root)) {
                    const core::result<void> opened = request_open_project(context, root);
                    if (!opened.has_value()) {
                        show_message(opened.get_error().message());
                    }
                }
            }
        }
        kit::menu_separator();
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
        if (item("Export...", {}, hasProject)) {
            (void) open_panel("export");
        }
        kit::menu_separator();
        if (item("Quit")) {
            request_quit(context);
        }
    }

    void editor_workspace::undo_from_workspace(editor_context &context) {
        auto *properties = workspace_properties(*this);
        if (properties != nullptr && properties->undo_focused(context, mPropertiesFocused)) {
            return;
        }
        if (context.undo().can_undo() && !context.undo().frozen()) {
            fire_menu_item(context, UNDO_ITEM);
        }
    }

    void editor_workspace::draw_edit_menu(editor_context &context) {
        const bool undoFrozen = context.undo().frozen();
        const auto *properties = workspace_properties(*this);
        const bool localUndo = mPropertiesFocused && properties != nullptr && properties->can_undo_waiting(context);
        const bool canUndo = localUndo || (context.undo().can_undo() && !undoFrozen);
        const bool canRedo = context.undo().can_redo() && !undoFrozen;
        const bool hasScene = context.has_scene();
        const bool canDelete = hasScene && !context.selection().empty();
        // Per-user preferences (3.15) are no project's, so they stay available on the start screen, and with them the
        // title.
        const bool anyItem = any_enabled({canUndo, canRedo, hasScene, canDelete, true});
        const kit::menu menu("Edit", {.label = "Edit", .enabled = anyItem});
        if (!menu.open()) {
            return;
        }
        if (item("Undo", "Ctrl+Z", canUndo)) {
            undo_from_workspace(context);
        }
        if (item("Redo", "Ctrl+Y", canRedo)) {
            fire_menu_item(context, REDO_ITEM);
        }
        kit::menu_separator();
        if (item("Create entity", {}, hasScene) && entity_menu::create(context)) {
            reveal_created(context);
        }
        if (item("Delete selection", "Del", canDelete)) {
            destroy_selection(context);
        }
        kit::menu_separator();
        if (const kit::menu preferences("Preferences", {.label = "Preferences"}); preferences.open()) {
            if (item("Themes...")) {
                (void) open_panel(theme_editor_panel::REGISTRY_NAME);
            }
            // The code font's ligatures (04b 3.16.2): editor.preferences.set from the UI client, as Themes... chooses
            // a theme with editor.theme.set. It switches them at once and saves the choice.
            const bool ligatures = context.user_settings().codeLigatures;
            if (kit::menu_item("Code ligatures", {.label = "Code ligatures", .checked = ligatures})) {
                core::json::document args = core::json::object({{"codeLigatures", !ligatures}});
                support::fire_command(context, "editor.preferences.set", std::move(args));
            }
            // What a box drawn in the Scene view selects (#381).
            if (const kit::menu box("Box selection", {.label = "Box selection"}); box.open()) {
                struct style_item {
                    box_selection style = box_selection::ENCOMPASS;
                    std::string_view label = {};
                    std::string_view tip = {};
                };
                constexpr std::array<style_item, 3> STYLES = {{
                  {box_selection::INTERSECT, "Intersect", "Selects what the box touches, but not what fills all of it"},
                  {box_selection::ORIGIN, "Origin", "Selects what has its origin in the box"},
                  {box_selection::ENCOMPASS, "Encompass", "Selects what lies in the box whole"},
                }};
                const box_selection chosen = context.user_settings().boxSelection;
                for (const style_item &entry : STYLES) {
                    if (kit::menu_item(entry.label, {.label = entry.label, .checked = entry.style == chosen})) {
                        core::json::document args = core::json::object({{"boxSelection", to_string(entry.style)}});
                        support::fire_command(context, "editor.preferences.set", std::move(args));
                    }
                    (void) kit::tooltip(entry.tip);
                }
            }
            if (item("Undo history...")) {
                open_dialog(context, dialog_kind::UNDO_HISTORY);
            }
            // Where the question's Don't show this again is taken back.
            constexpr std::string_view WARN_ITEM = "Warn before changes that can't be undone";
            const bool warns = context.user_settings().warnUnrecorded;
            if (kit::menu_item(WARN_ITEM, {.label = WARN_ITEM, .checked = warns})) {
                core::json::document args = core::json::object({{"warnUnrecorded", !warns}});
                support::fire_command(context, "editor.preferences.set", std::move(args));
            }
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
        // Every item acts on the scene: without one, the menu is disabled (Attach script and Create prefab included).
        const bool hasScene = context.has_scene();
        const bool selected = hasScene && !context.selection().empty();
        const kit::menu menu("Entity", {.label = "Entity", .enabled = any_enabled({hasScene, selected})});
        if (!menu.open()) {
            return;
        }
        const core::uuid primary = context.selection().primary();
        if (item("Create empty", {}, hasScene) && entity_menu::create(context)) {
            reveal_created(context);
        }
        if (item("Create child", {}, hasScene && !primary.is_null()) && entity_menu::create(context, primary)) {
            reveal_created(context);
        }
        if (hasScene && entity_menu::draw_kinds(context)) {
            reveal_created(context);
        }
        if (item("Duplicate", "Ctrl+D", selected) && entity_menu::duplicate(context)) {
            reveal_created(context);
        }
        if (item("Delete", "Del", selected)) {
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
        // Play is disabled while it has nothing to do; without a scene to play, every item is, and so the title.
        const menu_command *play = play_action(state, context.has_scene());
        const bool playing = state == play_state::PLAYING;
        const bool paused = state == play_state::PAUSED;
        const bool stoppable = state != play_state::EDITING;
        const bool anyItem = any_enabled({play != nullptr, playing, paused, stoppable});
        const kit::menu menu("Play", {.label = "Play", .enabled = anyItem});
        if (!menu.open()) {
            return;
        }
        if (item("Play", "F5", play != nullptr) && play != nullptr) {
            fire_menu_item(context, *play);
        }
        if (item("Pause", {}, playing)) {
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
            editor_panel *instance = find_panel(descriptor.name);
            const bool open = instance != nullptr && instance->is_open();
            const kit::menu_item_props props = {.label = descriptor.title, .checked = open, .enabled = hasProject};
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

    void editor_workspace::open_dialog(editor_context &context, dialog_kind kind) {
        mDialog = kind;
        mDialogOpenRequested = true;
        mDialogProblem.clear();
        mDialogField.clear();
        mDialogSecondField.clear();
        mEmptyScene = false;
        if (kind == dialog_kind::NEW_SCRIPT) {
            mScriptTemplate = 0;
        }
        if (kind == dialog_kind::UNDO_HISTORY) {
            mUndoStepsField = i64{context.user_settings().undoSteps};
            mUndoSizeField = i64{context.user_settings().undoSizeMib};
            mUndoRefusedField = {};
        }
        if (kind == dialog_kind::ATTACH_SCRIPT || kind == dialog_kind::CREATE_PREFAB) {
            prepare_entity_dialog(context, kind);
        }
        if (kind == dialog_kind::NEW_PROJECT && context.project() != nullptr) {
            // Next to the open project is the likeliest place for another one.
            mDialogSecondField = support::utf8_from_path(context.project()->root_directory().parent_path());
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
        if (!mPending.has_value() || properties == nullptr) {
            mPending.reset();
            mDialog = dialog_kind::NONE;
            return;
        }
        if (mPending->imports == import_step::ASK) {
            support::paragraph(mDialogField, kit::type_role::BODY, kit::colour_token::BODY_TEXT);
            switch (dialog.buttons({.confirm = "Apply", .alternative = "Discard", .cancel = "Cancel"})) {
                case kit::dialog_choice::CONFIRM:
                    mPending->imports = import_step::SHOW_PROGRESS;
                    return;
                case kit::dialog_choice::ALTERNATIVE:
                    mPending->imports = import_step::DISCARD;
                    break;
                case kit::dialog_choice::CANCEL:
                    mPending.reset();
                    mDialog = dialog_kind::NONE;
                    return;
                case kit::dialog_choice::NONE:
                    return;
            }
        }
        if (mPending->imports == import_step::SHOW_PROGRESS) {
            support::paragraph(properties->apply_progress(context), kit::type_role::BODY, kit::colour_token::BODY_TEXT);
            mPending->imports = import_step::APPLY;
            return;
        }
        pending_action action = *std::exchange(mPending, std::nullopt);
        mDialog = dialog_kind::NONE;
        if (action.imports == import_step::APPLY && !properties->apply_all(context)) {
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
        switch (kind) {
            case dialog_kind::OPEN_PROJECT: {
                support::hint_line("The project's folder, the one that holds project.json.");
                const std::string_view hint = "full path of the project folder";
                system_path_field(FOLDER_FIELD, "Folder", mDialogField, hint, kit::path_kind::PICK_FOLDER, appearing);
                support::problem_line(mDialogProblem);
                const kit::dialog_choice choice = dialog.buttons({.confirm = "Open", .cancel = "Cancel"});
                if (choice == kit::dialog_choice::CONFIRM) {
                    close = support::succeeded(request_open_project(context, mDialogField), mDialogProblem);
                } else {
                    close = choice == kit::dialog_choice::CANCEL;
                }
                break;
            }
            case dialog_kind::NEW_PROJECT: {
                const kit::type_role body = kit::type_role::BODY;
                (void) support::labelled_field(NAME_FIELD, "Name", mDialogField, "My Game", body, appearing);
                const std::string_view hint = "folder to create it in";
                system_path_field(FOLDER_FIELD, "Folder", mDialogSecondField, hint, kit::path_kind::PICK_FOLDER);
                support::hint_line("The project gets a folder of its own, named after it, inside that folder.");
                project_flow::choose_scene(mEmptyScene);
                support::problem_line(mDialogProblem);
                const kit::dialog_choice choice = dialog.buttons({.confirm = "Create", .cancel = "Cancel"});
                if (choice == kit::dialog_choice::CONFIRM) {
                    const core::result<void> created = request_create_project(
                      context,
                      mDialogSecondField,
                      mDialogField
                    );
                    close = support::succeeded(created, mDialogProblem);
                } else {
                    close = choice == kit::dialog_choice::CANCEL;
                }
                break;
            }
            case dialog_kind::OPEN_SCENE: {
                const bool hasScenes = !mSceneList.empty();
                if (!hasScenes) {
                    support::hint_line("This project has no scene yet: File > New scene makes one.");
                } else {
                    mSceneChoice = std::min(mSceneChoice, mSceneList.size() - 1);
                    // The scene to open, chosen from the project's scenes in a list under the field.
                    kit::label({.text = "Scene", .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED});
                    const kit::dropdown_props props = {
                      .value = without_assets_scheme(mSceneList[mSceneChoice]),
                      .look = kit::dropdown_look::FIELD,
                      .open = kit::is_popup_open(SCENE_LIST_KEY),
                      .fill = true,
                    };
                    if (kit::dropdown(SCENE_KEY, props)) {
                        kit::open_popup(SCENE_LIST_KEY);
                    }
                    std::vector<kit::list_row> rows = {};
                    rows.reserve(mSceneList.size());
                    for (const std::string &scene : mSceneList) {
                        rows.push_back(kit::list_row{.text = without_assets_scheme(scene)});
                    }
                    if (const std::optional<usize> chosen = kit::popup_list(SCENE_LIST_KEY, rows); chosen.has_value()) {
                        mSceneChoice = *chosen;
                    }
                }
                support::problem_line(mDialogProblem);
                const kit::dialog_choice choice = dialog.buttons({
                  .confirm = "Open",
                  .cancel = "Cancel",
                  .confirmEnabled = hasScenes,
                });
                if (choice == kit::dialog_choice::CONFIRM && hasScenes) {
                    const core::result<void> opened = request_open_scene(context, mSceneList[mSceneChoice]);
                    close = support::succeeded(opened, mDialogProblem);
                } else {
                    close = choice == kit::dialog_choice::CANCEL;
                }
                break;
            }
            case dialog_kind::IMPORT_ASSET:
            case dialog_kind::IMPORT_MUSIC:
            case dialog_kind::IMPORT_SOUND: {
                const bool audio = kind != dialog_kind::IMPORT_ASSET;
                const std::string_view fileHint = "file to import (full path, or relative to assets://)";
                system_path_field(
                  FILE_FIELD,
                  "File",
                  mDialogField,
                  fileHint,
                  kit::path_kind::OPEN_FILE,
                  appearing,
                  audio ? AUDIO_FILES : file_type{}
                );
                // Left empty, the file goes to the Assets panel's open folder, which the hint names.
                const std::string openFolder = open_assets_folder(context);
                const std::string intoHint = openFolder.empty() ? std::string("folder under assets:// (optional)") :
                  std::format("{} (the open folder); / for the top of assets", openFolder);
                path_field(INTO_FIELD, "Into", mDialogSecondField, intoHint);
                support::problem_line(mDialogProblem);
                const kit::dialog_choice choice = dialog.buttons({.confirm = "Import", .cancel = "Cancel"});
                if (choice != kit::dialog_choice::CONFIRM) {
                    close = choice == kit::dialog_choice::CANCEL;
                    break;
                }
                const std::string_view source = support::trim_path_text(mDialogField);
                if (source.empty()) {
                    mDialogProblem = "Enter the file to import.";
                    break;
                }
                if (audio && !is_audio_file(source)) {
                    mDialogProblem = "Choose an audio file: .wav, .ogg, .mp3 or .flac.";
                    break;
                }
                const std::string spelledSource = spelled_asset_path(context, source);
                core::json::document args = core::json::object({{"source", std::string_view(spelledSource)}});
                if (audio) {
                    const std::string_view chosen = kind == dialog_kind::IMPORT_MUSIC ? "music" : "sound";
                    args.set("options", core::json::object({{"kind", chosen}}));
                }
                std::string_view folder = support::trim_path_text(mDialogSecondField);
                const bool folderTyped = !folder.empty();
                while (!folder.empty() && (folder.back() == '/' || folder.back() == '\\')) {
                    folder.remove_suffix(1);
                }
                if (!folder.empty()) {
                    // asset.import's destination is the copied file's own path: the file keeps its name there.
                    const std::string name = support::utf8_from_path(support::path_from_utf8(source).filename());
                    args.set("destination", spelled_asset_path(context, std::format("{}/{}", folder, name)));
                } else if (!folderTyped) {
                    const std::optional<std::string> to = import_destination(context, source, openFolder);
                    if (to.has_value()) {
                        args.set("destination", std::string_view(*to));
                    }
                }
                const core::result<void> imported = support::run_status(context, "asset.import", std::move(args));
                close = support::succeeded(imported, mDialogProblem);
                break;
            }
            case dialog_kind::CREATE_FOLDER:
            case dialog_kind::CREATE_MATERIAL: {
                const bool folder = kind == dialog_kind::CREATE_FOLDER;
                const std::string_view hint = folder ? "folder under assets://, such as textures/ui" :
                  "materials/stone.cmat";
                path_field(PATH_FIELD, "Path", mDialogField, hint, appearing);
                const std::string openFolder = open_assets_folder(context);
                if (!openFolder.empty()) {
                    support::hint_line(
                      std::format("In {}, the open folder. Start with / for the top of assets.", openFolder)
                    );
                }
                support::problem_line(mDialogProblem);
                const kit::dialog_choice choice = dialog.buttons({.confirm = "Create", .cancel = "Cancel"});
                if (choice != kit::dialog_choice::CONFIRM) {
                    close = choice == kit::dialog_choice::CANCEL;
                    break;
                }
                const std::string_view path = support::trim_path_text(mDialogField);
                if (path.empty()) {
                    mDialogProblem = "Enter a path under assets://.";
                    break;
                }
                const std::string_view command = folder ? "asset.create_folder" : "asset.create_material";
                const std::string target = spelled_asset_path(context, below_open_folder(openFolder, path));
                core::json::document args = core::json::object({{"path", std::string_view(target)}});
                const core::result<void> created = support::run_status(context, command, std::move(args));
                close = support::succeeded(created, mDialogProblem);
                break;
            }
            case dialog_kind::NEW_SCRIPT:
                close = draw_new_script_dialog(context, dialog, appearing);
                break;
            case dialog_kind::SCRIPT_ERRORS:
                close = draw_script_errors_dialog(context, dialog);
                break;
            case dialog_kind::ATTACH_SCRIPT:
                close = draw_attach_script_dialog(context, dialog);
                break;
            case dialog_kind::WHICH_SCRIPT:
            case dialog_kind::COPY_SCRIPT:
                close = draw_locate_dialog(context, dialog);
                break;
            case dialog_kind::CREATE_PREFAB:
                close = draw_create_prefab_dialog(context, dialog, appearing);
                break;
            case dialog_kind::UNSAVED_CHANGES: {
                if (!mPending.has_value()) {
                    // The prompt opens with its action and goes with it: with nothing held there is nothing to ask.
                    close = true;
                    break;
                }
                std::string_view scene = without_assets_scheme(context.scene_path());
                if (scene.empty()) {
                    scene = context.has_scene() ? context.scene().name() : std::string_view();
                }
                // The owner's wording (2026-12-10), ending with what the person asked for.
                const std::string question = std::format(
                  "The scene '{}' has unsaved changes. Do you wish to save before {}?",
                  scene.empty() ? std::string_view("Untitled") : scene,
                  unsaved_prompt_action(mPending->kind)
                );
                support::paragraph(question, kit::type_role::BODY, kit::colour_token::BODY_TEXT);
                support::problem_line(mDialogProblem);
                // resolve_unsaved_prompt ends the dialog (mDialog moves on), which closes the popup below; a failed
                // save keeps it up with the reason.
                switch (dialog.buttons({.confirm = "Save", .alternative = "Discard", .cancel = "Cancel"})) {
                    case kit::dialog_choice::CONFIRM:
                        (void) resolve_unsaved_prompt(context, unsaved_choice::SAVE);
                        break;
                    case kit::dialog_choice::ALTERNATIVE:
                        (void) resolve_unsaved_prompt(context, unsaved_choice::DISCARD);
                        break;
                    case kit::dialog_choice::CANCEL:
                        (void) resolve_unsaved_prompt(context, unsaved_choice::CANCEL);
                        break;
                    case kit::dialog_choice::NONE:
                        break;
                }
                break;
            }
            case dialog_kind::STOP_EXPORT: {
                if (context.export_cancel_flag() == nullptr) {
                    // The export ended by itself: nothing is left to ask. The action is dropped rather than carried
                    // out, so an editor nobody answered stays open with the export's result.
                    (void) resolve_export_question(context, false);
                    break;
                }
                support::paragraph(
                  "An export is running. Stop it?",
                  kit::type_role::BODY,
                  kit::colour_token::BODY_TEXT
                );
                // Destructive: the keyboard starts on Keep going, and Enter alone never stops an export.
                switch (dialog.buttons({.confirm = "Stop export", .cancel = "Keep going", .destructive = true})) {
                    case kit::dialog_choice::CONFIRM:
                        (void) resolve_export_question(context, true);
                        break;
                    case kit::dialog_choice::CANCEL:
                        (void) resolve_export_question(context, false);
                        break;
                    case kit::dialog_choice::ALTERNATIVE:
                    case kit::dialog_choice::NONE:
                        break;
                }
                break;
            }
            case dialog_kind::IMPORT_SETTINGS:
                draw_import_question(context, dialog);
                break;
            case dialog_kind::ABOUT: {
                const std::string adapter = support::gpu_adapter_name(context);
                const u16 port = protocol_port(context);
                const std::string version = std::format("Conjure {}", engine::engine_release_version_string());
                const std::string build = std::format("Build configuration: {}", CONJURE_CONFIGURATION_NAME);
                const std::string gpu = std::format("GPU: {}", adapter.empty() ? "none (no renderer)" : adapter);
                const std::string protocol = port != 0 ? std::format("AI protocol: port {} (127.0.0.1)", port) :
                  std::string("AI protocol: off");
                kit::label({.text = version, .role = kit::type_role::BODY, .colour = kit::colour_token::STRONG});
                kit::label({.text = build});
                kit::label({.text = gpu});
                kit::label({.text = protocol});
                close = dialog.buttons({.confirm = "Close"}) != kit::dialog_choice::NONE;
                break;
            }
            case dialog_kind::UNDO_HISTORY: {
                close = draw_undo_history(context, dialog);
                break;
            }
            case dialog_kind::MESSAGE: {
                support::paragraph(mMessage, kit::type_role::BODY, kit::colour_token::BODY_TEXT);
                close = dialog.buttons({.confirm = "OK"}) != kit::dialog_choice::NONE;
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

    bool editor_workspace::draw_undo_history(editor_context &context, kit::modal_dialog &dialog) {
        const auto take_edit = [this](std::string_view field, const kit::edit_result &edited, std::string_view range) {
            if (edited.refused) {
                mUndoRefusedField = field;
                mDialogProblem = range;
            } else if (edited.committed && (mUndoRefusedField.empty() || mUndoRefusedField == field)) {
                mUndoRefusedField = {};
                mDialogProblem.clear();
            }
        };
        const std::string stepsRange = std::format(
          "Steps takes a whole number from {} to {}.", MIN_UNDO_STEPS, MAX_UNDO_STEPS
        );
        const std::string sizeRange = std::format(
          "Size takes a whole number of MiB from {} to {}.", MIN_UNDO_SIZE_MIB, MAX_UNDO_SIZE_MIB
        );
        take_edit(
          STEPS_FIELD,
          number_row(STEPS_FIELD, "Steps", mUndoStepsField, MIN_UNDO_STEPS, MAX_UNDO_STEPS, {.speed = 1.0}),
          stepsRange
        );
        support::hint_line(std::format(
          "The most changes you can undo, from {} to {}. When the history is full, each new change drops the oldest "
          "step.",
          MIN_UNDO_STEPS,
          MAX_UNDO_STEPS
        ));
        take_edit(
          SIZE_FIELD,
          number_row(
            SIZE_FIELD, "Size", mUndoSizeField, MIN_UNDO_SIZE_MIB, MAX_UNDO_SIZE_MIB, {.speed = 16.0, .unit = "MiB"}
          ),
          sizeRange
        );
        support::hint_line(std::format(
          "The most space the undo history may use, from {} to {} MiB, in memory (at most 256 MiB of it) and on disk "
          "together. Files over 1 MiB that you replace or delete are kept in the project's .conjure/undo folder while "
          "the editor runs.",
          MIN_UNDO_SIZE_MIB,
          MAX_UNDO_SIZE_MIB
        ));
        support::hint_line(
          "A change that needs more room drops as many of the oldest steps as it takes; one that cannot fit at all "
          "asks first. A lower limit drops the oldest steps at once."
        );
        support::problem_line(mDialogProblem);
        const kit::dialog_choice choice = dialog.buttons({.confirm = "Apply", .cancel = "Cancel"});
        if (choice != kit::dialog_choice::CONFIRM) {
            return choice == kit::dialog_choice::CANCEL;
        }
        // The Enter or the click that ends an edit is the one that applies, so what the field did not take is told
        // here, once: the number it shows again is applied by the next Apply.
        if (!std::exchange(mUndoRefusedField, {}).empty()) {
            return false;
        }
        if (mUndoStepsField < i64{MIN_UNDO_STEPS} || mUndoStepsField > i64{MAX_UNDO_STEPS}) {
            mDialogProblem = stepsRange;
            return false;
        }
        if (mUndoSizeField < i64{MIN_UNDO_SIZE_MIB} || mUndoSizeField > i64{MAX_UNDO_SIZE_MIB}) {
            mDialogProblem = sizeRange;
            return false;
        }
        // Only what was changed: the settings file is shared, and another editor may have written the other limit.
        core::json::document args = core::json::document::object();
        if (mUndoStepsField != i64{context.user_settings().undoSteps}) {
            args.set("undoSteps", mUndoStepsField);
        }
        if (mUndoSizeField != i64{context.user_settings().undoSizeMib}) {
            args.set("undoSizeMib", mUndoSizeField);
        }
        if (args.root().size() == 0) {
            return true;
        }
        return support::succeeded(
          support::run_status(context, "editor.preferences.set", std::move(args)), mDialogProblem
        );
    }
}
