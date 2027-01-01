#pragma once

#include "conjure/testing/soft_raster.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/imgui_frame_scope.h"

#include "editor/kit/item_probe.h"

#include <cmath>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

// Support for the widget kit's tests (docs/design/04b_editor_widget_kit.md 3.16.10): a headless kit frame, the probe
// of the stock-item counter and draw probes that look at what a frame painted.

struct ImDrawList;
struct ImGuiWindow;
enum ImGuiKey : int;

namespace kit_test {

    /// <summary>
    /// A built-in theme by name; fails the case when there is none.
    /// </summary>
    [[nodiscard]] const conjure::editor::theme &builtin(std::string_view name);

    /// <summary>
    /// The names of every built-in theme in builtin_themes()' order, a view that allocates nothing: the per-theme
    /// sweeps run the nine added themes as they do the six originals (editor UX round 2, OWNER ADDENDUM: more built-in
    /// themes). The goldens and the structural references stay on the first six (GOLDEN_THEMES).
    /// </summary>
    [[nodiscard]] inline auto builtin_theme_names() {
        return conjure::editor::builtin_themes() |
          std::views::transform([](const conjure::editor::theme &entry) { return std::string_view(entry.name); });
    }

    /// <summary>
    /// Fails the running case, from now on, for every mistake the current ImGui context finds. ImGui repairs most of
    /// them and only logs the line, such as an id pushed in one window and popped in another.
    /// </summary>
    void fail_on_imgui_errors();

    /// <summary>
    /// A headless kit frame: an ImGui context (imgui_frame_scope) at a display size, a current kit context with a
    /// theme applied (Midnight by default), and frame() that runs a body inside one window covering the display.
    /// </summary>
    class kit_test_frame {
        private:
            conjure::editor::ui::imgui_frame_scope mScope;
            conjure::editor::kit::kit_context mKit;
            conjure::editor::kit::current_kit_scope mCurrent;
            conjure::editor::kit::canary_report mCanary = {};

        public:
            explicit kit_test_frame(conjure::math::vec2 displaySize = conjure::math::vec2(800.0f, 600.0f));
            ~kit_test_frame();

            kit_test_frame(const kit_test_frame &) = delete;
            kit_test_frame &operator=(const kit_test_frame &) = delete;
            kit_test_frame(kit_test_frame &&) = delete;
            kit_test_frame &operator=(kit_test_frame &&) = delete;

        public:
            /// <summary>
            /// One frame: NewFrame, kit begin_frame, a borderless window "Kit" at the origin covering the display with
            /// no padding, the body, kit end_frame and Render. Returns the window. The body is called in place, never
            /// wrapped, so frame() adds no allocation of its own and a case may check that a steady frame allocates
            /// nothing: a std::function allocates on libstdc++ and libc++ for a lambda with more than 16 bytes of
            /// captures or any capture that is not trivially copyable, where MSVC's holds 48 bytes inline.
            /// </summary>
            template <typename BodyType>
            ImGuiWindow *frame(BodyType &&body) {
                ImGuiWindow *window = open_frame();
                body();
                close_frame();
                return window;
            }

            /// <summary>
            /// The mouse position and left button for the next frame.
            /// </summary>
            void set_mouse(const conjure::math::vec2 &position, bool leftDown);

            /// <summary>
            /// What the last frame's kit end_frame() counted (zero while the canary is off).
            /// </summary>
            [[nodiscard]] const conjure::editor::kit::canary_report &last_canary() const noexcept {
                return mCanary;
            }

            [[nodiscard]] conjure::editor::kit::kit_context &kit() noexcept {
                return mKit;
            }

            [[nodiscard]] conjure::editor::ui::imgui_frame_scope &scope() noexcept {
                return mScope;
            }

        private:
            /// <summary>
            /// frame() up to its body: NewFrame, kit begin_frame and the window "Kit" begun. Returns the window.
            /// </summary>
            [[nodiscard]] ImGuiWindow *open_frame();

            /// <summary>
            /// frame() after its body: the window ended, kit end_frame (its canary report kept) and Render.
            /// </summary>
            void close_frame();
    };

    /// <summary>
    /// Installs the stock-item counter's probe for its lifetime and turns on ImGui's item hooks in the current context.
    /// A stock item is a labelled item ImGui reported through ItemInfo outside a kit widget, window registrations
    /// excluded; kit items are those registered inside a kit widget.
    /// </summary>
    class kit_probe_scope final : public conjure::editor::kit::detail::item_probe {
        private:
            conjure::editor::kit::detail::item_probe *mPrevious = nullptr;
            std::vector<std::string> mStockLabels = {};
            conjure::u32 mStockItems = 0;
            conjure::u32 mKitItems = 0;
            conjure::u32 mItemAdds = 0;
            conjure::u32 mWindowEvents = 0;
            bool mHooksBefore = false;

        public:
            kit_probe_scope();
            ~kit_probe_scope() override;

            kit_probe_scope(const kit_probe_scope &) = delete;
            kit_probe_scope &operator=(const kit_probe_scope &) = delete;
            kit_probe_scope(kit_probe_scope &&) = delete;
            kit_probe_scope &operator=(kit_probe_scope &&) = delete;

        public:
            void on_item(const conjure::editor::kit::detail::item_event &event) override;

            /// <summary>
            /// Forgets the counts so far (a new frame).
            /// </summary>
            void reset() noexcept;

            [[nodiscard]] conjure::u32 stock_items() const noexcept {
                return mStockItems;
            }

            [[nodiscard]] const std::vector<std::string> &stock_labels() const noexcept {
                return mStockLabels;
            }

            [[nodiscard]] conjure::u32 kit_items() const noexcept {
                return mKitItems;
            }

            [[nodiscard]] conjure::u32 item_adds() const noexcept {
                return mItemAdds;
            }

            [[nodiscard]] conjure::u32 window_events() const noexcept {
                return mWindowEvents;
            }
    };

    /// <summary>
    /// The vertices of a draw list in exactly this colour.
    /// </summary>
    [[nodiscard]] conjure::usize count_vertices(
      const ImDrawList &drawList,
      const conjure::editor::theme_colour &colour
    );

    /// <summary>
    /// The bounding rectangle of the vertices of a draw list in exactly this colour (empty when there are none).
    /// </summary>
    [[nodiscard]] conjure::editor::kit::rect vertex_bounds(
      const ImDrawList &drawList,
      const conjure::editor::theme_colour &colour
    );

    /// <summary>
    /// The bounding rectangle of the vertices from index 'first' to the end of a draw list (empty when there are none).
    /// </summary>
    [[nodiscard]] conjure::editor::kit::rect vertex_bounds_from(const ImDrawList &drawList, conjure::usize first);

    /// <summary>
    /// How far a painted edge may lie from its place on another processor, in pixels. ImGui moves an anti-aliased
    /// edge along a normal it scales with the processor's approximate reciprocal square root, which is right to 1 part
    /// in 2,700 and whose last digits differ between makers. Two such steps over the 2 px of a stroke stay below it.
    /// </summary>
    inline constexpr conjure::f32 EDGE_ROUNDING = 0.002f;

    /// <summary>
    /// True when every edge of 'actual' lies within 'tolerance' (and EDGE_ROUNDING) of the same edge of 'expected': a
    /// rounded fill's opaque vertices sit half a pixel inside its rectangle, anti-aliasing's fringe (transparent)
    /// outside it.
    /// </summary>
    [[nodiscard]] bool near(
      const conjure::editor::kit::rect &actual,
      const conjure::editor::kit::rect &expected,
      conjure::f32 tolerance = 1.0f
    ) noexcept;

    /// <summary>
    /// The last frame's draw data rasterised over opaque black (soft_raster, clip rectangles included) at the frame's
    /// display size, with ImGui's font atlas registered for its glyphs and anti-aliased lines.
    /// </summary>
    [[nodiscard]] conjure::testing::soft_raster rasterise_last_frame(kit_test_frame &frame);

    /// <summary>
    /// From a property row's label to its values in pixels (#419, 04b 3.16.12): 3 px, the divider's line, then the 10
    /// px the values have at the row's other end, at the tokens' scale. The divider's drag strip is all of it.
    /// </summary>
    [[nodiscard]] inline conjure::f32 label_gap(const conjure::editor::kit::token_set &tokens) {
        using conjure::editor::kit::metric;
        return std::floor(tokens.px(metric::GAP_ROW) * 0.5f) + tokens.px(metric::LINE_WIDTH) +
          tokens.px(metric::PAD_CONTROL);
    }

    /// <summary>
    /// The draw list of the kit test window of the last frame.
    /// </summary>
    [[nodiscard]] const ImDrawList &window_draw_list(const ImGuiWindow *window);

    /// <summary>
    /// Types UTF-8 text into the current ImGui context's input queue for the next frame.
    /// </summary>
    void type_text(const char *text);

    /// <summary>
    /// Carries 'payload' as a tile dragged out of another window does (kit::dragged_tile), without that window: call it
    /// in every frame the left button is held, before the target is drawn. In the frame of the release the payload is
    /// still there.
    /// </summary>
    void carry_tile(std::string_view payload);

    /// <summary>
    /// A key event for the next frame (down or up).
    /// </summary>
    void key(ImGuiKey which, bool down);

    /// <summary>
    /// The vertices of every window's draw list in the canary colour (magenta with an alpha other than 0 and 255),
    /// the foreground and background lists included.
    /// </summary>
    [[nodiscard]] conjure::usize canary_vertices();
}
