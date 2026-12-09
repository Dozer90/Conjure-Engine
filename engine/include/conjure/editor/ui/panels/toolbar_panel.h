#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/gizmo_controller.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <array>
#include <string_view>

// The toolbar (docs/design/04_editor.md 3.14, drawn with the widget kit: 04b_editor_widget_kit.md 3.16.3): a fixed bar
// under the main menu bar, not a dock node and not a panel, so it cannot be closed, undocked or lost. It is the
// mockup's toolbar strip (40 px, the theme's toolbar fill, a line2 edge below), left to right:
//
//   [Select Move Rotate Scale] [space] [Snap|step]  <spacer>  [Play/Pause Stop Step]  <spacer>  [Layout Default]
//
// The two spacers are equal, so the play group, the only centred cluster, sits midway between Snap and Layout (the
// kit's one previous-frame cache: it lands one frame after a width change, and is hidden in the strip's first frame).
// Every control earns its space (the owner's rulings of 2026-11-18 and of editor UX round 2): the lit play controls
// show the play state without a text beside them, Undo and Redo live in the Edit menu and on Ctrl+Z and Ctrl+Y, Step
// has no count field, and the pins of a play session are the Persist panel's (its tab counts them, its rows select
// and go to them; editor UX round 2, items 5 and 16), not a toolbar control's.
//
// - The tools, the space toggle and Snap drive the gizmo of the Scene panel, which the workspace passes in (they are
//   disabled while that panel does not exist). Select picks without handles (gizmo_operation::SELECT); Move, Rotate
//   and Scale show their gizmo. The space toggle is one icon, the globe in global space and the cube in local space,
//   which switches between the world and the entity's axes. Snap is the magnet icon, lit while snapping is on, and the
//   field joined to it edits the step of the gizmo's current tool (Select snaps with the translate step).
// - Play/Pause is one toggle: Play in Edit mode starts the scene, as F5 does; while playing it shows Pause and pauses
//   the game; while paused it is lit and resumes it. Stop ends play. Step, enabled in Play mode, advances the game by
//   one fixed update: a paused game at once, a running one after pausing it (play.pause, then play.step without a
//   count; agents and tests still send play.step {fixedSteps} for more).
// - Layout opens the layouts menu under it (a kit popup menu) with Reset layout (editor.layout.reset), which puts the
//   panels back in the default arrangement. A reset takes two deliberate clicks: one never discards the user's
//   arrangement. Until named layouts exist the menu lists no layout: the dropdown names the one there is (Default),
//   and a row for it would do nothing.
//
// Every button and menu row sends a command from the UI client (play.*, editor.layout.reset), so it is validated and
// announced like a protocol request, and a protocol client does what a button does by sending the same command. The
// keyboard shortcuts belong to the workspace, so they work whatever the toolbar shows. Every control has a tooltip and
// is recorded in the kit's frame record under its key (below), where tests find it; no protocol command reads the
// frame record yet (the AI protocol's inspection of it comes later). The toolbar draws with the kit alone (the
// kit-only rule of tools/check_style.py), inside a stock_canary_scope, and needs a current kit context: without one it
// draws nothing.

namespace conjure::editor::kit {
    class toolbar_strip;
}

namespace conjure::editor::ui {

    class CONJURE_API toolbar_panel final {
        public:
            /// <summary>
            /// The ImGui window name of the strip.
            /// </summary>
            static constexpr const char *WINDOW_NAME = "##conjure_toolbar";

            /// <summary>
            /// The kit keys of the strip and its controls, as the frame record lists them. The tools are in the
            /// toolbar's order (Select, Move, Rotate, Scale); the snap step field is recorded under its hidden label
            /// ("##snap.step", 04b 3.16.4).
            /// </summary>
            static constexpr std::string_view STRIP_KEY = "toolbar";
            static constexpr std::array<std::string_view, 4> TOOL_KEYS = {
                "tool.select", "tool.move", "tool.rotate", "tool.scale",
            };
            static constexpr std::string_view SPACE_KEY = "space";
            static constexpr std::string_view SNAP_KEY = "snap";
            static constexpr std::string_view SNAP_STEP_KEY = "snap.step";
            static constexpr std::string_view PLAY_KEY = "play.play";
            static constexpr std::string_view STEP_KEY = "play.step";
            static constexpr std::string_view STOP_KEY = "play.stop";
            static constexpr std::string_view LAYOUT_KEY = "layout";

            /// <summary>
            /// The layouts menu Layout opens (a kit::popup_menu in the strip's window under the dropdown) and its row,
            /// Reset layout.
            /// </summary>
            static constexpr std::string_view LAYOUT_MENU_KEY = "layouts";
            static constexpr std::string_view LAYOUT_RESET_ITEM = "layout.reset";

            /// <summary>
            /// The name of the current layout, which Layout shows: the one layout there is until named layouts exist.
            /// </summary>
            static constexpr std::string_view CURRENT_LAYOUT = "Default";

        private:
            gizmo_controller mDefaults = {};    // what the gizmo's controls show, disabled, without the Scene panel

        public:
            toolbar_panel();
            ~toolbar_panel();

            toolbar_panel(const toolbar_panel &) = delete;
            toolbar_panel &operator=(const toolbar_panel &) = delete;

        public:
            /// <summary>
            /// Draws the strip across the main viewport, under whatever side bars were submitted before it this frame
            /// (the main menu bar). 'gizmo' is the Scene panel's, or nullptr while that panel does not exist. Does
            /// nothing outside an ImGui frame or without a current kit context.
            /// </summary>
            void draw(editor_context &context, gizmo_controller *gizmo);

            /// <summary>
            /// The strip's height at the current kit context's scale: the MAIN strip (40 px at 100 %) and its 1 px
            /// line below. 0 without a current kit context.
            /// </summary>
            [[nodiscard]] static f32 height() noexcept;

        private:
            void draw_tools(gizmo_controller &gizmo, kit::toolbar_strip &strip);
            void draw_play_controls(editor_context &context, kit::toolbar_strip &strip);
            void draw_layout(editor_context &context);
    };
}
