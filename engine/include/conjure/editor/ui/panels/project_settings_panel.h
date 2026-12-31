#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The Project Settings window (docs/design/04_editor.md 3.14; docs/design/04b_editor_widget_kit.md 3.16.5, 3.16.11;
// registry name "project_settings"), drawn with the widget kit alone: the open project's project.json in a window of
// its own (kit::panel_shell::set_window) with a search and a list of pages at its left. Project is the project itself
// (its name, version, and startup scene; its icon in the sizes and shapes the systems show; then its folder, the engine
// it was made with, and its two roots); Window, Time, Layers, and Extensions follow; and the Modules group has a page
// per settings object of a module, Sound Groups being on Audio's. A row's tooltip says what the setting does
// (editor/core/property_help.h); a right click on the row offers "Copy name in project.json", its member's name in the
// file ("time.max_fixed_steps_per_frame"). A page without a member says "None", as an empty list does.
//
// Not shown, and kept in the file as they are: the file's schema version and "cooked"; each module's "enabled"; and the
// rendering section's backend and GPU validation, which are each computer's own choice in Preferences (the file's
// backend is the one an export starts from).
//
// Object and collision layers, collision pairs, and sound groups share a draft. Apply sends one settings patch. Other
// edits send one project.set_settings request merging the member that changed ({"window": {"width": 1920}}), from the
// UI client: the engine's own parser validates it, the file is saved, and the change is undoable like any other
// command. Text and number fields send when the edit is committed (Enter, the field losing focus, or the end of a
// number's drag, which shows the value live meanwhile), check boxes and choices at once; a list of three numbers
// (physics.gravity) is a vector field whose components send on commit the same way; an edit that leaves the value as it
// was sends nothing. A refused edit keeps the stored value and shows the error, wrapped, under the row it is about.
// Read only, as text: the project folder, the engine version, the asset and cooked roots (the editor's file system is
// mounted on them), other extensions, and lists such as module paths. The memory for letters drawn while the game runs
// (ui.text.dynamic_pool_pages) is edited in megabytes, four pages each. The Always Export group edits export roots as
// paths, with Add Files, a blank drop slot, a bin, and a menu to reorder or remove. The startup scene, the UI
// registry, and the default font are slots with the asset's name, and its path in the tooltip over it.
//
// The rendering section's "defaults" (render-settings design 2.4, 5) is no read-only object while the renderer is in
// the build and publishes its live defaults (engine_context::renderDefaults): the page has one group per settings group
// (Post Process, Shadows, Ambient Occlusion, and Anti-Aliasing, the one that starts open) with a row for every
// reflected field, whether the file has its key or not, showing the live value. A row's tooltip is the setting's help,
// then the engine's default while the file has no key. Each edit is one apply_render_default (one snake_case leaf
// through project.set_settings, which updates the live defaults); a row whose key is in the file offers "Use engine
// default" in its menu as well, which removes the key. MSAA (its sample count) is a choice of Off, 2x, 4x and 8x, the
// counts this machine cannot render greyed (all but Off in an editor without a renderer); while any count is greyed the
// row's tooltip adds MSAA_LIMIT_HINT after the help. FXAA subpixel shows only while the post filter is FXAA or the file
// holds its key. The problems the editor's lenient load found in the file's defaults (renderer::read_render_settings)
// show under their rows, under the group a problem names, or above the groups, until the file is fixed. Each fix is
// taken on its own while the file's other problems stay (project.set_settings never fails worse).

namespace conjure::editor::ui {

    class include_files;
    class project_icon;
    class project_list_sections;
    class settings_window;
    enum class settings_match : u8;

    class CONJURE_API project_settings_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit containers (tests and automation find them in the frame record): the grid,
            /// the project's own page (each other page and its section are keyed by the member's name, "window") and
            /// the empty state shown without a project. A row is keyed by field_pointer() and its field by VALUE_KEY
            /// inside it.
            /// </summary>
            static constexpr std::string_view GRID_KEY = "settings";
            static constexpr std::string_view PROJECT_SECTION_KEY = "project";
            static constexpr std::string_view LAYERS_PAGE = "layers";
            static constexpr std::string_view VALUE_KEY = "value";
            static constexpr std::string_view NO_PROJECT_KEY = "no_project";

            /// <summary>
            /// The rendering section's defaults (each of their groups is keyed by its project key, "ssao"), the context
            /// menu a right click on a Defaults row opens, and its item for a row whose key
            /// is in the file.
            /// </summary>
            static constexpr std::string_view DEFAULTS_KEY = "defaults";
            static constexpr std::string_view DEFAULTS_ROW_MENU_KEY = "defaults_row";
            static constexpr std::string_view ENGINE_DEFAULT_ITEM = "Use engine default";

            /// <summary>
            /// The line the MSAA row's tooltip adds, after its help, while this machine cannot
            /// render every count (its list greys the others).
            /// </summary>
            static constexpr std::string_view MSAA_LIMIT_HINT =
              "This PC can't render the greyed counts. To use one on PCs that can, write it into the project file.";

        private:
            /// <summary>
            /// A problem of the file's rendering.defaults the lenient load found: the row, group or Defaults header it
            /// shows under (a field_pointer, "/rendering/defaults/ssao/radius") and its note ("<pointer>: <reason>").
            /// </summary>
            struct defaults_problem {
                std::string pointer = {};
                std::string text = {};
            };

            /// <summary>
            /// What one Defaults row draws (the renderer's types, defined in the .cpp where the renderer is in the
            /// build).
            /// </summary>
            struct default_row;
            struct ui_settings;

            std::unique_ptr<settings_window> mWindow{};
            std::unique_ptr<project_list_sections> mLists{};
            std::unique_ptr<project_icon> mIcon{};
            std::unique_ptr<ui_settings> mUi{};
            std::unique_ptr<include_files> mFiles{};
            usize mIconShape = 0;                           // of the icon's preview, never saved
            bool mFocused = false;

            std::string mEditPointer = "";                  // the field being dragged ("/window/width"); "": none
            core::json::document mEditValue = core::json::document::object();  // its value while it is dragged
            std::string mLastError = "";
            std::string mErrorPointer = "";                 // the row the last refused edit was about
            u32 mEditsSent = 0;
            u32 mFieldsDrawn = 0;
            bool mEditSeen = false;                         // the dragged field was drawn this frame
            std::vector<std::string> mIncludeRows = {};     // the last list drawn or accepted from this panel
            u64 mIncludeGeneration = 0;                     // retires stale row edits and menus together
            std::string mDefaultsSource = "";               // the file's rendering.defaults, serialised ("": absent)
            std::vector<defaults_problem> mDefaultsProblems = {};   // read from mDefaultsSource

        public:
            project_settings_panel();
            ~project_settings_panel() override;

            /// <summary>
            /// Shows the page with this key ("window") when the panel is next drawn, without a search.
            /// </summary>
            void show_page(std::string_view key);

            /// <summary>
            /// Whether the scripts are to be compiled now because Generate UI has written new names, once. The
            /// workspace then compiles as its Assets menu does.
            /// </summary>
            [[nodiscard]] bool take_compile_request(editor_context &context);

            /// <summary>
            /// Whether this panel's draft takes Undo before the global history while it has focus.
            /// </summary>
            [[nodiscard]] bool lists_focused() const noexcept;

            /// <summary>
            /// Undo one draft edit, leaving the project and the global history alone.
            /// </summary>
            bool undo_list_edit();

            /// <summary>
            /// Names each unsaved list and explains the effect on open objects. Empty without a draft.
            /// </summary>
            [[nodiscard]] std::string list_question(editor_context &context) const;

            /// <summary>
            /// Apply all list edits as one history item. On failure the draft remains in the panel.
            /// </summary>
            bool apply_lists(editor_context &context);

            /// <summary>
            /// Discard the draft once the user has confirmed leaving the project.
            /// </summary>
            void discard_lists();

        public:
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Run a requested generation once the working state has had a frame to display.
            /// </summary>
            void update(editor_context &context) override;

            /// <summary>
            /// Sends project.set_settings with 'value' at 'key' of the settings object 'section' ("window", "width"),
            /// at a nested member ("ui/text", "dynamic_pool_pages") or at the top-level member 'key' when
            /// 'section' is empty ("", "startup_scene"). What the panel's
            /// fields do when an edit is committed; public so tests and tools drive it. Nothing is sent, and true is
            /// returned, when the project already holds that value. False without a project or when the command
            /// fails; last_error() then says why, and the panel shows it under the row it is about.
            /// </summary>
            bool apply_setting(
              editor_context &context,
              std::string_view section,
              std::string_view key,
              const core::json::document &value
            );

            /// <summary>
            /// Sends project.set_settings with one leaf of rendering.defaults: 'group' is the settings group's project
            /// key ("ssao"), 'field' the field's reflected camelCase name ("radius") and 'value' its value as
            /// reflection JSON gives it (an enumerator upper case, "ACES_FITTED"), or null (an invalid root, a
            /// moved-from document's, counts as null) for the engine default, which removes the key from the file.
            /// Exactly one snake_case leaf is sent (renderer::render_setting_leaf_to_json: {"rendering": {"defaults":
            /// {"ssao": {"radius": 2}}}}), and the command updates the live defaults, so the picture follows the edit
            /// and its undo. Nothing is sent, and true is returned, when the value equals the live one and the file's
            /// defaults hold no problem at that leaf, its group or the defaults themselves, or when the value is null
            /// and the file has no such key (whatever problem its group or the defaults hold). False without a project,
            /// while the live defaults are not published (engine_context::renderDefaults null), for a group or field
            /// the settings do not have, in a build without the renderer ("the renderer is not in this build", before
            /// any other check) and when the command refuses the value; last_error() then says why, and a refusal shows
            /// under the row it is about.
            /// </summary>
            bool apply_render_default(
              editor_context &context,
              std::string_view group,
              std::string_view field,
              const core::json::document &value
            );

            /// <summary>
            /// The error of the last refused edit, "" after a successful one.
            /// </summary>
            [[nodiscard]] const std::string &last_error() const noexcept {
                return mLastError;
            }

            /// <summary>
            /// project.set_settings requests sent (successful or not) since construction.
            /// </summary>
            [[nodiscard]] u32 edits_sent() const noexcept {
                return mEditsSent;
            }

            /// <summary>
            /// Rows drawn in the last frame on the page shown (editable or not, each rendering default's included;
            /// group headers are no rows, and the layer and sound group lists count their own); 0 without a project.
            /// </summary>
            [[nodiscard]] u32 fields_drawn() const noexcept {
                return mFieldsDrawn;
            }

            /// <summary>
            /// The key of a member's row in its section: "/<section>/<key>", or "/<key>" for a top-level member (the
            /// Project section's rows).
            /// </summary>
            [[nodiscard]] static std::string field_pointer(std::string_view section, std::string_view key);

        private:
            /// <summary>
            /// How the search finds a member, by its label, its name in the file, or its help; and whether its row is
            /// drawn, which it is on every page the search does not narrow.
            /// </summary>
            [[nodiscard]] settings_match match_member(std::string_view section, std::string_view key) const;
            [[nodiscard]] bool shows(std::string_view section, std::string_view key) const;

            /// <summary>
            /// How the search finds the rendering group 'group' or a row it has now, 'stored' being the file's
            /// defaults; the text limits by their heading, name, or help, which shows both; and the sound groups or
            /// one of them.
            /// </summary>
            [[nodiscard]] settings_match match_render_default(
              const editor_context &context,
              usize group,
              const core::json::value &stored
            ) const;
            [[nodiscard]] settings_match match_text_limits() const;
            [[nodiscard]] settings_match match_sound_groups(const editor_context &context) const;

            /// <summary>
            /// The strongest match among what a page has to draw; the list leaves out a page without one.
            /// </summary>
            [[nodiscard]] settings_match match_page(
              const editor_context &context,
              std::string_view page,
              const core::json::document &file
            ) const;
            [[nodiscard]] std::string group_key(std::string_view key) const;

            void draw_page(
              editor_context &context,
              kit::property_grid &grid,
              std::string_view page,
              std::string_view title,
              const core::json::document &file
            );
            void draw_text_limits(
              editor_context &context,
              kit::property_section &section,
              const core::json::value &stored
            );
            void draw_project_section(
              editor_context &context,
              kit::property_grid &grid,
              const core::json::document &file
            );
            void draw_icon(editor_context &context, kit::property_section &section);
            void draw_section(
              editor_context &context,
              kit::property_grid &grid,
              std::string_view section,
              std::string_view title,
              const core::json::value &members
            );
            void draw_includes(
              editor_context &context,
              kit::property_section &section,
              const core::json::value &stored
            );
            void draw_row(
              editor_context &context,
              kit::property_section &section,
              std::string_view sectionKey,
              std::string_view key,
              const core::json::value &stored,
              bool editable
            );
            void draw_field(
              editor_context &context,
              const kit::property_row &row,
              std::string_view section,
              std::string_view key,
              std::string_view label,
              const core::json::value &stored
            );
            void draw_read_only(
              const kit::property_row &row,
              std::string_view text,
              kit::type_role role = kit::type_role::BODY
            );
            [[nodiscard]] bool draws_render_defaults(const editor_context &context, std::string_view section) const;
            void draw_render_defaults(
              editor_context &context,
              kit::property_section &section,
              const core::json::value &stored
            );
            void draw_default_row(editor_context &context, kit::property_section &section, const default_row &row);
            void draw_default_field(
              editor_context &context,
              const default_row &row,
              const kit::property_row &propertyRow
            );
            void refresh_defaults_problems(const core::json::value &stored);
            void draw_defaults_notes(kit::property_section &section, std::string_view pointer, bool row);
            [[nodiscard]] bool track_number_edit(
              const kit::edit_result &edit,
              std::string_view pointer,
              const core::json::document &value
            );
            void hold_edit(std::string_view pointer, core::json::document value);
            void end_edit();
    };
}
