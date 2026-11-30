#pragma once

#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/theme.h"

#include <imgui.h>

#include <filesystem>
#include <string_view>
#include <vector>

// Helpers of the UI tests that look at what was drawn (docs/design/04_editor.md 3.15): the vertices of a window's draw
// list in a theme colour, the widths of the glyphs drawn in one, the two test fonts the theme tests tell apart by
// their glyphs (font_test_support.h): a narrow "Inter" and a wide "Fira Code", and the kit context the surfaces drawn
// with the widget kit need when a test draws them without an editor_layer (04b 3.16.11: the toolbar, the status bar).

struct ImGuiWindow;

namespace editor_test {

    /// <summary>
    /// The test fonts' glyph boxes in font units: the UI font's are TEST_FONT_BOX_WIDTH wide, the monospace font's
    /// this wide (both 1000 units to the em).
    /// </summary>
    inline constexpr conjure::u16 WIDE_BOX_WIDTH = 900;
    inline constexpr conjure::u16 WIDE_ADVANCE = 1000;

    /// <summary>
    /// A theme colour as ImGui packs it in a vertex (straight alpha, sRGB as written).
    /// </summary>
    [[nodiscard]] ImU32 packed_colour(const conjure::editor::theme_colour &colour) noexcept;

    /// <summary>
    /// A theme colour as the float colour ImGui's and ImGuizmo's styles hold.
    /// </summary>
    [[nodiscard]] ImVec4 style_colour_of(const conjure::editor::theme_colour &colour) noexcept;

    /// <summary>
    /// The monospace font of the current ImGui context's atlas: the font whose config name starts with the kit's
    /// MONO_FONT_TAG (kit/text/font_loader.h), or nullptr when none is loaded or there is no context.
    /// </summary>
    [[nodiscard]] ImFont *mono_font() noexcept;

    /// <summary>
    /// The window whose name contains 'part' (a child window's name is "<parent>/<child>_<id>"); nullptr when none.
    /// </summary>
    [[nodiscard]] ImGuiWindow *find_window_containing(std::string_view part);

    /// <summary>
    /// The vertices of a window's draw list in exactly this colour (0 without the window).
    /// </summary>
    [[nodiscard]] conjure::usize count_vertices(const ImGuiWindow *window, const conjure::editor::theme_colour &colour);

    /// <summary>
    /// The text vertices of a window's draw list in exactly this colour: those that sample a glyph of the font atlas
    /// rather than its white pixel (shapes), over the window and its child windows (0 without the window).
    /// </summary>
    [[nodiscard]] conjure::usize count_text_vertices(
      const ImGuiWindow *window,
      const conjure::editor::theme_colour &colour
    );

    /// <summary>
    /// The widths of the glyph quads a window's draw list holds in this colour: every four consecutive vertices of
    /// the colour whose first two share a y (ImGui writes a glyph as a quad, top edge first).
    /// </summary>
    [[nodiscard]] std::vector<conjure::f32> glyph_widths(
      const ImGuiWindow *window,
      const conjure::editor::theme_colour &colour
    );

    /// <summary>
    /// Writes the narrow "Inter" (in its three weights) and the wide "Fira Code" test fonts into 'folder' and bakes
    /// them into the current ImGui context's atlas through the kit's typography (outside a frame): the editor's UI and
    /// monospace fonts at 13 px first, so the monospace font has the MONO_FONT_TAG, then the ten type roles.
    /// </summary>
    void load_test_fonts(const std::filesystem::path &folder);

    /// <summary>
    /// A kit context for a test that draws kit surfaces (the toolbar, the status bar, a workspace) without an
    /// editor_layer, which owns the editor's: current for its lifetime, Midnight applied, the canary on and the global
    /// stock style CANARY (04b 3.16.7),
    /// and measuring with fixed_text_metrics until load_fonts() bakes real fonts, so widths are deterministic and texts
    /// are recorded without fonts. Make it after the imgui_frame_scope, so its style lands in that scope's context.
    /// kit_frame brackets its frames.
    /// </summary>
    class ui_kit final {
        private:
            conjure::editor::kit::fixed_text_metrics mMetrics{};
            conjure::editor::kit::kit_context mKit;
            conjure::editor::kit::current_kit_scope mCurrent;

        public:
            ui_kit();
            ~ui_kit();

            ui_kit(const ui_kit &) = delete;
            ui_kit &operator=(const ui_kit &) = delete;

        public:
            [[nodiscard]] conjure::editor::kit::kit_context &kit() noexcept {
                return mKit;
            }

            /// <summary>
            /// Writes the test fonts into 'folder' (load_test_fonts' narrow "Inter" and wide "Fira Code"), bakes the
            /// kit's ten type roles from them into the current ImGui context's atlas and measures with them from now
            /// on. Outside a frame.
            /// </summary>
            void load_fonts(const std::filesystem::path &folder);
    };

    /// <summary>
    /// One kit frame of the current kit context, inside an ImGui frame: the theme the editor shows applied when it
    /// differs from the kit's, begin_frame when made and end_frame when it ends, as editor_layer brackets the
    /// workspace. Nothing without a current kit context.
    /// </summary>
    class kit_frame final {
        private:
            conjure::editor::kit::kit_context *mKit = nullptr;

        public:
            explicit kit_frame(const conjure::editor::editor_context &context);
            ~kit_frame();

            kit_frame(const kit_frame &) = delete;
            kit_frame &operator=(const kit_frame &) = delete;
    };
}
