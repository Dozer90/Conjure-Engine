#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Theme editor (docs/design/04_editor.md 3.15), opened from Edit > Preferences > Themes: a closed-by-default
// panel drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.11, phase 4, the last surface) that
// lists every theme (built-ins marked, user themes that cannot be applied in the error tone with their problems),
// chooses the active one, and edits a working copy.
//
// - The tool row acts on the selected entry (Set active, Edit for a user theme, Duplicate, Delete) and, while there is
//   a working copy, on it (Save, Discard). The list is a tree of one row per entry, the selected entry selected. Under
//   it a property grid shows the working copy, or the selected entry until a change makes the copy: the Theme section
//   (what the last action did, the copy's state, the problems, its name and file), Files (import and export paths),
//   Colours (a colour swatch per role, alpha only for the roles no readability rule reads), Chrome (a group per fill:
//   its kind, a flat colour or the gradient's angle or centre and its stops in the kit's stop editor, within 2 to 4
//   linear and 2 to 3 radial stops; the status fill's text; the grid's two colours), Fonts and Metrics. A field a
//   problem of validate_theme concerns takes the INVALID mark.
// - The working copy is a theme being edited: Duplicate makes one under a new name; changing a value of a user theme
//   makes one under that theme's name (Save then replaces its file), of a built-in a duplicate (built-ins are
//   read-only). Save writes the copy under the name it has: renamed, it is a new theme beside the one it came from,
//   and a name another user theme has is refused. While the copy has unsaved changes, Edit and Duplicate (of any
//   theme, the same one too) are refused until it is saved or discarded.
// - The list selects an entry, not a name: two theme files may name one theme (the library lists the later one with
//   a NAME problem). The commands and Export act by name, so an entry another one shadows offers no action (its own
//   values show read-only, and edit() refuses to make a copy of it): its file is renamed or removed in the themes
//   folder.
// - While the panel is open and has a working copy, the whole editor previews it through the UI layer's theme
//   applier: the last version that passes validate_theme, so a value typed half-way never makes the editor
//   unreadable. Discarding the copy, or closing the panel, shows the active theme again.
// - Everything that lasts goes through the commands, as a protocol client's would: Set active is editor.theme.set,
//   Save editor.theme.save, Delete editor.theme.delete (user themes only, after a dialog naming the file), Import reads
//   a theme file from a path typed into the panel or chosen with "...", parses it and saves it through
//   editor.theme.save. Export writes the selected theme's file to a typed or chosen path atomically (a folder takes
//   the theme's file name); the file is no editor state, so no command exists for it.
//
// The operations are public, so tests and embedders drive the panel without its widgets. Main thread only.

namespace conjure::editor::ui {

    class CONJURE_API theme_editor_panel final : public editor_panel {
        public:
            /// <summary>
            /// The panel's registry name (the Window menu, the layout file).
            /// </summary>
            static constexpr const char *REGISTRY_NAME = "theme_editor";

            /// <summary>
            /// The panel's size when first opened floating, in pixels at 100 %: the list and a screenful of values.
            /// </summary>
            static constexpr f32 FLOATING_WIDTH = 560.0f;
            static constexpr f32 FLOATING_HEIGHT = 700.0f;

            /// <summary>
            /// The keys of the panel's controls in the kit's frame record: the tool row's buttons, the list, the grid
            /// and its fields, and the delete dialog.
            /// </summary>
            static constexpr std::string_view SET_ACTIVE_KEY = "set_active";
            static constexpr std::string_view EDIT_KEY = "edit";
            static constexpr std::string_view DUPLICATE_KEY = "duplicate";
            static constexpr std::string_view DELETE_KEY = "delete";
            static constexpr std::string_view SAVE_KEY = "save";
            static constexpr std::string_view DISCARD_KEY = "discard";
            static constexpr std::string_view LIST_KEY = "themes";
            static constexpr std::string_view GRID_KEY = "values";
            static constexpr std::string_view NAME_KEY = "name";
            static constexpr std::string_view IMPORT_PATH_KEY = "import_path";
            static constexpr std::string_view IMPORT_KEY = "import";
            static constexpr std::string_view EXPORT_PATH_KEY = "export_path";
            static constexpr std::string_view EXPORT_KEY = "export";
            static constexpr std::string_view RELOAD_FONTS_KEY = "reload_fonts";
            static constexpr std::string_view DELETE_DIALOG_KEY = "delete_theme";

            /// <summary>
            /// The most rows the list shows before it scrolls.
            /// </summary>
            static constexpr usize LIST_ROWS = 8;

        private:
            std::optional<theme> mWorking = std::nullopt;       // the working copy
            std::optional<theme> mPreviewed = std::nullopt;     // its last version without problems
            std::vector<theme_problem> mProblems = {};          // validate_theme of the working copy
            std::string mSelected = "";                         // the theme selected in the list
            std::string mSelectedFile = "";                     // its user theme file; "" for a built-in
            std::string mWorkingSource = "";                    // the theme the working copy was made from
            std::string mEditedTheme = "";                      // the user theme whose file Save replaces; "" for a
                                                                // copy that is a new theme
            std::string mImportPath = "";                       // the path fields, written when their edits commit
            std::string mExportPath = "";
            std::string mMessage = "";                          // what the last action did
            std::string mProblem = "";                          // why the last action failed
            std::string mPendingDelete = "";                    // the theme the delete confirmation asks about
            std::string mPendingDeleteFile = "";                // and its file
            std::vector<std::string> mHints = {};               // the list's tooltips (an entry's problems), kept for
                                                                // the frame its rows are drawn in
            usize mShownRow = ~static_cast<usize>(0);           // the list row selected when last drawn
            bool mUnsaved = false;                              // the working copy changed since it was made or saved
            bool mPreviewSet = false;                           // this panel set the applier's preview
            bool mOpenDelete = false;                           // the delete dialog opens in the next draw

        public:
            theme_editor_panel();
            ~theme_editor_panel() override;

        public:
            /// <summary>
            /// Keeps the preview in step with the panel: the working copy's last valid version while the panel is
            /// open, the active theme otherwise.
            /// </summary>
            void update(editor_context &context) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The width of the grid's label slot, in pixels at 100 % as kit::property_grid_props::labelWidth takes it:
            /// the widest of its row labels, colour roles, fill groups (after their chevron) and a fill's rows
            /// (indented one depth), measured with the kit's text metrics. The grid takes at most what leaves the
            /// values 190 px after the rows' status column (kit::property_label_room).
            /// </summary>
            [[nodiscard]] static f32 label_slot(const kit::kit_context &kit);

            /// <summary>
            /// The words a key of the theme file reads as in the grid (3.16.12): sentence words, as every row of the
            /// editor reads (display::sentence_words: "accentSoft" is "Accent soft", "viewportBackdrop" "Viewport
            /// backdrop", "statusText" "Status text"), and "Tab bar" and "Line 2" for "tabbar" and "line2", which have
            /// no break to split at. A row's tooltip names the key in the file ("colours.accentSoft in the theme
            /// file").
            /// </summary>
            [[nodiscard]] static std::string key_title(std::string_view key);

            /// <summary>
            /// The tab's unsaved dot while the working copy has unsaved changes (unsaved()), and the panel's size when
            /// first opened floating (FLOATING_WIDTH by FLOATING_HEIGHT, held to the work area).
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /*---------------------------------------------------------------*/
            // Operations

            /// <summary>
            /// Selects an entry of the list: the user theme file 'fileName' when given (one of two files that name one
            /// theme), otherwise the first entry of that name. Nothing else changes; a working copy without unsaved
            /// changes is dropped.
            /// </summary>
            void select(editor_context &context, std::string_view name, std::string_view fileName = {});

            /// <summary>
            /// editor.theme.set {name}: the active theme from now on (saved in the user settings). The command's error
            /// (INVALID_ARGS for an unknown or invalid theme, NOT_AVAILABLE without the windowed UI). The message says
            /// when the preview of a working copy still covers it.
            /// </summary>
            [[nodiscard]] core::result<void> set_active(editor_context &context, std::string_view name);

            /// <summary>
            /// A working copy of the theme of that name under a new name (copy_name()), a new theme for Save.
            /// INVALID_STATE while the working copy has unsaved changes (Save or Discard them first), NOT_FOUND for an
            /// unknown theme, INVALID_ARGUMENT for one whose file does not parse.
            /// </summary>
            [[nodiscard]] core::result<void> duplicate(editor_context &context, std::string_view name);

            /// <summary>
            /// A working copy of the theme of that name to change: a user theme keeps its name (Save replaces its
            /// file), a built-in is duplicated. Errors as duplicate().
            /// </summary>
            [[nodiscard]] core::result<void> start_editing(editor_context &context, std::string_view name);

            /// <summary>
            /// Replaces the working copy with 'value' (what the panel's fields do), checks it and updates the preview.
            /// Without a working copy the selected theme's working copy is made first (start_editing, the active theme
            /// when nothing is selected; a built-in's copy keeps its new name unless 'value' renames it); the error of
            /// start_editing when none can be made, INVALID_STATE when the selected entry is shadowed (start_editing
            /// would edit the other entry of its name).
            /// </summary>
            [[nodiscard]] core::result<void> edit(editor_context &context, theme value);

            /// <summary>
            /// editor.theme.save of the working copy under the name it has; its name on success, after which the copy
            /// has no unsaved changes and edits the saved theme. A copy renamed away from the user theme it edits is
            /// saved as a new theme and the original stays. INVALID_STATE without a working copy; ALREADY_EXISTS when
            /// another user theme has the copy's name (letter case ignored), whose file is left alone; the command's
            /// error otherwise (INVALID_ARGS with the problems, a built-in's name).
            /// </summary>
            [[nodiscard]] core::result<std::string> save(editor_context &context);

            /// <summary>
            /// Drops the working copy and ends the preview.
            /// </summary>
            void discard(editor_context &context);

            /// <summary>
            /// editor.theme.delete {name}: deletes a user theme's file (a working copy of it stays, unsaved). The
            /// command's error (INVALID_ARGS for a built-in or an unknown theme).
            /// </summary>
            [[nodiscard]] core::result<void> remove(editor_context &context, std::string_view name);

            /// <summary>
            /// Reads a theme file from an absolute path (UTF-8, quotes around it allowed), parses it and saves it as a
            /// user theme through editor.theme.save; its name on success. INVALID_ARGUMENT for a path that is not
            /// absolute or a file that is no theme (the problems listed), NOT_FOUND for a missing file; the command's
            /// error otherwise (a built-in's name, a rule broken).
            /// </summary>
            [[nodiscard]] core::result<std::string> import_file(editor_context &context, std::string_view path);

            /// <summary>
            /// Writes the theme of that name as a theme file (serialise_theme) to an absolute path, atomically: an
            /// existing folder takes theme_file_name(name), anything else is the file, in a folder that must exist.
            /// Returns the file written. NOT_FOUND for an unknown theme or a missing folder, INVALID_ARGUMENT for a
            /// path that is not absolute, a file name that is not portable or a theme whose file does not parse; the
            /// file system's error otherwise.
            /// </summary>
            [[nodiscard]] core::result<std::filesystem::path> export_file(
              editor_context &context,
              std::string_view name,
              std::string_view path
            );

            /*---------------------------------------------------------------*/
            // State

            [[nodiscard]] const std::optional<theme> &working() const noexcept {
                return mWorking;
            }

            /// <summary>
            /// validate_theme of the working copy (empty without one).
            /// </summary>
            [[nodiscard]] const std::vector<theme_problem> &problems() const noexcept {
                return mProblems;
            }

            [[nodiscard]] bool unsaved() const noexcept {
                return mUnsaved;
            }

            [[nodiscard]] const std::string &selected() const noexcept {
                return mSelected;
            }

            /// <summary>
            /// The file of the selected user theme entry ("" for a built-in).
            /// </summary>
            [[nodiscard]] const std::string &selected_file() const noexcept {
                return mSelectedFile;
            }

            /// <summary>
            /// The selected entry of the list (the selected file's entry when there is one), nullptr when the
            /// selection names no entry of the library.
            /// </summary>
            [[nodiscard]] const theme_entry *selected_entry(const editor_context &context) const noexcept;

            /// <summary>
            /// True when the selected entry is not the one its name finds (another file, or a built-in, has that name
            /// first): the commands act by name, so the panel offers no action on it.
            /// </summary>
            [[nodiscard]] bool selection_is_shadowed(const editor_context &context) const noexcept;

            /// <summary>
            /// What the last action did ("Saved Ocean Night.") and why the last one failed ("" when none did).
            /// </summary>
            [[nodiscard]] const std::string &message() const noexcept {
                return mMessage;
            }

            [[nodiscard]] const std::string &last_problem() const noexcept {
                return mProblem;
            }

            /// <summary>
            /// A name for a copy of 'name' that no theme of the library has: "<name> copy", then "<name> copy 2", ...,
            /// the original cut (at a character boundary) so the result stays within MAX_THEME_NAME_LENGTH bytes.
            /// </summary>
            [[nodiscard]] static std::string copy_name(const theme_library &library, std::string_view name);

            /// <summary>
            /// The fill editor's kind choice: changes a fill's kind, keeping its colours. A flat colour becomes two
            /// equal stops at 0 and 1; a gradient keeps its stops, the ones beyond the radial limit dropped from the
            /// middle; a gradient made flat keeps its first colour. The members the new kind does not use go back to
            /// their defaults, as parse_theme gives them, so the fill compares equal to the file written from it.
            /// </summary>
            static void change_fill_kind(theme_fill &fill, theme_fill_kind kind);

            /// <summary>
            /// Adds a stop for a tool that drives the panel without its widgets (the fill editor's gradient editor adds
            /// one where its bar is clicked): a stop between the last two, at their middle and in their mixed colour,
            /// so the gradient looks the same. False (nothing changes) for a flat fill, a fill with fewer than
            /// MIN_GRADIENT_STOPS stops or one at its kind's limit (MAX_LINEAR_STOPS, MAX_RADIAL_STOPS).
            /// </summary>
            [[nodiscard]] static bool add_fill_stop(theme_fill &fill);

            /// <summary>
            /// Drops stop 'index' for a tool that drives the panel without its widgets (the fill editor's gradient
            /// editor removes its selected stop). False (nothing changes) at MIN_GRADIENT_STOPS stops or for an index
            /// past the end.
            /// </summary>
            [[nodiscard]] static bool remove_fill_stop(theme_fill &fill, usize index);

            /// <summary>
            /// True when a colour role may be translucent (no readability rule reads it): tabbar, menu, line, line2,
            /// control, controlLine, persistSoft, prefab, prefabLine, script, warning, error, overlay, frame and
            /// selectionOutline. The colour pickers of the other roles have no alpha.
            /// </summary>
            [[nodiscard]] static bool role_may_be_translucent(std::string_view role) noexcept;

        private:
            [[nodiscard]] core::result<void> require_no_unsaved_copy();
            [[nodiscard]] core::result<void> refuse_shadowed_selection(const editor_context &context);
            void set_working(editor_context &context, theme value, bool fresh, bool unsaved);
            void refresh_preview(editor_context &context);
            void fail(const core::error &error);
            void succeed(std::string message);
            void draw_actions(editor_context &context);
            void draw_list(editor_context &context);
            void draw_values(editor_context &context, kit::property_grid &grid);
            void draw_status(editor_context &context, kit::property_section &section);
            void draw_files(editor_context &context, kit::property_grid &grid);
            void draw_delete_confirmation(editor_context &context);
    };
}
