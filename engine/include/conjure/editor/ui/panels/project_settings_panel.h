#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>

// The Project settings panel (docs/design/04_editor.md 3.14; docs/design/04b_editor_widget_kit.md 3.16.5, 3.16.11;
// registry name "project_settings"), drawn with the widget kit alone: the open project's project.json, as project.info
// and the file describe it, in a kit::property_grid. The first section, Project, is the project itself (its folder,
// name, version, engine version, startup scene, asset and cooked roots, under a note, wrapped to the panel's width,
// that says when a change applies), then one section per settings object of the file (window, time, physics,
// rendering, audio, assets, scripting, modules, extensions) and one for the scene's layer names. Sections and rows read
// as people read them, in sentence words (display_text.h: "Window", "Max fixed steps per frame"), a label its slot
// would cut wrapped onto lines of its own (kit::property_row_props::wrapLabel), and a row's tooltip names its member
// in the file ("time.max_fixed_steps_per_frame in project.json"). A section without a member (no
// layer named, no module's extension) says "None", as an empty list does. The body runs from edge to edge
// (kit::panel_shell::set_flush), as the Inspector's in the same dock node.
//
// Every edit is one project.set_settings request merging the one member that changed ({"window": {"width": 1920}}),
// from the UI client: the engine's own parser validates it, the file is saved, and the change is undoable like any
// other command. Text and number fields send when the edit is committed (Enter, the field losing focus, or the end of a
// number's drag, which shows the value live meanwhile), check boxes and choices at once; a list of three numbers
// (physics.gravity) is a vector field whose components send on commit the same way; an edit that leaves the value as it
// was sends nothing. A refused edit keeps the stored value and shows the error, wrapped, under the row it is about.
// Read only, as text: the project folder, the schema and engine versions, the asset and cooked roots (the editor's file
// system is mounted on them), "cooked", every nested object and every other list (layers, module paths, audio groups,
// extension sections), each whole in a tooltip. Without a project the panel shows only that none is open.

namespace conjure::editor::ui {

    class CONJURE_API project_settings_panel final : public editor_panel {
        public:
            /// <summary>
            /// The keys of the panel's kit containers (tests and automation find them in the frame record): the grid,
            /// the project's own section (each other section is keyed by its member's name, "window") and the empty
            /// state shown without a project. A row is keyed by field_pointer() and its field by VALUE_KEY inside it.
            /// </summary>
            static constexpr std::string_view GRID_KEY = "settings";
            static constexpr std::string_view PROJECT_SECTION_KEY = "project";
            static constexpr std::string_view VALUE_KEY = "value";
            static constexpr std::string_view NO_PROJECT_KEY = "no_project";

        private:
            std::string mEditPointer = "";                  // the field being dragged ("/window/width"); "": none
            core::json::document mEditValue = core::json::document::object();  // its value while it is dragged
            std::string mLastError = "";
            std::string mErrorPointer = "";                 // the row the last refused edit was about
            u32 mEditsSent = 0;
            u32 mFieldsDrawn = 0;
            bool mEditSeen = false;                         // the dragged field was drawn this frame

        public:
            project_settings_panel();
            ~project_settings_panel() override;

        public:
            /// <summary>
            /// The body begins at the window's edges (kit::panel_shell::set_flush): the sections fill across the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Sends project.set_settings with 'value' at 'key' of the settings object 'section' ("window", "width"),
            /// or at the top-level member 'key' when 'section' is empty ("", "startup_scene"). What the panel's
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
            /// Rows drawn in the last frame (editable or not, the folder's and each layer name's included); 0 without
            /// a project.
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
            void draw_project_section(
              editor_context &context,
              kit::property_grid &grid,
              const core::json::document &file
            );
            void draw_section(
              editor_context &context,
              kit::property_grid &grid,
              std::string_view section,
              const core::json::value &members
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
            void draw_read_only(const kit::property_row &row, std::string_view text);
            void hold_edit(std::string_view pointer, core::json::document value);
            void end_edit();
    };
}
