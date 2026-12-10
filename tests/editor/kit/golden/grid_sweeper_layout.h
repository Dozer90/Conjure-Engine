#pragma once

#include "editor_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

// The default layout on the Grid Sweeper scene the mockup shows (docs/design/04b_editor_widget_kit.md 3.16.10 item
// 5): the fixture of the structural comparison and the sweep in tests/editor/ui/test_default_layout.cpp, shared with
// the kit's goldens. The scene as the agent builds it (tests/editor/data/commands/build_grid_sweeper.json), then the
// mockup's moment: play paused with four pins, Cell (19) selected, a disabled cell, a console line of every level, and
// the workspace drawn as the editor layer draws it, the mockup's tabs open and the panels it shows in front.
//
// Main thread, one editor and one ImGui context per case.

struct ImGuiWindow;

namespace kit_test {

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// The guids build_grid_sweeper.json gives the board and the camera.
    /// </summary>
    inline constexpr std::string_view GRID_SWEEPER_BOARD = "74fcd624-2d0f-5f74-99c9-c4b8a9ed367d";
    inline constexpr std::string_view GRID_SWEEPER_CAMERA = "433b4e5a-4d2e-511f-8b6a-eb9ea80c88fe";
#endif

    /// <summary>
    /// The editor's client area at 100 % (3.16.3: the mockup's artboard less the operating system's caption).
    /// </summary>
    inline constexpr conjure::f32 GRID_SWEEPER_WIDTH = 1600.0f;
    inline constexpr conjure::f32 GRID_SWEEPER_HEIGHT = 867.0f;

    /// <summary>
    /// The panels the mockup shows as tabs that the default layout leaves closed (04_editor.md 3.14).
    /// </summary>
    inline constexpr std::array<std::string_view, 3> MOCKUP_TABS = {"profiler", "history", "ai_session"};

    /// <summary>
    /// The panels the mockup shows in front of their nodes.
    /// </summary>
    inline constexpr std::array<std::string_view, 5> MOCKUP_PANELS = {
        "viewport", "hierarchy", "inspector", "persist", "console",
    };

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// A line of the fixture's console.
    /// </summary>
    struct console_line {
        conjure::core::log_level level = conjure::core::log_level::INFO;
        std::string_view category = {};
        std::string_view text = {};
    };

    /// <summary>
    /// The console of the mockup's moment, one line of every level, oldest first: all the console holds.
    /// </summary>
    inline constexpr std::array<console_line, 6> GRID_SWEEPER_CONSOLE = {{
        {conjure::core::log_level::TRACE, "editor", "frame graph rebuilt"},
        {conjure::core::log_level::DEBUG, "assets", "watching assets://"},
        {conjure::core::log_level::INFO, "editor", "play started, scene snapshot taken"},
        {conjure::core::log_level::WARN, "audio", "clip 'audio/flag.ogg' not imported yet, using placeholder"},
        {conjure::core::log_level::ERR, "script", "CellBehaviour: no board found"},
        {conjure::core::log_level::FATAL, "renderer", "device lost"},
    }};

    /// <summary>
    /// The cells of the fixture the tests name: Cell (19) (selected, its position pinned and changed in play), Cell
    /// (7) (destroyed in play with a pin on it) and Cell (5) (disabled).
    /// </summary>
    struct grid_sweeper {
        std::string cell19 = {};
        std::string cell7 = {};
        std::string cell5 = {};
    };

    /// <summary>
    /// Builds the Grid Sweeper scene in 'editor' and brings it to the mockup's moment: a disabled cell, play started
    /// with four pins (a field, a component, an entity, and a field of an entity then destroyed in play, which Stop
    /// skips), the pinned field and a value it does not pin changed in play, play paused, Cell (19) selected, and the
    /// console holding GRID_SWEEPER_CONSOLE alone, whatever the build logged on the way.
    /// </summary>
    [[nodiscard]] grid_sweeper build_grid_sweeper(editor_test::headless_editor &editor);
#endif

    /// <summary>
    /// The workspace drawn as the editor layer draws it, one frame at a time, in a kit context of the test's own whose
    /// fonts are the bundled ones, so texts measure and draw as in the editor. Cannot be copied or moved.
    /// </summary>
    class grid_sweeper_layout final {
        private:
            editor_test::headless_editor &mEditor;
            conjure::editor::ui::editor_workspace &mWorkspace;
            conjure::editor::ui::imgui_frame_scope &mScope;
            conjure::editor::kit::kit_context &mKit;
            std::filesystem::path mFonts = {};
            conjure::f32 mScale = 1.0f;

        public:
            /// <summary>
            /// 'fonts' is editor_test::bundled_font_folder(), which starts an editor of its own: ask for it before the
            /// test's editor exists (one window per process).
            /// </summary>
            grid_sweeper_layout(
              editor_test::headless_editor &editor,
              conjure::editor::ui::editor_workspace &workspace,
              conjure::editor::ui::imgui_frame_scope &scope,
              conjure::editor::kit::kit_context &kit,
              std::filesystem::path fonts
            );
            ~grid_sweeper_layout();

            grid_sweeper_layout(const grid_sweeper_layout &) = delete;
            grid_sweeper_layout &operator=(const grid_sweeper_layout &) = delete;
            grid_sweeper_layout(grid_sweeper_layout &&) = delete;
            grid_sweeper_layout &operator=(grid_sweeper_layout &&) = delete;

        public:
            /// <summary>
            /// One frame: the workspace updated and drawn inside a kit frame.
            /// </summary>
            void frame();

            void frames(int count);

            /// <summary>
            /// The pointer off the display for one frame, so nothing shows its hover.
            /// </summary>
            void away();

            /// <summary>
            /// Shows a theme at the current UI scale: the editor's active theme, the kit's tokens and the bundled fonts
            /// baked at that scale, then frames enough for the dock layout and the toolbar's centred cluster to settle.
            /// </summary>
            void show(std::string_view theme);

            /// <summary>
            /// Shows a theme at a UI scale, which becomes the current one, over the display as it is (the sweeps draw
            /// every scale in the 100 % client area; arrange_golden() sizes the display to the scale).
            /// </summary>
            void show(std::string_view theme, conjure::f32 scale);

            /// <summary>
            /// The default layout at a UI scale over a display of the client area times that scale (whole pixels): the
            /// fonts baked at it, the layout reset so its regions scale too, then the goldens' arrangement (the
            /// mockup's moment): its tabs open, its panels in front of their nodes, the pointer away and the
            /// Hierarchy's tree at its top (the scene's row first, as the mockup draws it), at rest: the overlay
            /// scrollbar the scroll showed has faded. Shows 'theme'.
            /// </summary>
            void arrange_golden(std::string_view theme, conjure::f32 scale);

            /// <summary>
            /// The UI scale arrange_golden() last set.
            /// </summary>
            [[nodiscard]] conjure::f32 scale() const noexcept {
                return mScale;
            }

            /// <summary>
            /// The last frame's first record item of a kind and key; nullptr when none.
            /// </summary>
            [[nodiscard]] const conjure::editor::kit::record_item *find(
              conjure::editor::kit::widget_kind kind,
              std::string_view key
            ) const;

            /// <summary>
            /// How many record items of a kind the last frame drew.
            /// </summary>
            [[nodiscard]] conjure::usize count(conjure::editor::kit::widget_kind kind) const;

            /// <summary>
            /// The Hierarchy's tree's child window, found by the view's record item; nullptr when it was not drawn.
            /// </summary>
            [[nodiscard]] ImGuiWindow *hierarchy_tree() const;

        private:
            void bake(std::string_view theme);
    };
}
