#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The Widget gallery (docs/design/04b_editor_widget_kit.md 3.16.11, phase 1 owner checkpoint): a closed-by-default
// panel, opened from the Window menu, that shows every widget of the kit in every state the kit derives, in the
// current theme, so the owner can approve the states the mockup does not draw (3.16.12).
//
// - A theme row's dropdown switches the active theme to any built-in (editor.theme.set, as the Theme editor's Set
//   active does), so each theme is two clicks away.
// - Each section is a table: a row per widget or variant, a column per state: rest, hovered, held, focused (the 1 px
//   focus ring) and disabled. The rest column holds live widgets to try; the hovered, held and focused columns show
//   the state by preview (kit::state_preview_scope), the disabled column inside a kit::disabled_scope. Each section
//   is an id scope of its own, so rows of two sections may share a key and no two widgets share an ImGui id.
// - The variants cover the on and off looks, the PERSIST and PLAY tones, the field marks (persisted, invalid, read
//   only), the built-in icons (check.tick, the kit's one glyph the mockup does not draw, among them) and the first
//   containers: a toolbar strip of each size with its groups and spacers, and the status strip. The composite
//   specimens follow the editor: the toolbar's Select, Move, Rotate and Scale, its space toggle,
//   the icon-only Snap joined to its step and the Play/Pause toggle, Stop and Step; the Scene view's icon options
//   strip; the status strip led by the AI port.
// - The menus and popups (phase 2) open from buttons of their section: a popup menu whose rows show every state a
//   menu row has (rest, hovered, held, focused, disabled, checked, with an icon, in the error tone, a separator and a
//   submenu), the popup list with a value row and a note row, the popup list without rows, a modal dialog, a context
//   menu (a panel tab's rows) that a right click on its button opens, and an enum field whose list has a name disabled
//   (8x greyed, as the Project Settings MSAA row shows on a GPU without 8x). A row shows in a popup at the popup's
//   width, which a table cell cannot give it.
// - The data views (phase 3): the mockup's hierarchy as a tree in play (depths, a count, pins and change dots in
//   their own columns, a dimmed row, the selected row, a row being renamed and a drop line, tree_view::preview_drop),
//   the Persist table sorted by its Entity column, the console's log lines in every level, the undo history and an
//   empty state.
// - The sample inspector (phase 3): a property grid at the mockup's 340 px with an open and a collapsed section, every
//   field the inspector draws, the row marks in their combinations (the status column's change dot or pin, persisted
//   values, the four pin states), a read-only and a mixed row, a group, notes, and a button that reveals the Colour
//   row (opened, scrolled to and lit as a Persist panel row's "go to the pin"); beside it a picture in play with the
//   Scene view's overlay cards (no play banner), and the prefab banner.
// - The phase 4 widgets: a grid of asset tiles (a type icon where no thumbnail exists), a rect field's X Y W H tags, a
//   code field with its ligatures, progress bars (a fraction, indeterminate), the Profiler's sparkline, the colour
//   picker open in place (an 8-bit colour with its before chip, and an HDR colour past white) and the gradient stop
//   editor over a status bar's fill.
//
// It is drawn with the kit alone, inside a kit::stock_canary_scope, so a stock ImGui widget in it would show the
// canary. The sample values live in the panel and the fields edit them. Main thread only.
//
// The gallery is drawn from the widget catalogue (conjure/editor/kit/catalogue.h, 3.16.9): each section names the
// catalogue's widgets it shows (sections()), every catalogued widget but the frames the gallery is drawn in or around
// (FRAME_WIDGETS) in one section, and a section's title shows each of its widgets' names and summaries in its tooltip.

namespace conjure::editor::ui {

    class CONJURE_API widget_gallery_panel final : public editor_panel {
        public:
            /// <summary>
            /// The panel's registry name (the Window menu, the layout file).
            /// </summary>
            static constexpr const char *REGISTRY_NAME = "widget_gallery";

            /// <summary>
            /// The state columns of the gallery's tables, in order.
            /// </summary>
            static constexpr std::array<std::string_view, 5> STATES = {
                "Rest", "Hovered", "Held", "Focused", "Disabled",
            };

            /// <summary>
            /// One section of the gallery: its key (an id scope), its title and the names of the catalogue's widgets
            /// it shows (kit::widget_catalogue(); none for a section of variants: the field marks, the icons).
            /// </summary>
            struct section_desc {
                std::string_view key = {};
                std::string_view title = {};
                std::span<const std::string_view> widgets = {};
            };

            /// <summary>
            /// The catalogued widgets no section shows: the frames the gallery is drawn in (panel_shell) or around (the
            /// workspace's menu_bar and viewport_bar, the start screen's screen, the split_view a panel puts its panes
            /// in).
            /// </summary>
            static constexpr std::array<std::string_view, 5> FRAME_WIDGETS = {
                "menu_bar", "viewport_bar", "screen", "panel_shell", "split_view",
            };

        private:
            std::string mName = "Cell (19)";                    // the sample values the fields edit
            std::string mSearch = {};
            std::string mFilter = {};
            std::string mAsset = "cell_open";
            std::array<std::string, 3> mPreviews = {"Crate", "", "Crate"};
            std::string mPath = "levels";                       // a path field's folder
            std::string mMessage = {};                          // why the last theme switch failed
            std::string mTarget = "3c1f9e07-52d4-5b1e-8f0a-6b2d41c07e19";  // a reference field's guid
            std::string mRename = "Cell (20)";                  // the tree's row being renamed
            std::string mCode = "a != b -> c";                  // a code field: its ligatures at rest and edited
            kit::property_reveal mReveal = {};                  // the sample inspector's "go to the pin"
            std::vector<std::string> mHints = {};               // section_hint() of each of sections(), in order
            std::array<f32, 3> mPosition = {-1.25f, -0.5f, 0.0f};
            std::array<f32, 3> mRotation = {0.0f, 0.0f, 90.0f};
            std::array<f32, 3> mScale = {1.0f, 1.0f, 1.0f};
            std::array<f32, 3> mEmission = {0.2f, 0.6f, 1.0f};
            std::array<f32, 4> mTint = {1.0f, 0.886f, 0.722f, 1.0f};   // the mockup's sprite colour, as floats
            std::array<f32, 2> mSize = {0.9f, 0.9f};
            std::array<f32, 4> mUvRect = {0.0f, 0.0f, 0.5f, 0.5f};     // a rect, corner and size: the mockup's UV rect
            std::array<f32, 4> mGlow = {2.4f, 1.2f, 0.36f, 1.0f};      // an HDR colour past white
            theme_colour mPicked = {0x4c, 0x8d, 0xff, 0xff};            // the picker open in place
            std::vector<theme_gradient_stop> mGradient = {              // a status bar's fill, three stops
              theme_gradient_stop{theme_colour{0x2f, 0x4b, 0x7f, 0xff}, 0.0f},
              theme_gradient_stop{theme_colour{0x3e, 0x72, 0xcf, 0xff}, 0.55f},
              theme_gradient_stop{theme_colour{0x6a, 0x4f, 0xc8, 0xff}, 1.0f},
            };
            std::array<f32, 16> mMatrix = {                     // a UV transform, the identity
              1.0f, 0.0f, 0.0f, 0.0f,
              0.0f, 1.0f, 0.0f, 0.0f,
              0.0f, 0.0f, 1.0f, 0.0f,
              0.0f, 0.0f, 0.0f, 1.0f,
            };
            theme_colour mColour = {0xff, 0xe2, 0xb8, 0xff};
            f64 mNumber = -1.25;
            f64 mSpeed = 4.5;
            u64 mSeed = 1284;
            i64 mOrder = 3;
            i64 mAdjacent = 2;
            f32 mFieldOfView = 60.0f;
            f32 mSnapStep = 0.5f;                               // the toolbar specimen's snap step
            f32 mShare = 0.6f;                                  // the number field with a track, from 0 to 1
            i32 mCount = 2;
            u32 mTreeClosed = 0;                                // the sample tree's collapsed nodes, a bit each
            usize mTool = 1;                                    // Move, as in the mockup (the Segmented sample)
            usize mToolbarTool = 1;                             // the toolbar specimen's tool: Move, the default
            usize mView = 0;
            usize mSpace = 0;                                   // the enum fields' choice
            usize mChoice = 2;                                  // the enum field with a disabled name: 4x
            usize mTreeSelected = 6;                            // Cell (19), as in the mockup
            usize mTableSelected = 0;
            usize mHistoryCurrent = 2;                          // the undo history's last applied entry
            usize mTileSelected = 1;                            // the grid's selected tile
            bool mGrid = true;
            bool mPinned = true;
            bool mPaused = true;
            bool mGlobalSpace = true;                           // the toolbar specimen's space toggle
            bool mSnap = true;                                  // its Snap, on
            bool mSpriteEnabled = true;
            bool mMine = false;
            bool mFlip = false;

        public:
            widget_gallery_panel();
            ~widget_gallery_panel() override;

        public:
            /// <summary>
            /// The gallery's size when first opened floating, in pixels at 100 %: its widest sections' tables at once.
            /// </summary>
            static constexpr f32 FLOATING_WIDTH = 1000.0f;
            static constexpr f32 FLOATING_HEIGHT = 720.0f;

        public:
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Its size when first opened floating (FLOATING_WIDTH by FLOATING_HEIGHT, held to the work area).
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// editor.theme.set {name}: the theme row's action. The command's error (INVALID_ARGS for an unknown
            /// theme, NOT_AVAILABLE without the windowed UI); message() says why it failed.
            /// </summary>
            [[nodiscard]] core::result<void> show_theme(editor_context &context, std::string_view name);

            /// <summary>
            /// Why the last theme switch failed; "" after one that worked.
            /// </summary>
            [[nodiscard]] std::string_view message() const noexcept {
                return mMessage;
            }

            /// <summary>
            /// The gallery's sections, in the order it draws them.
            /// </summary>
            [[nodiscard]] static std::span<const section_desc> sections() noexcept;

            /// <summary>
            /// A section title's tooltip: one line per widget it shows, "<name>: <summary>" from the catalogue
            /// (kit::find_widget_desc), in its order; "" for a section that names no widget.
            /// </summary>
            [[nodiscard]] static std::string section_hint(const section_desc &section);

        private:
            /// <summary>
            /// The tooltip of the section 'key' names; "" for a key no section has.
            /// </summary>
            [[nodiscard]] std::string_view hint_of(std::string_view key) const noexcept;

            void draw_theme_row(editor_context &context);
            void draw_buttons();
            void draw_toggles();
            void draw_dropdowns();
            void draw_fields();
            void draw_marks();
            void draw_passive();
            void draw_icons();
            void draw_strips();

            /// <summary>
            /// The toolbar specimen's Snap: the icon-only button with its step field joined to its right, as the
            /// editor's.
            /// </summary>
            void draw_snap(kit::toolbar_strip &strip);

            void draw_popups();
            void draw_views();
            void draw_tree();
            void draw_table();
            void draw_lists();
            void draw_grid();
            void draw_colours();
            void draw_inspector();
            void draw_property_grid(f32 width);
            void draw_overlays(const kit::rect &area);
    };
}
