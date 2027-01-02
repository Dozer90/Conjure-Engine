#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"

#include "editor/kit/typography.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <set>
#include <utility>
#include <vector>

// containers.h (docs/design/04b_editor_widget_kit.md 3.16.5): the toolbar strip (sizes, placement, the spacers and
// their one-frame cache, separators, slots), its groups (the segmented track behind its widgets), the status strip
// (pure arrangement and painting), steady frames without allocations, and no stock ImGui; the panel shell and the
// dock chrome's parts (3.16.8): tab widths, the spelt window names, the plain shell, its content and footer, the
// NewFrame hooks and the dockspace's scope. The chrome in a workspace is tested with editor_panel.h.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr f32 CAPTION_CELL = 11.0f * 0.6f;      // one character of the 11 px caption in fixed_text_metrics

    [[nodiscard]] theme_colour colour_of(kit_test::kit_test_frame &frame, colour_token token) {
        return frame.kit().tokens().colour(token);
    }

    [[nodiscard]] const record_item &recorded(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = frame.kit().record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// The glyph a cut text ends with in a font: the ellipsis character, or the full stop of the three dots the
    /// typography draws when the font has none.
    /// </summary>
    [[nodiscard]] const ImFontGlyph *ellipsis_glyph(ImFont *font) {
        REQUIRE(font != nullptr);
        const ImFontGlyph *glyph = font->FindGlyphNoFallback(static_cast<ImWchar>(0x2026));
        return glyph != nullptr ? glyph : font->FindGlyphNoFallback(static_cast<ImWchar>('.'));
    }

    /// <summary>
    /// The quads of a glyph in a draw list: each has one vertex at the glyph's top-left corner of the atlas.
    /// </summary>
    [[nodiscard]] usize glyph_quads(const ImDrawList &drawList, const ImFontGlyph &glyph) {
        usize count = 0;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            if (vertex.uv.x == glyph.U0 && vertex.uv.y == glyph.V0) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// The first vertex written in a colour (the order things were painted in); the vertex count when none.
    /// </summary>
    [[nodiscard]] usize first_written(const ImDrawList &drawList, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        for (int index = 0; index < drawList.VtxBuffer.Size; ++index) {
            if (drawList.VtxBuffer[index].col == packed) {
                return static_cast<usize>(index);
            }
        }
        return static_cast<usize>(drawList.VtxBuffer.Size);
    }

    /// <summary>
    /// Where a colour is first drawn: the position in the draw list's index order (the order the renderer draws, which
    /// a splitter rearranges while the vertices keep the order they were written in) of the first index of a vertex in
    /// that colour; the index count when none.
    /// </summary>
    [[nodiscard]] usize first_drawn(const ImDrawList &drawList, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        for (const ImDrawCmd &command : drawList.CmdBuffer) {
            for (u32 offset = 0; offset < command.ElemCount; ++offset) {
                const u32 position = command.IdxOffset + offset;
                const u32 vertex = drawList.IdxBuffer[static_cast<int>(position)] + command.VtxOffset;
                if (drawList.VtxBuffer[static_cast<int>(vertex)].col == packed) {
                    return position;
                }
            }
        }
        return static_cast<usize>(drawList.IdxBuffer.Size);
    }

    /// <summary>
    /// The mockup's toolbar: the tools group, Pivot and Snap, a spacer, the play group, the state text and the Persist
    /// pill, a spacer, Undo, Redo, a separator and Layout (3.16.3).
    /// </summary>
    void mockup_toolbar() {
        toolbar_strip strip("toolbar", strip_size::MAIN);
        {
            const toolbar_group tools(strip, group_look::SEGMENTED);
            for (const std::string_view icon : {"tool.select", "tool.move", "tool.rotate", "tool.scale", "tool.rect"}) {
                (void) toggle(icon, {.icon = icon, .on = icon == "tool.move"});
            }
        }
        (void) button("pivot", {.label = "Pivot", .detail = "Local"});
        (void) button("snap", {.label = "Snap", .icon = "snap.grid", .detail = "0.5", .monoDetail = true});
        (void) strip.spacer();
        {
            const toolbar_group play(strip, group_look::SEGMENTED);
            for (const std::string_view icon : {"play.play", "play.pause", "play.step", "play.stop"}) {
                const toggle_props props = {
                  .icon = icon,
                  .size = icon_button_size::PLAY,
                  .iconSize = metric::ICON,
                  .emphasis = tone::PLAY,
                  .on = icon == "play.pause",
                };
                (void) toggle(icon, props);
            }
        }
        label({.text = "Playing, paused", .colour = colour_token::PLAY});
        (void) button("persist", {.label = "Persist 4", .icon = "persist.pin", .emphasis = tone::PERSIST});
        (void) strip.spacer();
        (void) icon_button("undo", {.icon = "history.undo"});
        (void) icon_button("redo", {.icon = "history.redo"});
        strip.separator();
        (void) button("layout", {.label = "Layout", .detail = "Default", .dropdown = true});
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("to_string - the bar edges") {
        CHECK(to_string(bar_edge::TOP) == "top");
        CHECK(to_string(bar_edge::BOTTOM) == "bottom");
        CHECK(to_string(static_cast<bar_edge>(9)).empty());
    }

    TEST_CASE("viewport_bar - borderless bars without padding at the top and the bottom, reserving the work area") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool topVisible = false;
        bool bottomVisible = false;
        const std::function<void()> body = [&] {
            {
                const viewport_bar top("##top_bar", bar_edge::TOP, 41.0f);
                topVisible = top.visible();
                CHECK(top.name() == "##top_bar");
                label({.text = "top"});
            }
            {
                const viewport_bar bottom("##bottom_bar", bar_edge::BOTTOM, 24.0f, false);
                bottomVisible = bottom.visible();
                label({.text = "bottom"});
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(topVisible);
        CHECK(bottomVisible);
        const ImGuiWindow *top = ImGui::FindWindowByName("##top_bar");
        const ImGuiWindow *bottom = ImGui::FindWindowByName("##bottom_bar");
        REQUIRE(top != nullptr);
        REQUIRE(bottom != nullptr);
        CHECK(top->Pos.x == 0.0f);
        CHECK(top->Pos.y == 0.0f);
        CHECK(top->Size.x == 800.0f);
        CHECK(top->Size.y == 41.0f);
        CHECK(bottom->Pos.y == 600.0f - 24.0f);
        CHECK(bottom->Size.y == 24.0f);
        for (const ImGuiWindow *window : {top, bottom}) {
            CHECK(window->WindowPadding.x == 0.0f);
            CHECK(window->WindowPadding.y == 0.0f);
            CHECK(window->WindowBorderSize == 0.0f);
            CHECK((window->Flags & ImGuiWindowFlags_NoDocking) != 0);
            CHECK((window->Flags & ImGuiWindowFlags_NoMove) != 0);
            CHECK((window->Flags & ImGuiWindowFlags_NoScrollbar) != 0);
            CHECK((window->Flags & ImGuiWindowFlags_NoSavedSettings) != 0);
        }
        // Keyboard navigation reaches the top bar (the toolbar) and not the bottom one (the status bar).
        CHECK((top->Flags & ImGuiWindowFlags_NoNav) == 0);
        CHECK((bottom->Flags & ImGuiWindowFlags_NoNav) != 0);
        // A widget inside goes at the bar's corner, and the bars are taken from the work area.
        const record_item *inside = nullptr;
        for (const record_item &item : frame.kit().record().items()) {
            inside = frame.kit().record().text_of(item) == "top" ? &item : inside;
        }
        REQUIRE(inside != nullptr);
        CHECK(inside->bounds.min == math::vec2(0.0f, 0.0f));
        CHECK(ImGui::GetMainViewport()->WorkPos.y == 41.0f);
        CHECK(ImGui::GetMainViewport()->WorkSize.y == 600.0f - 41.0f - 24.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("viewport_bar - an empty or too long name asserts, and the bar still opens under the kit's name or cut") {
        kit_test::kit_test_frame frame;
        const std::string tooLong(MAX_BAR_NAME + 10, 'x');
        (void) frame.frame([&] {
            CONJURE_CHECK_ASSERTS((void) viewport_bar(std::string_view(), bar_edge::TOP, 20.0f));
            CONJURE_CHECK_ASSERTS(CHECK(viewport_bar(tooLong, bar_edge::BOTTOM, 20.0f).name().size() == MAX_BAR_NAME));
        });
        CHECK(ImGui::FindWindowByName("##kit_viewport_bar") != nullptr);
        CHECK(ImGui::FindWindowByName(std::string(MAX_BAR_NAME, 'x').c_str()) != nullptr);
    }

    TEST_CASE("screen - covers the work area behind every window, its column centred by the padding, at any scale") {
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            kit_test::kit_test_frame frame(math::vec2(1600.0f, 900.0f));
            const fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), uiScale);
            const token_set &tokens = frame.kit().tokens();
            const ImGuiStyle before = ImGui::GetStyle();
            bool visible = false;
            math::vec2 spacing(0.0f, 0.0f);
            const std::function<void()> body = [&] {
                // A bar along the top first: the screen takes the work area it leaves.
                {
                    const viewport_bar top("##top_bar", bar_edge::TOP, 40.0f);
                }
                const screen shown("Start###kit_test_screen", {.columnWidth = 560.0f, .margin = 24.0f});
                visible = shown.visible();
                CHECK(shown.name() == "Start###kit_test_screen");
                spacing = math::vec2(ImGui::GetStyle().ItemSpacing.x, ImGui::GetStyle().ItemSpacing.y);
                label({.text = "first"});
                label({.text = "second"});
            };
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(visible);
            const ImGuiWindow *window = ImGui::FindWindowByName("Start###kit_test_screen");
            REQUIRE(window != nullptr);
            // Over the work area the bar left.
            CHECK(window->Pos.x == 0.0f);
            CHECK(window->Pos.y == 40.0f);
            CHECK(window->Size.x == 1600.0f);
            CHECK(window->Size.y == 900.0f - 40.0f);
            for (const ImGuiWindowFlags flag : {
              ImGuiWindowFlags_NoTitleBar, ImGuiWindowFlags_NoMove, ImGuiWindowFlags_NoResize,
              ImGuiWindowFlags_NoSavedSettings, ImGuiWindowFlags_NoDocking, ImGuiWindowFlags_NoBringToFrontOnFocus,
            }) {
                CHECK((window->Flags & flag) != 0);
            }
            // The column: its width centred, the margin above; widgets GAP_ROW apart inside.
            const f32 column = std::round(560.0f * uiScale);
            const f32 margin = std::round(24.0f * uiScale);
            const f32 side = std::floor((1600.0f - column) * 0.5f);
            CHECK(window->WindowPadding.x == side);
            CHECK(window->WindowPadding.y == margin);
            CHECK(spacing == math::vec2(tokens.px(metric::GAP_ROW), tokens.px(metric::GAP_ROW)));
            const record_item *first = nullptr;
            const record_item *second = nullptr;
            for (const record_item &item : frame.kit().record().items()) {
                first = frame.kit().record().text_of(item) == "first" ? &item : first;
                second = frame.kit().record().text_of(item) == "second" ? &item : second;
            }
            REQUIRE(first != nullptr);
            REQUIRE(second != nullptr);
            CHECK(first->bounds.min == math::vec2(side, 40.0f + margin));
            CHECK(second->bounds.min.y == first->bounds.max.y + tokens.px(metric::GAP_ROW));
            // The style is the frame's again once the screen closes.
            CHECK(ImGui::GetStyle().ItemSpacing.x == before.ItemSpacing.x);
            CHECK(ImGui::GetStyle().ItemSpacing.y == before.ItemSpacing.y);
            CHECK(ImGui::GetStyle().WindowPadding.x == before.WindowPadding.x);
            CHECK(ImGui::GetStyle().WindowPadding.y == before.WindowPadding.y);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("screen - a narrow work area keeps the margins, a column of 0 takes the width, bad sizes are none") {
        kit_test::kit_test_frame frame(math::vec2(400.0f, 300.0f));
        struct expectation {
            screen_props props = {};
            f32 side = 0.0f;
            f32 top = 0.0f;
        };
        const std::array<expectation, 5> cases = {{
            // Narrower than the column and two margins: the margins stay.
            {{.columnWidth = 560.0f, .margin = 24.0f}, 24.0f, 24.0f},
            // No column: the whole width, inside the margins.
            {{.columnWidth = 0.0f, .margin = 10.0f}, 10.0f, 10.0f},
            // A column narrower than the work area is centred.
            {{.columnWidth = 200.0f, .margin = 24.0f}, 100.0f, 24.0f},
            // Sizes that are not finite or not positive are none.
            {{.columnWidth = -50.0f, .margin = -5.0f}, 0.0f, 0.0f},
            {{.columnWidth = std::numeric_limits<f32>::quiet_NaN(), .margin = std::numeric_limits<f32>::infinity()},
             0.0f, 0.0f},
        }};
        for (usize index = 0; index < cases.size(); ++index) {
            CAPTURE(index);
            const expectation &expected = cases[index];
            const std::function<void()> body = [&] {
                const screen shown("##narrow_screen", expected.props);
            };
            (void) frame.frame(body);
            (void) frame.frame(body);
            const ImGuiWindow *window = ImGui::FindWindowByName("##narrow_screen");
            REQUIRE(window != nullptr);
            CHECK(window->WindowPadding.x == expected.side);
            CHECK(window->WindowPadding.y == expected.top);
        }
    }

    TEST_CASE("screen - an empty or too long name asserts, and the screen still opens under the kit's name or cut") {
        kit_test::kit_test_frame frame;
        const std::string tooLong(MAX_BAR_NAME + 10, 'y');
        (void) frame.frame([&] {
            CONJURE_CHECK_ASSERTS((void) screen(std::string_view()));
            CONJURE_CHECK_ASSERTS(CHECK(screen(tooLong).name().size() == MAX_BAR_NAME));
        });
        CHECK(ImGui::FindWindowByName("##kit_screen") != nullptr);
        CHECK(ImGui::FindWindowByName(std::string(MAX_BAR_NAME, 'y').c_str()) != nullptr);
    }

    TEST_CASE("height_of and to_string - strips are 40, 32 and 30 tall") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(height_of(strip_size::MAIN, tokens) == 40.0f);
        CHECK(height_of(strip_size::SUB, tokens) == 32.0f);
        CHECK(height_of(strip_size::TOOL, tokens) == 30.0f);
        CHECK(height_of(strip_size::MAIN, make_token_set(kit_test::builtin("Midnight"), 1.5f)) == 60.0f);
        CHECK(to_string(strip_size::MAIN) == "main");
        CHECK(to_string(strip_size::SUB) == "sub");
        CHECK(to_string(strip_size::TOOL) == "tool");
        CHECK(to_string(static_cast<strip_size>(9)).empty());
    }

    TEST_CASE("toolbar_strip - spans the line, fills MAIN, draws its line2 below and places widgets left to right") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        rect bounds = {};
        math::vec2 after(0.0f, 0.0f);
        const ImGuiWindow *window = frame.frame([&] {
            {
                toolbar_strip strip("toolbar", strip_size::MAIN);
                bounds = strip.bounds();
                CHECK(frame.kit().host() == &strip);
                (void) button("pivot", {.label = "Pivot", .detail = "Local"});
                (void) icon_button("undo", {.icon = "history.undo"});
                CHECK(strip.next_start() == doctest::Approx(10.0f + 98.0f + 10.0f + 28.0f + 10.0f));
            }
            CHECK(frame.kit().host() == nullptr);
            after = layout_cursor();
            (void) button("below", {.label = "Below"});
        });
        CHECK(bounds == rect::at(math::vec2(0.0f, 0.0f), math::vec2(800.0f, 40.0f)));
        const record_item &strip = recorded(frame, "toolbar");
        CHECK(strip.kind == widget_kind::CONTAINER);
        CHECK(strip.bounds == rect::at(math::vec2(0.0f, 0.0f), math::vec2(800.0f, 41.0f)));
        CHECK(strip.line == colour_token::LINE2);
        // Padding 10, gap 10, centred in the 40 px strip.
        CHECK(recorded(frame, "pivot").bounds == rect::at(math::vec2(10.0f, 7.0f), math::vec2(98.0f, 26.0f)));
        CHECK(recorded(frame, "undo").bounds == rect::at(math::vec2(118.0f, 7.0f), math::vec2(28.0f, 26.0f)));
        // The line below the strip, and the next widget under it.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::LINE2)) ==
          rect::at(math::vec2(0.0f, 40.0f), math::vec2(800.0f, 1.0f)));
        CHECK(after == math::vec2(0.0f, 41.0f));
        CHECK(recorded(frame, "below").bounds.min == math::vec2(0.0f, 41.0f));
        // The toolbar fill: Midnight's flat chrome.toolbar.
        const theme_colour toolbar = frame.kit().tokens().fill(fill_token::TOOLBAR).colour;
        CHECK(kit_test::vertex_bounds(drawList, toolbar) == bounds);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("toolbar_strip - SUB and TOOL keep the panel behind them, with their own padding and gaps") {
        kit_test::kit_test_frame frame;
        const ImGuiWindow *window = frame.frame([] {
            {
                toolbar_strip strip("view", strip_size::SUB);
                (void) button("2d", {.label = "2D", .height = control_height::SMALL});
                (void) button("ortho", {.label = "Orthographic", .height = control_height::SMALL});
            }
            {
                toolbar_strip strip("tools", strip_size::TOOL);
                (void) button("clear", {.label = "Clear all", .height = control_height::TINY});
            }
        });
        CHECK(recorded(frame, "view").bounds.height() == 33.0f);
        const rect twoD = recorded(frame, "2d").bounds;
        CHECK(twoD.min == math::vec2(8.0f, 4.0f));
        CHECK(recorded(frame, "ortho").bounds.min.x == twoD.max.x + 8.0f);
        CHECK(recorded(frame, "tools").bounds.min.y == 33.0f);
        CHECK(recorded(frame, "clear").bounds.min == math::vec2(10.0f, 33.0f + 4.0f));
        const theme_colour toolbar = frame.kit().tokens().fill(fill_token::TOOLBAR).colour;
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), toolbar) == 0);
    }

    TEST_CASE("toolbar_strip - two spacers centre the middle cluster from the second frame, the first frame hides it") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 200.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool hidden = false;
        rect first = {};
        rect second = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                mockup_toolbar();
            });
        };
        (void) frame.frame([&] {
            toolbar_strip strip("probe", strip_size::TOOL);
            first = strip.spacer();
            hidden = strip.hidden();
            (void) button("after", {.label = "After"});
        });
        CHECK(hidden);
        CHECK(first.width() == 0.0f);
        CHECK_FALSE(recorded(frame, "after").has(item_state_flags::VISIBLE));
        (void) frame.frame([&] {
            toolbar_strip strip("probe", strip_size::TOOL);
            second = strip.spacer();
            hidden = strip.hidden();
            (void) button("after", {.label = "After"});
        });
        CHECK_FALSE(hidden);
        CHECK(recorded(frame, "after").has(item_state_flags::VISIBLE));

        // The spacer takes what the button, its gap (8 in a tool row) and the padding leave.
        CHECK(second.width() == doctest::Approx(1600.0f - 20.0f - 8.0f - recorded(frame, "after").bounds.width()));
        CHECK(recorded(frame, "after").bounds.max.x == doctest::Approx(1590.0f));

        draw();
        draw();
        const f32 snapEnd = recorded(frame, "snap").bounds.max.x;
        const f32 undoStart = recorded(frame, "undo").bounds.min.x;
        const f32 clusterStart = recorded(frame, "play.play").bounds.min.x - 2.0f;
        const f32 clusterEnd = recorded(frame, "persist").bounds.max.x;
        // The cluster between Snap and Undo, the two gaps around each spacer included, equal on both sides.
        CHECK(clusterStart - snapEnd == doctest::Approx(undoStart - clusterEnd).epsilon(0.001));
        CHECK(recorded(frame, "layout").bounds.max.x == doctest::Approx(1590.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("toolbar_group - the tools group is 152 x 30 on a sunken track painted behind its widgets") {
        kit_test::kit_test_frame frame;
        const ImGuiWindow *window = frame.frame([] {
            mockup_toolbar();
        });
        const record_item &select = recorded(frame, "tool.select");
        const record_item &rect5 = recorded(frame, "tool.rect");
        CHECK(select.bounds == rect::at(math::vec2(12.0f, 7.0f), math::vec2(28.0f, 26.0f)));
        CHECK(rect5.bounds.max.x == 160.0f);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const theme_colour sunken = colour_of(frame, colour_token::SUNKEN);
        // Both tracks: the tools group from x 10 and the play group, 30 tall at y 5 (rounded: half a pixel inside).
        const rect tracks = kit_test::vertex_bounds(drawList, sunken);
        CHECK(tracks.min.x == doctest::Approx(10.5f));
        CHECK(tracks.min.y == doctest::Approx(5.5f));
        CHECK(tracks.max.y == doctest::Approx(34.5f));
        CHECK(recorded(frame, "pivot").bounds.min.x == 172.0f);
        // Behind: the tracks are drawn before the on toggles' fills, though they were painted after them.
        const usize track = first_drawn(drawList, sunken);
        CHECK(track < first_drawn(drawList, colour_of(frame, colour_token::ACCENT_SOFT)));
        CHECK(track < first_drawn(drawList, colour_of(frame, colour_token::PLAY_SOFT)));
        CHECK(first_written(drawList, sunken) > first_written(drawList, colour_of(frame, colour_token::ACCENT_SOFT)));
        CHECK(frame.kit().splitter_depth() == 0);
    }

    TEST_CASE("toolbar_group - a PLAIN group clusters its widgets at the strip's gap, with no track") {
        kit_test::kit_test_frame frame;
        rect group = {};
        const ImGuiWindow *window = frame.frame([&] {
            toolbar_strip strip("strip", strip_size::MAIN);
            {
                const toolbar_group plain(strip, group_look::PLAIN);
                (void) icon_button("undo", {.icon = "history.undo"});
                (void) icon_button("redo", {.icon = "history.redo"});
                group = plain.bounds();
            }
            (void) icon_button("after", {.icon = "action.add"});
        });
        CHECK(recorded(frame, "undo").bounds.min.x == 10.0f);
        CHECK(recorded(frame, "redo").bounds.min.x == 48.0f);
        CHECK(group == rect::at(math::vec2(10.0f, 0.0f), math::vec2(66.0f, 40.0f)));
        CHECK(recorded(frame, "after").bounds.min.x == 86.0f);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::SUNKEN)) == 0);
    }

    TEST_CASE("toolbar_strip - separators are 1 x 20 in controlLine, slots take a fixed width of its full height") {
        kit_test::kit_test_frame frame;
        rect slot = {};
        (void) frame.frame([&] {
            toolbar_strip strip("strip", strip_size::MAIN);
            strip.separator();
            slot = strip.slot(100.0f);
            (void) strip.slot(-5.0f);
        });
        const std::span<const record_item> items = frame.kit().record().items();
        REQUIRE(items.size() == 2);
        CHECK(items[1].kind == widget_kind::SEPARATOR);
        CHECK(items[1].bounds == rect::at(math::vec2(10.0f, 10.0f), math::vec2(1.0f, 20.0f)));
        CHECK(items[1].fill == colour_token::CONTROL_LINE);
        CHECK(slot == rect::at(math::vec2(21.0f, 0.0f), math::vec2(100.0f, 40.0f)));
    }

    TEST_CASE("toolbar_group - a second group at once, or a spacer while one is open, asserts") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            toolbar_strip strip("strip", strip_size::MAIN);
            const toolbar_group first(strip, group_look::PLAIN);
            CONJURE_CHECK_ASSERTS((void) strip.spacer());
            CONJURE_CHECK_ASSERTS(strip.separator());
            CONJURE_CHECK_ASSERTS((void) strip.slot(10.0f));
            CONJURE_CHECK_ASSERTS(const toolbar_group second(strip, group_look::PLAIN));
        });
    }

    TEST_CASE("arrange_status - leading segments from the left, trailing ones from the right, gap 16, padding 10") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const std::array<status_segment, 5> segments = {{
            {.text = "Ready"},
            {.text = "4 changes", .icon = "persist.pin"},
            {.text = "AI port", .dot = true, .trailing = true},
            {.text = "D3D12", .trailing = true},
            {.text = "60 fps", .role = type_role::MONO_SMALL, .trailing = true},
        }};
        const math::vec2 ready = measure(segments[0], metrics, tokens);
        CHECK(ready.x == doctest::Approx(5.0f * CAPTION_CELL));
        CHECK(ready.y == 24.0f);
        CHECK(measure(segments[1], metrics, tokens).x == doctest::Approx(11.0f + 4.0f + 9.0f * CAPTION_CELL));
        CHECK(measure(segments[2], metrics, tokens).x == doctest::Approx(7.0f + 5.0f + 7.0f * CAPTION_CELL));
        const status_arrangement placed = arrange_status(segments, 0.0f, 1600.0f, metrics, tokens);
        REQUIRE(placed.count == 5);
        CHECK(placed.boxes[0].start == 10.0f);
        CHECK(placed.boxes[1].start == doctest::Approx(10.0f + 5.0f * CAPTION_CELL + 16.0f));
        CHECK(placed.boxes[4].end() == doctest::Approx(1590.0f));
        CHECK(placed.boxes[3].end() + 16.0f == doctest::Approx(placed.boxes[4].start));
        CHECK(placed.boxes[2].end() + 16.0f == doctest::Approx(placed.boxes[3].start));
        CHECK(placed.overflow == 0.0f);
        // Too narrow: the leading segments keep their sizes and the overflow says by how much.
        const status_arrangement narrow = arrange_status(segments, 0.0f, 100.0f, metrics, tokens);
        CHECK(narrow.overflow > 0.0f);
        CHECK(narrow.boxes[0].extent == doctest::Approx(5.0f * CAPTION_CELL));
        CHECK(arrange_status({}, 0.0f, 100.0f, metrics, tokens).count == 0);
    }

    TEST_CASE("status_strip - 24 tall on the status fill, each segment a label in its colour, with its dot or icon") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 200.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const ImGuiWindow *window = frame.frame([] {
            status_strip status("status");
            status.segment({.text = "Playing, paused"});
            status.segment({.text = "grid_sweeper.scene, unsaved changes", .colour = colour_token::STATUS_DIM});
            status.segment({.text = "4 changes persist on Stop", .icon = "persist.pin"});
            status.segment({.text = "AI port 47820, 1 client", .dot = true, .trailing = true});
            status.segment({.text = "60 fps", .role = type_role::MONO_SMALL, .trailing = true});
            CHECK(status.segments().size() == 5);
        });
        const record_item &strip = recorded(frame, "status");
        CHECK(strip.kind == widget_kind::CONTAINER);
        CHECK(strip.bounds == rect::at(math::vec2(0.0f, 0.0f), math::vec2(1600.0f, 24.0f)));
        const frame_record &record = frame.kit().record();
        CHECK(record.count(widget_kind::LABEL) == 5);
        std::array<const record_item *, 5> labels = {};
        usize found = 0;
        for (const record_item &item : record.items()) {
            if (item.kind == widget_kind::LABEL && found < labels.size()) {
                labels[found] = &item;
                ++found;
            }
        }
        REQUIRE(found == 5);
        CHECK(record.text_of(*labels[0]) == "Playing, paused");
        CHECK(labels[0]->text == colour_token::STATUS_TEXT);
        CHECK(labels[0]->role == type_role::CAPTION);
        CHECK(labels[0]->bounds.min.x == 10.0f);
        CHECK(labels[1]->text == colour_token::STATUS_DIM);
        // The pin before its text, the dot before the AI port.
        CHECK(labels[2]->bounds.min.x == doctest::Approx(labels[1]->bounds.max.x + 16.0f + 11.0f + 4.0f));
        CHECK(labels[4]->bounds.max.x == doctest::Approx(1590.0f));
        CHECK(labels[4]->role == type_role::MONO_SMALL);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::ONLINE)) > 0);
        CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::STATUS_TEXT)) > 0);
        const theme_colour status = frame.kit().tokens().fill(fill_token::STATUS).colour;
        CHECK(kit_test::vertex_bounds(drawList, status) == strip.bounds);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("status_strip - more than MAX_STATUS_SEGMENTS segments asserts and drops the rest") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            status_strip status("status");
            for (usize index = 0; index < MAX_STATUS_SEGMENTS; ++index) {
                status.segment({.text = "x"});
            }
            CONJURE_CHECK_ASSERTS(status.segment({.text = "one too many"}));
            CHECK(status.segments().size() == MAX_STATUS_SEGMENTS);
        });
    }

    TEST_CASE("containers - steady frames of the toolbar and the status strip allocate nothing") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 200.0f));
        const std::function<void()> body = [] {
            mockup_toolbar();
            status_strip status("status");
            status.segment({.text = "Playing, paused"});
            status.segment({.text = "60 fps", .role = type_role::MONO_SMALL, .trailing = true});
        };
        for (i32 warm = 0; warm < 3; ++warm) {
            (void) frame.frame(body);
        }
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        CHECK(frame.kit().splitter_depth() == 0);
    }

    TEST_CASE("containers - zero canary vertices and zero stock items in every strip, in every built-in theme "
      "[kit_conformance]") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 400.0f));
        frame.kit().set_canary_enabled(true);
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            probe.reset();
            (void) frame.frame([] {
                const stock_canary_scope canary;
                mockup_toolbar();
                {
                    toolbar_strip strip("view", strip_size::SUB);
                    (void) checkbox("grid", {.label = "Grid", .checked = true});
                    (void) strip.spacer();
                    strip.separator();
                }
                status_strip status("status");
                status.segment({.text = "Ready"});
            });
            CHECK(frame.last_canary().vertices == 0);
            CHECK(probe.stock_items() == 0);
            CHECK(probe.kit_items() > 0);
        }
    }

    TEST_CASE("regression - controls-fields-5 strip labels and status segments at a UI scale of 110 % draw whole") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 600.0f));
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        // At 110 % the glyph advances are not dyadic, so the edges of a slot placed for a text round its width.
        frame.kit().apply_theme(midnight, 1.1f);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.1f, folders));
        const ImFontGlyph *control = ellipsis_glyph(frame.kit().type().font(type_role::CONTROL));
        const ImFontGlyph *caption = ellipsis_glyph(frame.kit().type().font(type_role::CAPTION));
        REQUIRE(control != nullptr);
        REQUIRE(caption != nullptr);

        // The probe sees a cut: a caption a pixel narrower than it measures ends in the ellipsis.
        const ImGuiWindow *cut = frame.frame([&] {
            const math::vec2 size = frame.kit().metrics().measure(type_role::CAPTION, "Ready");
            const rect narrow = rect::at(math::vec2(100.0f, 100.0f), math::vec2(size.x - 1.0f, size.y));
            label({.text = "Ready", .role = type_role::CAPTION}, narrow);
        });
        CHECK(glyph_quads(kit_test::window_draw_list(cut), *caption) > 0);

        // Labels a strip places one after another (fractional starts), and segments a status strip places from both
        // ends: none is cut.
        constexpr std::array<std::string_view, 8> LABELS = {
          "Pivot", "Local", "Global", "Snap", "Layout", "Default", "Persist 4", "Move (W)",
        };
        const ImGuiWindow *window = frame.frame([&] {
            for (usize row = 0; row < LABELS.size(); ++row) {
                const id_scope ids(row);
                toolbar_strip strip("strip", strip_size::TOOL);
                for (usize index = 0; index < 12; ++index) {
                    label({.text = LABELS[(row + index) % LABELS.size()], .role = type_role::CONTROL});
                }
            }
            for (usize row = 0; row < LABELS.size(); ++row) {
                const id_scope ids(LABELS.size() + row);
                status_strip status("status");
                for (usize index = 0; index < LABELS.size(); ++index) {
                    status.segment({.text = LABELS[(row + index) % LABELS.size()], .trailing = index >= 4});
                }
            }
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(glyph_quads(drawList, *control) == 0);
        CHECK(glyph_quads(drawList, *caption) == 0);
    }

    TEST_CASE("regression - verifyB-2 a segmented group's layers never mark the window written") {
        kit_test::kit_test_frame frame;
        bool writtenByOpening = true;
        bool writtenByClosing = true;
        const ImGuiWindow *painted = frame.frame([&] {
            ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            toolbar_strip strip("strip", strip_size::MAIN);
            // Painting never marks the window written: right after Begin(), that would make IsItemHovered() say no for
            // the title bar or tab Begin() submitted. The group splits the draw list into layers when it opens and
            // paints its track behind its widgets when it closes; neither may mark it.
            window->WriteAccessed = false;
            {
                const toolbar_group group(strip, group_look::SEGMENTED);
                writtenByOpening = window->WriteAccessed;
                window->WriteAccessed = false;
            }
            writtenByClosing = window->WriteAccessed;
        });
        CHECK_FALSE(writtenByOpening);
        CHECK_FALSE(writtenByClosing);
        // The track was painted all the same.
        const theme_colour sunken = colour_of(frame, colour_token::SUNKEN);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(painted), sunken) > 0);
    }

    /*-------------------------------------------------------------------*/
    // Panel shells and the dock chrome (3.16.5, 3.16.8)

    TEST_CASE("tab_width - 12 + [12 icon + 6] + title + [6 + badge] + [6 + dot] + [6 + unsaved dot] + 12 + 1") {
        const fixed_text_metrics metrics{};
        const theme &midnight = kit_test::builtin("Midnight");
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            const token_set tokens = make_token_set(midnight, uiScale);
            const f32 title = metrics.measure(type_role::BODY, "Persist").x;
            const f32 padding = std::round(12.0f * uiScale);
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const f32 gap = tokens.px(metric::GAP_ROW);
            tab_decoration decoration = {};
            CHECK(tab_width("Persist", decoration, metrics, tokens) == std::ceil(padding * 2.0f + title + line));
            decoration.icon = "entity.scene";
            const f32 withIcon = std::ceil(padding * 2.0f + tokens.px(metric::ICON_SMALL) + gap + title + line);
            CHECK(tab_width("Persist", decoration, metrics, tokens) == withIcon);
            decoration.icon.clear();
            decoration.badge = "4";
            const f32 badge = measure(badge_props{"4", tone::PERSIST}, metrics, tokens).x;
            const f32 withBadge = std::ceil(padding * 2.0f + title + gap + badge + line);
            CHECK(tab_width("Persist", decoration, metrics, tokens) == withBadge);
            decoration.badge.clear();
            decoration.statusDot = true;
            const f32 dot = tokens.px(metric::STATUS_DOT);
            const f32 withDot = std::ceil(padding * 2.0f + title + gap + dot + line);
            CHECK(tab_width("Persist", decoration, metrics, tokens) == withDot);
            decoration.statusDot = false;
            decoration.unsaved = true;
            const f32 unsaved = tokens.px(metric::DOT);
            const f32 withUnsaved = std::ceil(padding * 2.0f + title + gap + unsaved + line);
            CHECK(tab_width("Persist", decoration, metrics, tokens) == withUnsaved);
            // Whole pixels, and an empty title still has its padding and divider.
            CHECK(tab_width("", tab_decoration{}, metrics, tokens) == padding * 2.0f + line);
            const f32 width = tab_width("Inspector", decoration, metrics, tokens);
            CHECK(width == std::ceil(width));
        }
        // At 100 % the mockup's own: "Scene" with its icon, 12 + 12 + 6 + text + 12 + 1.
        const token_set tokens = make_token_set(midnight, 1.0f);
        tab_decoration scene = {};
        scene.icon = "entity.scene";
        const f32 text = metrics.measure(type_role::BODY, "Scene").x;
        CHECK(tab_width("Scene", scene, metrics, tokens) == std::ceil(12.0f + 12.0f + 6.0f + text + 12.0f + 1.0f));
    }

    TEST_CASE("spell_window_name - spacers that spell the tab's width less one, then the window's identity") {
        // Each spacer is three bytes, U+E000 + k, which advances 2^k pixels.
        const auto spelt = [](std::string_view name) {
            u32 pixels = 0;
            usize index = 0;
            while (index + 2 < name.size() && static_cast<unsigned char>(name[index]) == 0xEE) {
                const u32 codepoint = ((static_cast<u32>(static_cast<unsigned char>(name[index])) & 0x0Fu) << 12) |
                  ((static_cast<u32>(static_cast<unsigned char>(name[index + 1])) & 0x3Fu) << 6) |
                  (static_cast<u32>(static_cast<unsigned char>(name[index + 2])) & 0x3Fu);
                pixels += 1u << (codepoint - CHROME_SPACER_FIRST);
                index += 3;
            }
            return std::make_pair(pixels, name.substr(index));
        };
        std::string name = "reused";
        for (const f32 width : {1.0f, 2.0f, 29.0f, 128.0f, 129.0f, 300.0f, 1000.0f, 240.7f}) {
            CAPTURE(width);
            spell_window_name(name, width, "viewport");
            const auto [pixels, rest] = spelt(name);
            CHECK(pixels == static_cast<u32>(std::floor(width)) - 1);
            CHECK(rest == "###viewport");
            // ImGui takes the identity from "###" on, whatever the spacers.
            CHECK(ImHashStr(name.c_str()) == ImHashStr("###viewport"));
        }
        // No width (or none that is a number) spells no spacer; a runaway width is held to MAX_SPELT_WIDTH's spacers.
        for (const f32 width : {0.0f, 0.5f, -10.0f, std::numeric_limits<f32>::quiet_NaN()}) {
            spell_window_name(name, width, "game");
            CHECK(name == "###game");
        }
        spell_window_name(name, std::numeric_limits<f32>::infinity(), "game");
        CHECK(name == "###game");
        spell_window_name(name, 1.0e9f, "game");
        CHECK(spelt(name).first == 65535u);
    }

    TEST_CASE("spell_window_name - the chrome font lays the name out exactly as wide as the tab less one") {
        kit_test::kit_test_frame frame{};
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        ImFont *chrome = find_chrome_font(*ImGui::GetIO().Fonts);
        REQUIRE(chrome != nullptr);
        std::string name = {};
        for (const f32 width : {1.0f, 2.0f, 29.0f, 128.0f, 129.0f, 300.0f, 1000.0f}) {
            CAPTURE(width);
            spell_window_name(name, width, "viewport");
            const char *end = ImGui::FindRenderedTextEnd(name.c_str());
            const f32 label = chrome->CalcTextSizeA(chrome->FontSize, FLT_MAX, 0.0f, name.c_str(), end).x;
            CHECK(label == doctest::Approx(width - 1.0f));
        }
    }

    TEST_CASE("panel_chrome - the plain name is the title and the identity until the dock chrome spells it") {
        panel_chrome chrome{};
        CHECK(chrome.window_name().empty());
        chrome.set_identity("Scene", "viewport");
        CHECK(chrome.title() == "Scene");
        CHECK(chrome.registry_name() == "viewport");
        CHECK(chrome.window_name() == "Scene###viewport");
        CHECK_FALSE(chrome.spacer_name());
        CHECK(chrome.tab_width() == 0.0f);
        CHECK(chrome.window_id() == 0);
        CHECK(chrome.frame() == 0);
        CHECK_FALSE(chrome.tab_menu_requested());
        CHECK(chrome.header_actions().empty());
        chrome.set_identity("Tool", "");
        CHECK(chrome.window_name() == "Tool");
        const panel_chrome named("Game", "game");
        CHECK(named.window_name() == "Game###game");
    }

    TEST_CASE("panel_shell - without the dock chrome it begins a plain window, and its header actions go in the body") {
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        panel_chrome chrome("Tool", "tool");
        bool visible = false;
        bool pressed = false;
        const auto draw = [&]() {
            (void) frame.frame([&] {
                panel_shell shell(chrome);
                visible = shell.begin();
                CHECK_FALSE(shell.chrome());
                if (visible) {
                    pressed = shell.header_action("add", "action.add", "Add an entity");
                }
            });
        };
        draw();
        draw();
        CHECK(visible);
        CHECK(chrome.window_name() == "Tool###tool");
        CHECK_FALSE(chrome.spacer_name());
        const ImGuiWindow *window = ImGui::FindWindowByName("###tool");
        REQUIRE(window != nullptr);
        CHECK(chrome.window_id() == window->ID);
        CHECK(chrome.frame() == static_cast<u64>(ImGui::GetFrameCount()));
        CHECK_FALSE(window->HasCloseButton);
        CHECK((window->Flags & ImGuiWindowFlags_NoCollapse) != 0);
        // The action is a header icon button (22 x 22) at the layout cursor, its label its accessible name.
        const record_item &add = recorded(frame, "add");
        CHECK(add.kind == widget_kind::ICON_BUTTON);
        CHECK(frame.kit().record().text_of(add) == "Add an entity");
        CHECK(add.bounds.width() == doctest::Approx(frame.kit().tokens().px(metric::HEADER_ACTION)));
        ImGui::ActivateItemByID(add.id);
        draw();
        CHECK(pressed);
        draw();
        CHECK_FALSE(pressed);
        // No dock chrome, no record of a tab.
        CHECK(frame.kit().record().find("tool") == nullptr);
    }

    TEST_CASE("panel_shell - a right click on a plain window's title bar asks for its tab menu where the pointer was") {
        kit_test::kit_test_frame frame{};
        panel_chrome tool("Tool", "tool");
        panel_chrome unregistered("Other", "");
        const auto draw = [&]() {
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(100.0f, 100.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(200.0f, 120.0f), ImGuiCond_Always);
                {
                    panel_shell shell(tool);
                    (void) shell.begin();
                }
                ImGui::SetNextWindowPos(ImVec2(400.0f, 100.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(200.0f, 120.0f), ImGuiCond_Always);
                {
                    panel_shell shell(unregistered);
                    (void) shell.begin();
                }
            });
        };
        draw();
        draw();
        // Never begun with a node: loose, nothing to undock, no request.
        CHECK(tool.dock_node() == 0);
        CHECK_FALSE(tool.can_undock());
        CHECK_FALSE(tool.tab_menu_requested());
        const auto right_click = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
        };
        const ImGuiWindow *window = ImGui::FindWindowByName("###tool");
        REQUIRE(window != nullptr);
        const ImVec2 title = window->TitleBarRect().GetCenter();
        right_click(math::vec2(title.x, title.y));
        CHECK(tool.tab_menu_requested());
        // ImGui keeps the pointer on whole pixels.
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        CHECK(mouse.x == doctest::Approx(std::floor(title.x)));
        CHECK(tool.tab_menu_at().x == doctest::Approx(mouse.x));
        CHECK(tool.tab_menu_at().y == doctest::Approx(mouse.y));
        // For one frame only.
        draw();
        CHECK_FALSE(tool.tab_menu_requested());
        // The body is not the title bar.
        right_click(math::vec2(title.x, title.y + 50.0f));
        CHECK_FALSE(tool.tab_menu_requested());
        // A window without a registry name is no panel the workspace knows: it asks for nothing.
        const ImGuiWindow *other = ImGui::FindWindowByName("Other");
        REQUIRE(other != nullptr);
        const ImVec2 otherTitle = other->TitleBarRect().GetCenter();
        right_click(math::vec2(otherTitle.x, otherTitle.y));
        CHECK_FALSE(unregistered.tab_menu_requested());
    }

    TEST_CASE("dock_chrome - undock refuses a panel never begun, a window that is gone and a loose one") {
        dock_chrome chrome = {};
        const panel_chrome never("Tool", "tool");
        CHECK_FALSE(chrome.undock(never));
        kit_test::kit_test_frame frame{};
        panel_chrome tool("Tool", "tool");
        (void) frame.frame([&] {
            chrome.begin_frame();
            panel_shell shell(tool);
            (void) shell.begin();
        });
        REQUIRE(tool.window_id() != 0);
        CHECK(tool.dock_node() == 0);
        CHECK_FALSE(tool.can_undock());
        (void) frame.frame([&] {
            chrome.begin_frame();
            CHECK_FALSE(chrome.undock(never));
            CHECK_FALSE(chrome.undock(tool));
        });
    }

    TEST_CASE("panel_shell - begins once, and its body's calls before a visible begin assert") {
        kit_test::kit_test_frame frame{};
        panel_chrome chrome("Tool", "tool");
        (void) frame.frame([&] {
            panel_shell shell(chrome);
            CONJURE_CHECK_ASSERTS(CHECK_FALSE(shell.header_action("add", "action.add", "Add")));
            CONJURE_CHECK_ASSERTS(CHECK_FALSE(shell.begin_content()));
            CHECK(shell.begin());
            CONJURE_CHECK_ASSERTS((void) shell.begin());
        });
        // A shell that never began ends nothing.
        (void) frame.frame([&] {
            const panel_shell idle(chrome);
        });
        CHECK(chrome.frame() == static_cast<u64>(ImGui::GetFrameCount()) - 1);
    }

    TEST_CASE("panel_shell - what it shows gives its body and content ids of their own") {
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        panel_chrome chrome("Hierarchy", "hierarchy");
        struct ids {
            u32 above = 0;
            u32 inside = 0;
            u32 content = 0;
        };
        const auto draw = [&](u64 subject) {
            ids found = {};
            (void) frame.frame([&] {
                panel_shell shell(chrome);
                REQUIRE(shell.begin());
                shell.set_subject(subject);
                CONJURE_CHECK_ASSERTS(shell.set_subject(subject));
                (void) button("above", {.label = "Above"});
                REQUIRE(shell.begin_content());
                found.content = CONJURE_REQUIRE_NOT_NULL(ImGui::GetCurrentWindowRead()).ID;
                (void) button("inside", {.label = "Inside"});
            });
            found.above = recorded(frame, "above").id;
            found.inside = recorded(frame, "inside").id;
            return found;
        };
        const ids car = draw(1);
        const ids wheel = draw(2);
        const ids again = draw(1);
        CHECK(car.above != wheel.above);
        CHECK(car.inside != wheel.inside);
        CHECK(car.content != wheel.content);
        CHECK(car.above == again.above);
        CHECK(car.inside == again.inside);
        CHECK(car.content == again.content);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("panel_shell - pinned actions keep their place below scrolling content and the optional footer") {
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        panel_chrome chrome("Properties", "properties");
        bool footer = false;
        f32 scroll = 0.0f;
        SUBCASE("actions alone") {}
        SUBCASE("actions below the footer") {
            footer = true;
        }
        const auto draw = [&](f32 reserve) {
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(340.0f, 300.0f), ImGuiCond_Always);
                panel_shell shell(chrome);
                shell.set_flush(true);
                REQUIRE(shell.begin());
                const rect body = shell.body();
                if (reserve > 0.0f) {
                    const layout_guard layout;
                    const rect bar{math::vec2(body.min.x, body.max.y - reserve), body.max};
                    (void) button("apply", {.label = "Apply"}, bar);
                }
                if (footer) {
                    shell.footer("One change");
                }
                REQUIRE(shell.begin_content(reserve));
                const ImGuiWindow &child = CONJURE_REQUIRE_NOT_NULL(ImGui::GetCurrentWindowRead());
                scroll = child.ScrollMax.y;
                const token_set &tokens = frame.kit().tokens();
                const f32 extra = footer ? tokens.px(metric::FOOTER) + tokens.px(metric::LINE_WIDTH) : 0.0f;
                CHECK(child.Pos.y == doctest::Approx(body.min.y));
                CHECK(child.Pos.y + child.Size.y == doctest::Approx(body.max.y - reserve - extra));
                for (int row = 0; row < 60; ++row) {
                    label({.text = "Texture"});
                }
            });
        };
        draw(0.0f);
        draw(41.0f);
        draw(41.0f);
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName("###properties"));
        CHECK(scroll > 0.0f);
        CHECK(window.ScrollMax.y == doctest::Approx(0.0f));
        const rect actions = recorded(frame, "apply").bounds;
        CHECK(actions.max.y == doctest::Approx(window.ContentRegionRect.Max.y));
        if (footer) {
            CHECK(recorded(frame, "panel_footer").bounds.max.y == doctest::Approx(actions.min.y));
        }
        draw(0.0f);
        CHECK(frame.kit().record().find("apply") == nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("panel_shell - a bar filling the body leaves no child over its actions") {
        kit_test::kit_test_frame frame{};
        panel_chrome chrome("Properties", "properties");
        (void) frame.frame([&] {
            ImGui::SetNextWindowSize(ImVec2(340.0f, 100.0f), ImGuiCond_Always);
            panel_shell shell(chrome);
            shell.set_flush(true);
            REQUIRE(shell.begin());
            const ImGuiWindow *parent = ImGui::GetCurrentWindowRead();
            CHECK_FALSE(shell.begin_content(shell.body().height()));
            CHECK(ImGui::GetCurrentWindowRead() == parent);
        });
    }

    TEST_CASE("panel_shell - the content scrolls in a child above the footer, which shows its texts in CAPTION faint") {
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        bool contentVisible = false;
        const auto draw = [&](panel_chrome &chrome, bool footerFirst) {
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(262.0f, 400.0f), ImGuiCond_Always);
                panel_shell shell(chrome);
                REQUIRE(shell.begin());
                if (footerFirst) {
                    shell.footer("67 entities", "1 selected");
                }
                contentVisible = shell.begin_content();
                if (contentVisible) {
                    // More than the child holds: it scrolls, the window does not.
                    for (int row = 0; row < 60; ++row) {
                        label({.text = "Cell", .role = type_role::BODY});
                    }
                }
                if (!footerFirst) {
                    shell.footer("67 entities", "1 selected");
                }
            });
        };
        panel_chrome hierarchy("Hierarchy", "hierarchy");
        draw(hierarchy, true);
        draw(hierarchy, true);
        draw(hierarchy, true);
        CHECK(contentVisible);
        const token_set &tokens = frame.kit().tokens();
        const ImGuiWindow *window = ImGui::FindWindowByName("###hierarchy");
        REQUIRE(window != nullptr);
        const record_item &footer = recorded(frame, "panel_footer");
        CHECK(footer.kind == widget_kind::CONTAINER);
        CHECK(footer.line == colour_token::LINE2);
        CHECK(footer.bounds.height() == doctest::Approx(tokens.px(metric::FOOTER) + tokens.px(metric::LINE_WIDTH)));
        // The footer ends where the window's content does: the window itself does not scroll.
        CHECK(footer.bounds.max.y == doctest::Approx(window->ContentRegionRect.Max.y));
        CHECK(window->ScrollMax.y == doctest::Approx(0.0f));
        // The content child ends where the footer begins, and scrolls.
        const ImGuiWindow *content = nullptr;
        for (const ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            if (candidate->ParentWindow == window && (candidate->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                content = candidate;
            }
        }
        REQUIRE(content != nullptr);
        CHECK(content->Pos.y + content->Size.y == doctest::Approx(footer.bounds.min.y));
        CHECK(content->ScrollMax.y > 0.0f);
        // Its texts: CAPTION in faint, the start from the left padding, the end at the right.
        usize captions = 0;
        for (const record_item &item : frame.kit().record().items()) {
            const std::string_view text = frame.kit().record().text_of(item);
            if (text != "67 entities" && text != "1 selected") {
                continue;
            }
            ++captions;
            CHECK(item.role == type_role::CAPTION);
            CHECK(item.text == colour_token::FAINT);
            if (text == "67 entities") {
                CHECK(item.bounds.min.x == doctest::Approx(footer.bounds.min.x + tokens.px(metric::PAD_CONTROL)));
            } else {
                CHECK(item.bounds.max.x == doctest::Approx(footer.bounds.max.x - tokens.px(metric::PAD_CONTROL)));
            }
        }
        CHECK(captions == 2);
        const theme_colour &line2 = tokens.colour(colour_token::LINE2);
        usize lineVertices = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const f32 top = footer.bounds.min.y;
            const bool onLine = vertex.pos.y >= top - 0.5f && vertex.pos.y <= top + 1.5f;
            lineVertices += onLine && vertex.col == IM_COL32(line2.r, line2.g, line2.b, line2.a) ? 1 : 0;
        }
        CHECK(lineVertices > 0);

        // A footer added after the content follows the child in its first frame, and has its height kept free
        // from the next frame on.
        panel_chrome late("Late", "late");
        draw(late, false);
        const ImGuiWindow *lateWindow = ImGui::FindWindowByName("###late");
        REQUIRE(lateWindow != nullptr);
        CHECK(recorded(frame, "panel_footer").bounds.max.y > lateWindow->ContentRegionRect.Max.y);
        draw(late, false);
        CHECK(recorded(frame, "panel_footer").bounds.max.y == doctest::Approx(lateWindow->ContentRegionRect.Max.y));
    }

    TEST_CASE("dock_chrome - installs its hooks once per context, turns Ctrl+Tab off and takes them off when it goes") {
        kit_test::kit_test_frame frame{};
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        ImFont *chromeFont = find_chrome_font(*ImGui::GetIO().Fonts);
        REQUIRE(chromeFont != nullptr);
        // What NewFrame's floating nodes are laid out with, seen from a hook after the chrome's.
        struct seen_at_new_frame {
            ImFont *font = nullptr;
            f32 framePadding = -1.0f;
            f32 innerSpacing = -1.0f;
        } seen = {};
        ImGuiContextHook probe = {};
        probe.Type = ImGuiContextHookType_NewFramePre;
        probe.UserData = &seen;
        probe.Callback = [](ImGuiContext *context, ImGuiContextHook *hook) {
            seen_at_new_frame &values = *static_cast<seen_at_new_frame *>(hook->UserData);
            values.font = context->IO.FontDefault;
            values.framePadding = context->Style.FramePadding.y;
            values.innerSpacing = context->Style.ItemInnerSpacing.x;
        };
        const ImVec2 framePadding = ImGui::GetStyle().FramePadding;
        {
            dock_chrome chrome = {};
            CHECK_FALSE(chrome.installed());
            (void) frame.frame([&] {
                chrome.begin_frame();
                chrome.begin_frame();
            });
            CHECK(chrome.installed());
            CHECK(chrome.bar_height() == doctest::Approx(28.0f));
            CHECK(GImGui->ConfigNavWindowingKeyNext == 0);
            CHECK(GImGui->ConfigNavWindowingKeyPrev == 0);
            const ImGuiID probeId = ImGui::AddContextHook(ImGui::GetCurrentContext(), &probe);
            (void) frame.frame([] {});
            ImGui::RemoveContextHook(ImGui::GetCurrentContext(), probeId);
            CHECK(seen.font == chromeFont);
            CHECK(seen.framePadding == doctest::Approx((28.0f - chromeFont->FontSize) * 0.5f));
            CHECK(seen.innerSpacing == 0.0f);
            // After NewFrame the style and the default font are back.
            CHECK(ImGui::GetIO().FontDefault == nullptr);
            CHECK(ImGui::GetStyle().FramePadding.y == framePadding.y);
            CHECK(ImGui::GetFont() == ImGui::GetIO().Fonts->Fonts[0]);
        }
        // Gone, it leaves NewFrame alone.
        seen = {};
        const ImGuiID probeId = ImGui::AddContextHook(ImGui::GetCurrentContext(), &probe);
        (void) frame.frame([] {});
        ImGui::RemoveContextHook(ImGui::GetCurrentContext(), probeId);
        CHECK(seen.font == nullptr);
        CHECK(seen.framePadding == framePadding.y);
    }

    TEST_CASE("dock_chrome - outlives its context without touching it, and does nothing without one") {
        dock_chrome chrome = {};
        chrome.begin_frame();
        CHECK_FALSE(chrome.installed());
        {
            editor::ui::imgui_frame_scope scope{};
            scope.begin_frame();
            chrome.begin_frame();
            CHECK(chrome.installed());
            scope.end_frame();
        }
        // The context died with the hooks; the chrome knows.
        CHECK_FALSE(chrome.installed());
        // A new context gets them again.
        editor::ui::imgui_frame_scope scope{};
        scope.begin_frame();
        chrome.begin_frame();
        CHECK(chrome.installed());
        // No kit context: the paint draws nothing.
        const std::array<const panel_chrome *, 1> none = {nullptr};
        chrome.paint(none);
        scope.end_frame();
    }

    TEST_CASE("dockspace_scope - pushes the chrome font and metrics with a kit context and the chrome font only") {
        kit_test::kit_test_frame frame{};
        (void) frame.frame([] {
            const dockspace_scope scope{};
            CHECK_FALSE(scope.active());
        });
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), uiScale);
            CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), uiScale, folders));
            ImFont *chromeFont = find_chrome_font(*ImGui::GetIO().Fonts);
            REQUIRE(chromeFont != nullptr);
            const f32 bar = frame.kit().tokens().px(metric::TAB_BAR);
            (void) frame.frame([&] {
                const ImGuiStyle before = ImGui::GetStyle();
                {
                    const dockspace_scope scope{};
                    CHECK(scope.active());
                    CHECK(ImGui::GetFont() == chromeFont);
                    CHECK(ImGui::GetFrameHeight() == doctest::Approx(bar));
                    CHECK(ImGui::GetStyle().FramePadding.x == 0.0f);
                    CHECK(ImGui::GetStyle().ItemInnerSpacing.x == 0.0f);
                    CHECK(ImGui::GetStyle().WindowBorderSize == 0.0f);
                }
                CHECK(ImGui::GetFont() != chromeFont);
                CHECK(ImGui::GetStyle().FramePadding.y == before.FramePadding.y);
                CHECK(ImGui::GetStyle().ItemInnerSpacing.x == before.ItemInnerSpacing.x);
            });
        }
    }

    TEST_CASE("panel_shell - a decoration set after begin asserts and is ignored: the tab keeps its spelt width") {
        kit_test::kit_test_frame frame{};
        panel_chrome chrome("Tool", "tool");
        (void) frame.frame([&] {
            panel_shell shell(chrome);
            shell.set_badge("4");
            CHECK(shell.begin());
            // The window name, which spells the tab's width, is spelt by now: these would never size the tab.
            CONJURE_CHECK_ASSERTS(shell.set_badge("12", tone::PLAY));
            CONJURE_CHECK_ASSERTS(shell.set_icon("entity.scene"));
            CONJURE_CHECK_ASSERTS(shell.set_status_dot(true));
            CONJURE_CHECK_ASSERTS(shell.set_unsaved(true));
        });
        const tab_decoration &decoration = chrome.decoration();
        CHECK(decoration.badge == "4");
        CHECK(decoration.badgeTone == tone::PERSIST);
        CHECK(decoration.icon.empty());
        CHECK_FALSE(decoration.statusDot);
        CHECK_FALSE(decoration.unsaved);
        // Before begin every setter publishes.
        (void) frame.frame([&] {
            panel_shell shell(chrome);
            shell.set_icon("entity.scene");
            shell.set_badge("12", tone::PLAY);
            shell.set_status_dot(true);
            shell.set_unsaved(true);
            CHECK(shell.begin());
        });
        CHECK(chrome.decoration().icon == "entity.scene");
        CHECK_FALSE(chrome.decoration().iconColour.has_value());
        CHECK(chrome.decoration().badge == "12");
        CHECK(chrome.decoration().badgeTone == tone::PLAY);
        CHECK(chrome.decoration().statusDot);
        CHECK(chrome.decoration().unsaved);
        // A colour belongs to the frame that gave it, and one frame without it shows the title's again.
        for (const auto colour : {std::optional(colour_token::BAND_MODEL), std::optional<colour_token>()}) {
            (void) frame.frame([&] {
                panel_shell shell(chrome);
                shell.set_icon("entity.scene", colour);
                CHECK(shell.begin());
            });
            CHECK(chrome.decoration().iconColour == colour);
        }
    }

    TEST_CASE("dock_chrome - close refuses a panel never begun, a window that is gone and one in no dock node") {
        dock_chrome chrome = {};
        const panel_chrome never("Tool", "tool");
        CHECK_FALSE(chrome.close(never));
        kit_test::kit_test_frame frame{};
        panel_chrome tool("Tool", "tool");
        (void) frame.frame([&] {
            chrome.begin_frame();
            panel_shell shell(tool);
            (void) shell.begin();
        });
        REQUIRE(tool.window_id() != 0);
        REQUIRE(tool.dock_node() == 0);
        (void) frame.frame([&] {
            chrome.begin_frame();
            CHECK_FALSE(chrome.close(never));
            CHECK_FALSE(chrome.close(tool));
        });
        // The window still begins as it did: nothing was taken from it.
        (void) frame.frame([&] {
            panel_shell shell(tool);
            CHECK(shell.begin());
        });
    }

    TEST_CASE("screen - a column taller than the work area scrolls, and the screen's scrollbar shows that it does") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 300.0f));
        // Fixed metrics: every label is a line tall (the typography measures nothing without its fonts).
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        i32 lines = 4;
        f32 column = 0.0f;
        f32 available = 0.0f;
        const std::function<void()> body = [&] {
            const screen shown("##tall_screen", {.columnWidth = 400.0f, .margin = 24.0f});
            column = shown.column_width();
            available = available_width();
            for (i32 line = 0; line < lines; ++line) {
                label({.text = "A line of the screen's column"});
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        ImGuiWindow *window = ImGui::FindWindowByName("##tall_screen");
        REQUIRE(window != nullptr);
        // A column that fits shows no scrollbar.
        CHECK_FALSE(window->ScrollbarY);
        CHECK(column == doctest::Approx(400.0f));
        CHECK(available == doctest::Approx(400.0f));
        lines = 40;
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK((window->Flags & ImGuiWindowFlags_NoScrollbar) == 0);
        REQUIRE(window->ScrollbarY);
        CHECK(window->ScrollMax.y > 0.0f);
        CHECK_FALSE(window->ScrollbarX);
        // It stands in the margin: the column keeps its width, though ImGui takes the bar from what a line has.
        CHECK(column == doctest::Approx(400.0f));
        CHECK(available < 400.0f);
        // ImGui draws it in the scrollbar's PRIMITIVE colours, at the screen's right edge.
        const ImU32 packedGrab = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab);
        const theme_colour grab = {
          static_cast<u8>((packedGrab >> IM_COL32_R_SHIFT) & 0xFFu),
          static_cast<u8>((packedGrab >> IM_COL32_G_SHIFT) & 0xFFu),
          static_cast<u8>((packedGrab >> IM_COL32_B_SHIFT) & 0xFFu),
          static_cast<u8>((packedGrab >> IM_COL32_A_SHIFT) & 0xFFu),
        };
        const rect grabBounds = kit_test::vertex_bounds(*window->DrawList, grab);
        CHECK_FALSE(grabBounds.empty());
        CHECK(grabBounds.max.x <= 800.0f);
        CHECK(grabBounds.min.x >= 800.0f - ImGui::GetStyle().ScrollbarSize - 1.0f);
        frame.kit().set_metrics(nullptr);
    }
}

// The property containers (grid, section, row, group, reveal), the overlays (cards, banners) and the picture
// (docs/design/04b_editor_widget_kit.md 3.16.5, phase 3), and the screen without a frame.

namespace {
    constexpr f32 INSPECTOR = 340.0f;

    /// <summary>
    /// The first item recorded with this text; nullptr when none.
    /// </summary>
    [[nodiscard]] const record_item *with_text(kit_test::kit_test_frame &frame, std::string_view text) {
        const frame_record &record = frame.kit().record();
        for (const record_item &item : record.items()) {
            if (record.text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The first item of a kind; nullptr when none.
    /// </summary>
    [[nodiscard]] const record_item *first_of(kit_test::kit_test_frame &frame, widget_kind kind) {
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == kind) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The first vertex written in a colour inside 'area' (the order things were painted in); the vertex count when
    /// none.
    /// </summary>
    [[nodiscard]] usize first_written_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        for (int index = 0; index < list.VtxBuffer.Size; ++index) {
            const ImDrawVert &vertex = list.VtxBuffer[index];
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col == packed && inside) {
                return static_cast<usize>(index);
            }
        }
        return static_cast<usize>(list.VtxBuffer.Size);
    }

    /// <summary>
    /// How many items of the frame record have this key.
    /// </summary>
    [[nodiscard]] usize keyed(kit_test::kit_test_frame &frame, std::string_view key) {
        const frame_record &record = frame.kit().record();
        usize count = 0;
        for (const record_item &item : record.items()) {
            count += record.key_of(item) == key ? 1u : 0u;
        }
        return count;
    }

    /// <summary>
    /// The vertices of a draw list in exactly this colour whose position lies inside 'area' (edges included).
    /// </summary>
    [[nodiscard]] usize vertices_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool across = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
            const bool down = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            count += vertex.col == packed && across && down ? 1 : 0;
        }
        return count;
    }

    /// <summary>
    /// The bounding rectangle of the vertices in exactly this colour inside 'area' (empty when there are none).
    /// </summary>
    [[nodiscard]] rect bounds_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        rect found = {};
        bool any = false;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const math::vec2 at(vertex.pos.x, vertex.pos.y);
            const bool inside = at.x >= area.min.x && at.x <= area.max.x && at.y >= area.min.y && at.y <= area.max.y;
            if (vertex.col != packed || !inside) {
                continue;
            }
            found.min = any ? math::vec2(std::min(found.min.x, at.x), std::min(found.min.y, at.y)) : at;
            found.max = any ? math::vec2(std::max(found.max.x, at.x), std::max(found.max.y, at.y)) : at;
            any = true;
        }
        return found;
    }

    /// <summary>
    /// The pointer over 'point' for two frames, then a click there (down for a frame, up for a frame).
    /// </summary>
    void click(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &body) {
        frame.set_mouse(point, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        frame.set_mouse(point, true);
        (void) frame.frame(body);
        frame.set_mouse(point, false);
        (void) frame.frame(body);
    }

    /// <summary>
    /// The pointer over 'point' for two frames, then the right button down for a frame and up in the next.
    /// </summary>
    void right_click(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &body) {
        frame.set_mouse(point, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        (void) frame.frame(body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        (void) frame.frame(body);
    }

    /// <summary>
    /// A key down for a frame and up in the next.
    /// </summary>
    void press_key(kit_test::kit_test_frame &frame, ImGuiKey which, const std::function<void()> &body) {
        kit_test::key(which, true);
        (void) frame.frame(body);
        kit_test::key(which, false);
        (void) frame.frame(body);
    }

    /// <summary>
    /// The mockup's Transform section: Position (while playing: changed by play, persisted, pinned), Rotation and
    /// Scale, each a vector of three.
    /// </summary>
    void transform_section(property_grid &grid, std::array<f32, 3> &position, bool playing) {
        property_section transform(grid, "transform", {.title = "Transform", .icon = "component.transform"});
        if (!transform.open()) {
            return;
        }
        row_marks marks = {};
        marks.changedByPlay = playing;
        marks.persisted = playing;
        marks.pinnable = playing;
        marks.pin = playing ? pin_state::PINNED : pin_state::OFF;
        {
            const property_row row(transform, "position", {.label = "Position", .marks = marks});
            (void) vector_field("value", position, {.marks = row.field_marks()});
        }
        std::array<f32, 3> rotation = {0.0f, 0.0f, 0.0f};
        {
            const property_row row(transform, "rotation", {.label = "Rotation"});
            (void) vector_field("value", rotation);
        }
        std::array<f32, 3> scale = {1.0f, 1.0f, 1.0f};
        {
            const property_row row(transform, "scale", {.label = "Scale"});
            (void) vector_field("value", scale);
        }
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("id_conflict - two buttons of one id apart from each other are one, a field and its edit are not") {
        kit_test::kit_test_frame frame(math::vec2(300.0f, 200.0f));
        const fixed_text_metrics metrics;       // without a font a label has no width, and is not drawn
        frame.kit().set_metrics(&metrics);
        const auto at = [](f32 y) {
            return rect{math::vec2(10.0f, y), math::vec2(110.0f, y + 22.0f)};
        };
        std::string text = "cell";
        const auto conflict_with = [&](std::string_view second) {
            const std::function<void()> body = [&] {
                (void) button("first", {.label = "First"}, at(10.0f));
                (void) button(second, {.label = "Second"}, at(40.0f));
                (void) text_field("text", text, {}, at(70.0f));
            };
            (void) frame.frame(body);
            (void) frame.frame(body);
            return editor_test::id_conflict(frame.kit().record());
        };
        CHECK(conflict_with("second").empty());
        const std::string found = conflict_with("first");
        CAPTURE(found);
        CHECK(found.find("button 'First' and button 'Second'") != std::string::npos);
        // Two apart are found also when a third of their id lies between them and touches both.
        const std::function<void()> chain = [&] {
            for (const f32 y : {10.0f, 25.0f, 40.0f}) {
                (void) button("first", {.label = "First"}, at(y));
            }
        };
        (void) frame.frame(chain);
        (void) frame.frame(chain);
        CHECK_FALSE(editor_test::id_conflict(frame.kit().record()).empty());
        // Typed in, the field stays one widget.
        CHECK(conflict_with("second").empty());
        const u32 field = recorded(frame, "##text").id;
        ImGui::ActivateItemByID(field);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        CHECK(conflict_with("second").empty());
        CHECK(ImGui::TempInputIsActive(field));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("arrange_property_row - the inspector's row at 340 px is 11 | 78 | 211 at x 10, 27 and 119") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        // The body of a 340 px inspector: PAD_CONTROL in on each side.
        const rect row{math::vec2(10.0f, 40.0f), math::vec2(330.0f, 62.0f)};
        // editor UX round 2, item 14: [status 11][label 78][values to the right edge], no trailing pin slot, in edit
        // and in play alike (was [change 6][label 78][values 198][pin 20], the pin's 26 px to the values in edit).
        const property_row_slots slots = arrange_property_row(row, tokens);
        CHECK(slots.status == rect{math::vec2(10.0f, 40.0f), math::vec2(21.0f, 62.0f)});
        CHECK(slots.label == rect{math::vec2(27.0f, 40.0f), math::vec2(105.0f, 62.0f)});
        // #419: 3 px, the line and 10 px after the label, as much as after the values (was a 6 px gap: 111, 219).
        CHECK(slots.values == rect{math::vec2(119.0f, 40.0f), math::vec2(330.0f, 62.0f)});
        CHECK(slots.values.width() == 211.0f);

        // Too narrow: the fixed slots keep their sizes, the values none.
        const property_row_slots narrow = arrange_property_row(rect{row.min, math::vec2(60.0f, 62.0f)}, tokens);
        CHECK(narrow.label.width() == 78.0f);
        CHECK(narrow.values.width() == 0.0f);

        // At 150 %: the metrics scaled, the status column whole pixels (editor UX round 2, item 14: ICON_STATUS).
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.5f);
        const token_set &large = frame.kit().tokens();
        const rect wide{math::vec2(0.0f, 0.0f), math::vec2(480.0f, 33.0f)};
        const property_row_slots scaled = arrange_property_row(wide, large);
        CHECK(scaled.status.width() == large.px(metric::ICON_STATUS));
        CHECK(scaled.status.width() == std::round(scaled.status.width()));
        CHECK(scaled.label.min.x == large.px(metric::ICON_STATUS) + large.px(metric::GAP_ROW));
        CHECK(scaled.label.width() == large.px(metric::LABEL_WIDTH));
        CHECK(scaled.values.min.x == scaled.label.max.x + kit_test::label_gap(large));
        CHECK(scaled.values.max.x == 480.0f);
    }

    TEST_CASE("property_section - a line2 line, a 28 px header, then 22 px rows 5 apart in a body padded 8 10 10") {
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * uiScale, 600.0f));
            const fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), uiScale);
            const token_set &tokens = frame.kit().tokens();
            std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
            bool spriteOpen = true;
            const std::function<void()> body = [&] {
                property_grid grid("inspector");
                transform_section(grid, position, false);
                property_section sprite(grid, "sprite", {.title = "Sprite", .defaultOpen = false});
                spriteOpen = sprite.open();
            };
            (void) frame.frame(body);
            const ImGuiWindow *window = frame.frame(body);
            CHECK_FALSE(spriteOpen);
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const f32 header = tokens.px(metric::HEADER);
            const f32 row = tokens.px(metric::ROW);
            const f32 gap = tokens.px(metric::GAP_SECTION_ROW);
            const f32 padding = tokens.px(metric::PAD_CONTROL);
            const f32 width = INSPECTOR * uiScale;
            const rect headerArea{math::vec2(0.0f, line), math::vec2(width, line + header)};
            CHECK(recorded(frame, "transform").bounds == headerArea);
            CHECK(recorded(frame, "transform").kind == widget_kind::SECTION);
            CHECK(recorded(frame, "transform").fill == colour_token::HEAD);
            CHECK(recorded(frame, "transform").role == type_role::HEADING);
            CHECK(frame.kit().record().text_of(recorded(frame, "transform")) == "Transform");
            const f32 first = line + header + std::round(8.0f * tokens.scale);
            CHECK(recorded(frame, "position").bounds == rect{
              math::vec2(padding, first), math::vec2(width - padding, first + row),
            });
            CHECK(frame.kit().record().text_of(recorded(frame, "position")) == "Position");
            CHECK(recorded(frame, "position").kind == widget_kind::PROPERTY_ROW);
            CHECK(recorded(frame, "position").text == colour_token::MUTED);
            CHECK(recorded(frame, "rotation").bounds.min.y == first + row + gap);
            CHECK(recorded(frame, "scale").bounds.min.y == first + (row + gap) * 2.0f);
            // The body's bottom padding, then the next section's line and header.
            const f32 bottom = first + row * 3.0f + gap * 2.0f + std::round(10.0f * tokens.scale);
            CHECK(recorded(frame, "sprite").bounds.min.y == bottom + line);
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            const theme_colour line2 = colour_of(frame, colour_token::LINE2);
            CHECK(vertices_in(drawList, line2, rect{math::vec2(0.0f, 0.0f), math::vec2(width, line)}) > 0);
            CHECK(vertices_in(drawList, line2, rect{math::vec2(0.0f, bottom), math::vec2(width, bottom + line)}) > 0);
            // The header's fill is head, across the grid.
            const rect head = bounds_in(drawList, colour_of(frame, colour_token::HEAD), headerArea);
            CHECK(kit_test::near(head, headerArea));
            // The layout cursor's content ends below the last section, which is closed: its line and header.
            CHECK(window->DC.CursorMaxPos.y == bottom + line + header);
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("property_section - the chevron at 10, the icon at 28, the title at 50, the trailing pin at 310") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        // The bundled fonts: the title's glyphs are drawn and can be found.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        bool open = true;
        std::string_view title = "Transform";
        std::string_view icon = "component.transform";
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section_props props = {.title = title, .icon = icon};
            props.marks.pinnable = true;
            props.pinLabel = "Pin the whole component";
            property_section section(grid, "transform", props);
            open = section.open();
        };
        (void) frame.frame(body);
        const ImGuiWindow *window = frame.frame(body);
        const rect header = recorded(frame, "transform").bounds;
        // The chevron, alone in muted: ICON_TINY at PAD_CONTROL, pointing down while open (wider than tall).
        const theme_colour muted = colour_of(frame, colour_token::MUTED);
        const rect chevron = bounds_in(kit_test::window_draw_list(window), muted, header);
        CHECK(chevron.min.x >= 10.0f);
        CHECK(chevron.max.x <= 20.0f);
        CHECK(chevron.width() > chevron.height());
        // The pin at the trailing edge, PAD_CONTROL in: x 310 to 330, centred on the header.
        const record_item *pin = first_of(frame, widget_kind::PIN_TOGGLE);
        REQUIRE(pin != nullptr);
        CHECK(pin->bounds.min.x == 310.0f);
        CHECK(pin->bounds.max.x == 330.0f);
        CHECK(pin->bounds.centre().y == header.centre().y);
        CHECK(frame.kit().record().text_of(*pin) == "Pin the whole component");
        // The icon in strong at 28, 14 px: without a title it is all of the strong ink.
        title = {};
        const ImGuiWindow *iconOnly = frame.frame(body);
        const rect drawnIcon = bounds_in(kit_test::window_draw_list(iconOnly), colour_of(frame, colour_token::STRONG),
          header);
        CHECK_FALSE(drawnIcon.empty());
        CHECK(drawnIcon.min.x >= 28.0f);
        CHECK(drawnIcon.max.x <= 42.0f);
        // The title in strong after the chevron's gap: at 28 without the icon (50 with it).
        title = "Transform";
        icon = {};
        const ImGuiWindow *noIcon = frame.frame(body);
        const rect text = bounds_in(kit_test::window_draw_list(noIcon), colour_of(frame, colour_token::STRONG), header);
        // The glyphs' anti-aliased edges reach a fraction of a pixel left of the pen.
        CHECK(text.min.x >= 27.0f);
        CHECK(text.min.x < 31.0f);
        // Collapsed, the chevron turns to point right: taller than wide.
        click(frame, math::vec2(150.0f, header.centre().y), body);
        CHECK_FALSE(open);
        const ImGuiWindow *closed = frame.frame(body);
        const rect turned = bounds_in(kit_test::window_draw_list(closed), muted, header);
        CHECK(turned.height() > turned.width());
        CHECK(turned.min.x >= 10.0f);
        CHECK(turned.max.x <= 20.0f);
        // With the icon the title starts at 50.
        icon = "component.transform";
        click(frame, math::vec2(150.0f, header.centre().y), body);
        const ImGuiWindow *both = frame.frame(body);
        const rect titled = bounds_in(kit_test::window_draw_list(both), colour_of(frame, colour_token::STRONG),
          rect{math::vec2(44.0f, header.min.y), header.max});
        CHECK(titled.min.x >= 49.0f);
        CHECK(titled.min.x < 53.0f);
    }

    TEST_CASE("property_section - a click, Enter or Space toggles it, Left closes and Right opens it, kept per id") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool transformOpen = false;
        bool spriteOpen = false;
        bool focusHeader = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            {
                property_section transform(grid, "transform", {.title = "Transform"});
                transformOpen = transform.open();
                if (focusHeader) {
                    ImGuiWindow *window = ImGui::GetCurrentWindowRead();
                    ImGui::SetFocusID(transform.id(), window);
                    ImGui::FocusWindow(window);
                    ImGui::GetCurrentContext()->NavCursorVisible = true;
                    focusHeader = false;
                }
                if (transform.open()) {
                    const property_row row(transform, "position", {.label = "Position"});
                }
            }
            property_section sprite(grid, "sprite", {.title = "Sprite"});
            spriteOpen = sprite.open();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(transformOpen);
        CHECK(spriteOpen);
        CHECK(keyed(frame, "position") == 1);
        const f32 headerY = recorded(frame, "transform").bounds.centre().y;
        const f32 openSprite = recorded(frame, "sprite").bounds.min.y;

        // A click closes it: its rows are not drawn and the next section moves up; the other keeps its state.
        click(frame, math::vec2(100.0f, headerY), body);
        CHECK_FALSE(transformOpen);
        CHECK(spriteOpen);
        (void) frame.frame(body);
        CHECK(keyed(frame, "position") == 0);
        CHECK(recorded(frame, "sprite").bounds.min.y < openSprite);
        // The state is the window's, per id: it holds over frames.
        (void) frame.frame(body);
        CHECK_FALSE(transformOpen);

        // An activation (Enter, Space) toggles it back.
        ImGui::ActivateItemByID(recorded(frame, "transform").id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(transformOpen);

        // With the keyboard on it, Left closes it and Right opens it.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        focusHeader = true;
        (void) frame.frame(body);
        (void) frame.frame(body);
        press_key(frame, ImGuiKey_LeftArrow, body);
        CHECK_FALSE(transformOpen);
        press_key(frame, ImGuiKey_LeftArrow, body);
        CHECK_FALSE(transformOpen);
        press_key(frame, ImGuiKey_RightArrow, body);
        CHECK(transformOpen);
        // The keyboard stayed on the header: the arrows toggled it, they did not move the focus.
        CHECK(ImGui::GetCurrentContext()->NavId == recorded(frame, "transform").id);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_section - the right button released over the header asks for its menu, at the pointer") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        bool requested = false;
        math::vec2 at(0.0f);
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform"});
            requested = requested || section.menu_requested();
            if (section.menu_requested()) {
                at = section.menu_at();
            }
            if (section.open()) {
                const property_row row(section, "position", {.label = "Position"});
            }
        };
        (void) frame.frame(body);
        const rect header = recorded(frame, "transform").bounds;
        right_click(frame, math::vec2(120.0f, header.centre().y), body);
        CHECK(requested);
        CHECK(at == math::vec2(120.0f, header.centre().y));
        // A right click on a row asks for nothing, and neither does a left click on the header.
        requested = false;
        right_click(frame, recorded(frame, "position").bounds.centre(), body);
        click(frame, math::vec2(120.0f, header.centre().y), body);
        CHECK_FALSE(requested);
    }

    TEST_CASE("property_row - the right button released over its label or its values asks for its menu, once") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        u32 rowAsked = 0;
        u32 groupAsked = 0;
        u32 nestedAsked = 0;
        rect label = {};
        rect status = {};
        rect nestedLabel = {};
        std::string value = "8";
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform"});
            {
                property_row row(section, "position", {.label = "Position"});
                label = row.slots().label;
                status = row.slots().status;
                (void) text_field("value", value);
                rowAsked += row.menu_requested() ? 1u : 0u;
            }
            const property_group group(section, "group", {.label = "Group", .defaultOpen = true});
            groupAsked += group.menu_requested() ? 1u : 0u;
            if (group.open()) {
                const property_row nested(section, "nested", {.label = "Nested"});
                nestedLabel = nested.slots().label;
                nestedAsked += nested.menu_requested() ? 1u : 0u;
            }
        };
        (void) frame.frame(body);
        right_click(frame, label.centre(), body);
        CHECK(rowAsked == 1);
        right_click(frame, recorded(frame, "##value").bounds.centre(), body);
        CHECK(rowAsked == 2);
        CHECK(groupAsked == 0);
        right_click(frame, recorded(frame, "group").bounds.centre(), body);
        CHECK(groupAsked == 1);
        // The row inside answers in its indent too, as the group's own row does.
        REQUIRE(nestedLabel.min.x - status.max.x > 12.0f);
        right_click(frame, math::vec2(status.max.x + 2.0f, nestedLabel.centre().y), body);
        CHECK(nestedAsked == 1);
        // A left click asks for nothing, nor does the status column of a row or a group, whose pin has its own use.
        click(frame, label.centre(), body);
        right_click(frame, status.centre(), body);
        right_click(frame, math::vec2(status.centre().x, recorded(frame, "group").bounds.centre().y), body);
        CHECK(rowAsked == 2);
        CHECK(groupAsked == 1);
        CHECK(nestedAsked == 1);
        // Pressed on one row and released on another: neither was clicked.
        frame.set_mouse(label.centre(), false);
        (void) frame.frame(body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        (void) frame.frame(body);
        frame.set_mouse(recorded(frame, "group").bounds.centre(), false);
        (void) frame.frame(body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        (void) frame.frame(body);
        CHECK(rowAsked == 2);
        CHECK(groupAsked == 1);
    }

    TEST_CASE("property_row - a right click opens the menu while a text is typed and keeps the text once, never in a "
              "drag") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        f32 value = 8.0f;
        u32 commits = 0;
        u32 rowAsked = 0;
        u32 groupAsked = 0;
        bool menuOpen = false;
        rect label = {};
        rect slot = {};
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "light", {.title = "Light"});
            {
                const property_row row(section, "range", {.label = "Range"});
                label = row.slots().label;
                slot = row.line(0);
                commits += number_field("value", value, {}, slot).committed ? 1u : 0u;
                if (row.menu_requested()) {
                    ++rowAsked;
                    open_popup("menu");
                }
                const context_menu menu("menu", {.target = context_target::NONE});
                menuOpen = menu.open();
            }
            const property_group group(section, "group", {.label = "Group"});
            groupAsked += group.menu_requested() ? 1u : 0u;
        };
        (void) frame.frame(body);
        // Longer than ImGui's double-click time, so the next press is a click or a drag of its own.
        const auto wait = [&] {
            for (u32 passed = 0; passed < 25; ++passed) {
                (void) frame.frame(body);
            }
        };
        // Typing: a click into the field, then a number instead of the old one.
        const auto type = [&](const char *text) {
            wait();
            click(frame, slot.centre(), body);
            (void) frame.frame(body);
            REQUIRE(ImGui::GetActiveID() != 0);
            kit_test::key(ImGuiMod_Ctrl, true);
            press_key(frame, ImGuiKey_A, body);
            kit_test::key(ImGuiMod_Ctrl, false);
            kit_test::type_text(text);
            (void) frame.frame(body);
            REQUIRE(ImGui::GetActiveID() != 0);
        };
        type("42");
        CHECK(commits == 0);
        right_click(frame, label.centre(), body);
        CHECK(rowAsked == 1);
        for (u32 settle = 0; settle < 3; ++settle) {
            (void) frame.frame(body);
        }
        CHECK(menuOpen);
        CHECK(value == 42.0f);
        CHECK(commits == 1);
        ImGui::ClosePopupToLevel(0, false);
        (void) frame.frame(body);
        // A group's row answers as well.
        type("43");
        right_click(frame, recorded(frame, "group").bounds.centre(), body);
        CHECK(groupAsked == 1);
        press_key(frame, ImGuiKey_Enter, body);
        CHECK(value == 43.0f);
        CHECK(commits == 2);
        // A number being dragged is no text: the right button in the middle of the drag asks for nothing.
        const math::vec2 from = slot.centre();
        frame.set_mouse(from, false);
        wait();
        frame.set_mouse(from, true);
        (void) frame.frame(body);
        frame.set_mouse(from + math::vec2(20.0f, 0.0f), true);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetActiveID() != 0);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        (void) frame.frame(body);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        (void) frame.frame(body);
        CHECK(rowAsked == 1);
        frame.set_mouse(from + math::vec2(20.0f, 0.0f), false);
        (void) frame.frame(body);
    }

    TEST_CASE("property_row - a value with a menu of its own keeps the right click, the row's menu stays closed") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        bool asked = false;
        rect label = {};
        theme_colour colour = {0x10, 0x20, 0x30, 0xff};
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "light", {.title = "Light"});
            property_row row(section, "colour", {.label = "Colour"});
            label = row.slots().label;
            (void) colour_swatch("value", colour, {}, row.line(0));
            asked = asked || row.menu_requested();
        };
        (void) frame.frame(body);
        right_click(frame, recorded(frame, "value").bounds.centre(), body);
        CHECK(any_popup_open());
        CHECK_FALSE(asked);
        ImGui::ClosePopupToLevel(0, false);
        (void) frame.frame(body);
        right_click(frame, label.centre(), body);
        CHECK(asked);
    }

    TEST_CASE("property_section - #422 a double click on the header asks to open what it stands for, folding nothing") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        u32 firstAsked = 0;
        u32 secondAsked = 0;
        bool firstOpen = false;
        bool secondOpen = false;
        bool swapped = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            const property_section_props props = {.title = "Light", .checked = true};
            const auto draw = [&](std::string_view key, u32 &asked, bool &open) {
                property_section section(grid, key, props);
                asked += section.open_requested() ? 1u : 0u;
                open = section.open();
            };
            if (swapped) {
                draw("second", secondAsked, secondOpen);
                return;
            }
            draw("first", firstAsked, firstOpen);
            draw("second", secondAsked, secondOpen);
        };
        // Longer than ImGui's double-click time, so the next press is a click of its own.
        const auto wait = [&] {
            for (u32 passed = 0; passed < 25; ++passed) {
                (void) frame.frame(body);
            }
        };
        (void) frame.frame(body);
        const math::vec2 first = recorded(frame, "first").bounds.centre();
        // One click only folds, and a second one after a while only unfolds.
        click(frame, first, body);
        CHECK_FALSE(firstOpen);
        wait();
        click(frame, first, body);
        CHECK(firstOpen);
        CHECK(firstAsked == 0);
        wait();
        // Two in time: once, with the section as it was; a third click asks for nothing more.
        click(frame, first, body);
        CHECK(firstAsked == 0);
        click(frame, first, body);
        CHECK(firstAsked == 1);
        CHECK(firstOpen);
        click(frame, first, body);
        CHECK(firstAsked == 1);
        wait();
        // A click on each of two headers is no double click.
        click(frame, first, body);
        click(frame, recorded(frame, "second").bounds.centre(), body);
        CHECK(firstAsked == 1);
        CHECK(secondAsked == 0);
        wait();
        // Nor when another header came under the pointer between the two clicks.
        click(frame, first, body);
        swapped = true;
        const bool openBefore = secondOpen;
        click(frame, first, body);
        CHECK(secondOpen != openBefore);
        CHECK(secondAsked == 0);
        swapped = false;
        wait();
        // The checkbox keeps its own clicks.
        const math::vec2 check = recorded(frame, "enabled").bounds.centre();
        click(frame, check, body);
        click(frame, check, body);
        CHECK(firstAsked == 1);
    }

    TEST_CASE("property_section - #422 folded at the end of a scrolled list, the header stays for the second click") {
        bool scoped = false;
        SUBCASE("an ordinary section") {}
        SUBCASE("a missing script has a separate fold key") {
            scoped = true;
        }
        constexpr f32 HEIGHT = 300.0f;
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, HEIGHT));
        u32 firstAsked = 0;
        u32 lastAsked = 0;
        bool lastOpen = false;
        bool toEnd = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            const auto rows = [](property_section &section, u32 count) {
                for (u32 index = 0; section.open() && index < count; ++index) {
                    const property_row row(section, std::format("row{}", index), {.label = "Row"});
                    (void) row.line(0);
                }
            };
            {
                property_section first(grid, "first", {.title = "First"});
                firstAsked += first.open_requested() ? 1u : 0u;
                rows(first, 14);
            }
            std::optional<id_scope> fold = std::nullopt;
            if (scoped) {
                fold.emplace(42u);
            }
            property_section last(grid, "last", {.title = "Last"});
            lastAsked += last.open_requested() ? 1u : 0u;
            lastOpen = last.open();
            rows(last, 6);
            if (std::exchange(toEnd, false)) {
                ImGui::SetScrollY(10000.0f);
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        toEnd = true;
        for (u32 settle = 0; settle < 3; ++settle) {
            (void) frame.frame(body);
        }
        const rect header = recorded(frame, "last").bounds;
        REQUIRE(header.min.y > 0.0f);
        REQUIRE(header.max.y < HEIGHT);
        click(frame, header.centre(), body);
        CHECK_FALSE(lastOpen);
        (void) frame.frame(body);
        CHECK(recorded(frame, "last").bounds == header);
        click(frame, header.centre(), body);
        CHECK(lastAsked == 1);
        CHECK(firstAsked == 0);
        CHECK(lastOpen);
        // A single click: once it can no longer become a double click the list closes up.
        for (u32 passed = 0; passed < 25; ++passed) {
            (void) frame.frame(body);
        }
        CHECK(recorded(frame, "last").bounds == header);
        click(frame, header.centre(), body);
        for (u32 passed = 0; passed < 25; ++passed) {
            (void) frame.frame(body);
        }
        CHECK_FALSE(lastOpen);
        CHECK(recorded(frame, "last").bounds.max.y == doctest::Approx(HEIGHT).epsilon(0.01));
        CHECK(lastAsked == 1);
    }

    TEST_CASE("property_section - #488 the error beside the title explains itself in every theme") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        // No font atlas in this fixture. Give both the title and the tag their measured space.
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::string_view WHY = "Script failed to compile: CS1002";
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "script", {
              .title = "Swing", .tag = "Game", .hint = WHY, .problem = true,
            });
        };
        for (const auto name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            (void) frame.frame(body);
            const ImGuiWindow *window = frame.frame(body);
            const rect header = recorded(frame, "script").bounds;
            const theme_colour error = colour_of(frame, colour_token::ERR);
            const rect warning = bounds_in(kit_test::window_draw_list(window), error, header);
            CHECK(warning.min.x >= header.min.x + frame.kit().metrics().measure(type_role::HEADING, "Swing").x);
            CHECK(warning.max.x < CONJURE_REQUIRE_NOT_NULL(with_text(frame, "Game")).bounds.min.x);
            frame.set_mouse(warning.centre(), false);
            for (i32 index = 0; index < 40; ++index) {
                (void) frame.frame(body);
            }
            CHECK(with_text(frame, WHY) != nullptr);
        }
    }

    TEST_CASE("property_section - #424 a long tag leaves the title legible and both explain the problem") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::string_view TITLE = "Missing Script";
        constexpr std::string_view CLASS = "Game.Enemies.Reinforcements.HeavilyArmouredTrooper";
        constexpr std::string_view HINT = "No script in assets/ declares this class.";
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "missing", {
              .title = TITLE, .icon = "asset.problem", .tag = CLASS, .hint = HINT, .keepTitle = true,
            });
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const record_item &tag = CONJURE_REQUIRE_NOT_NULL(with_text(frame, CLASS));
        CHECK(tag.bounds.min.x >= 50.0f + metrics.measure(type_role::HEADING, TITLE).x);
        CHECK(tag.bounds.width() < metrics.measure(type_role::MONO, CLASS).x);
        const math::vec2 onTitle(55.0f, tag.bounds.centre().y);
        for (const math::vec2 at : {onTitle, tag.bounds.centre()}) {
            frame.set_mouse(at, false);
            for (i32 index = 0; index < 40; ++index) {
                (void) frame.frame(body);
            }
            CHECK(with_text(frame, HINT) != nullptr);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_section - a leading switch leaves a long title's tag and pin clear, with muted ink off") {
        kit_test::kit_test_frame frame(math::vec2(240.0f, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool enabled = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section_props props = {};
            props.title = "Moving Platform with a Very Long Name";
            props.icon = "component.sprite";
            props.tag = "Game.Platforms.LongNamespace";
            props.keepTitle = true;
            props.checked = enabled;
            props.checkLabel = "Enabled";
            props.marks.pinnable = true;
            property_section section(grid, "moving", props);
            if (section.check_pressed()) {
                enabled = !enabled;
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const auto check = recorded(frame, "enabled").bounds;
        const auto *tag = first_of(frame, widget_kind::LABEL);
        REQUIRE(tag != nullptr);
        CHECK(check.max.x < tag->bounds.min.x);
        CHECK(recorded(frame, "moving").text == colour_token::MUTED);
        click(frame, check.centre(), body);
        (void) frame.frame(body);
        CHECK(enabled);
        CHECK(recorded(frame, "moving").text == colour_token::STRONG);
        CHECK(recorded(frame, "enabled").bounds.min.x == check.min.x);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_section - the leading checkbox, tag, and change dot, each only when given, report presses") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool checkPressed = false;
        bool pinPressed = false;
        bool open = false;
        pin_state pin = pin_state::OFF;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section_props props = {.title = "Sprite", .icon = "component.sprite", .tag = "Game"};
            props.checked = true;
            props.checkLabel = "Enabled";
            props.marks.changedByPlay = true;
            props.marks.pinnable = true;
            props.marks.pin = pin;
            props.changeLabel = "Changed during play";
            // Collapsed: its header shows the change dot its hidden rows would (3.16.12; open, it shows none).
            props.defaultOpen = false;
            property_section section(grid, "sprite", props);
            checkPressed = checkPressed || section.check_pressed();
            pinPressed = pinPressed || section.pin_pressed();
            open = section.open();
        };
        (void) frame.frame(body);
        const ImGuiWindow *window = frame.frame(body);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // The switch follows the icon. The pin, dot, and tag stay on the right, GAP_HEADER apart.
        const record_item *check = first_of(frame, widget_kind::CHECKBOX);
        const record_item *pinItem = first_of(frame, widget_kind::PIN_TOGGLE);
        const record_item *dotItem = first_of(frame, widget_kind::DOT);
        REQUIRE(check != nullptr);
        REQUIRE(pinItem != nullptr);
        REQUIRE(dotItem != nullptr);
        CHECK(pinItem->bounds.max.x == 330.0f);
        CHECK(dotItem->bounds.max.x == 310.0f - 8.0f);
        CHECK(check->bounds.min.x == 50.0f);
        const record_item *tag = with_text(frame, "Game");
        REQUIRE(tag != nullptr);
        CHECK(tag->text == colour_token::ACCENT);
        CHECK(tag->role == type_role::MONO);
        CHECK(tag->bounds.max.x == dotItem->bounds.min.x - 8.0f);
        CHECK(vertices_in(drawList, colour_of(frame, colour_token::PLAY), dotItem->bounds) > 0);
        const math::vec2 checkAt = check->bounds.centre();
        const math::vec2 pinAt = pinItem->bounds.centre();

        // A press on the checkbox is the checkbox's, not the header's: the section stays as it was, collapsed.
        click(frame, checkAt, body);
        CHECK(checkPressed);
        CHECK_FALSE(open);
        click(frame, pinAt, body);
        CHECK(pinPressed);
        CHECK_FALSE(open);
        // A covered pin never presses.
        pinPressed = false;
        pin = pin_state::COVERED;
        click(frame, pinAt, body);
        CHECK_FALSE(pinPressed);

        // Without them, none is drawn.
        const std::function<void()> bare = [] {
            property_grid grid("inspector");
            property_section section(grid, "sprite", {.title = "Sprite"});
        };
        (void) frame.frame(bare);
        CHECK(frame.kit().record().count(widget_kind::CHECKBOX) == 0);
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 0);
        CHECK(frame.kit().record().count(widget_kind::DOT) == 0);
        CHECK(frame.kit().record().count(widget_kind::LABEL) == 0);
        frame.kit().set_metrics(nullptr);
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_row - its marks: the status column's dot or pin, the persisted fields, the pin's states") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        row_marks marks = {};
        bool pinPressed = false;
        field_mark_flags fieldMarks = field_mark_flags::NONE;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform"});
            const property_row row(section, "position", {
              .label = "Position", .marks = marks, .pinLabel = "Pin this value", .changeLabel = "Changed during play",
            });
            fieldMarks = row.field_marks();
            pinPressed = pinPressed || row.pin_pressed();
            std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
            (void) vector_field("value", position, {.marks = row.field_marks()});
        };
        // At rest (editing): no dot, no pin, no mark; the values in their slot.
        (void) frame.frame(body);
        const ImGuiWindow *plain = frame.frame(body);
        const record_item row = recorded(frame, "position");
        CHECK(frame.kit().record().count(widget_kind::DOT) == 0);
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 0);
        CHECK(fieldMarks == field_mark_flags::NONE);
        const record_item *vector = first_of(frame, widget_kind::VECTOR_FIELD);
        REQUIRE(vector != nullptr);
        // editor UX round 2, item 14: the values from x 119 (#419) to the row's end (no trailing pin slot).
        CHECK(vector->bounds == rect{math::vec2(119.0f, row.bounds.min.y), math::vec2(330.0f, row.bounds.max.y)});
        CHECK(vertices_in(kit_test::window_draw_list(plain), colour_of(frame, colour_token::PERSIST), row.bounds) == 0);

        // Changed by play and persisted: the 6 px play dot centred in the status column (x 10 to 21), the persist
        // edge on every component.
        marks.changedByPlay = true;
        marks.persisted = true;
        const ImGuiWindow *changed = frame.frame(body);
        const record_item *dot = first_of(frame, widget_kind::DOT);
        REQUIRE(dot != nullptr);
        const f32 top = row.bounds.min.y;
        // editor UX round 2, item 14: the dot centred in the 11 px status column (was the 6 px change slot at x 10).
        CHECK(dot->bounds == rect{math::vec2(12.0f, top + 8.0f), math::vec2(18.0f, top + 14.0f)});
        CHECK(vertices_in(kit_test::window_draw_list(changed), colour_of(frame, colour_token::PLAY), dot->bounds) > 0);
        CHECK(fieldMarks == field_mark_flags::PERSISTED);
        usize persisted = 0;
        for (const record_item &item : frame.kit().record().items()) {
            persisted += item.kind == widget_kind::NUMBER_FIELD && item.line == colour_token::PERSIST ? 1 : 0;
        }
        CHECK(persisted == 3);

        // editor UX round 2, item 14: pinnable with nothing pinned shows no pin (Alt + click pins; no right-side
        // pin); the dot keeps the status column.
        marks.pinnable = true;
        (void) frame.frame(body);
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 0);
        CHECK(frame.kit().record().count(widget_kind::DOT) == 1);

        // editor UX round 2, item 14: pinned, the pin takes the status column in place of the dot: the column by the
        // first line (x 10 to 21), the 11 px icon in persist on no fill, named by pinLabel.
        marks.pin = pin_state::PINNED;
        const ImGuiWindow *pinned = frame.frame(body);
        CHECK(frame.kit().record().count(widget_kind::DOT) == 0);
        const record_item *pin = first_of(frame, widget_kind::PIN_TOGGLE);
        REQUIRE(pin != nullptr);
        CHECK(pin->bounds == rect{math::vec2(10.0f, top), math::vec2(21.0f, top + 22.0f)});
        CHECK(frame.kit().record().text_of(*pin) == "Pin this value");
        CHECK(pin->has(item_state_flags::INTERACTIVE));
        CHECK(pin->fill == colour_token::CLEAR);
        CHECK(pin->text == colour_token::PERSIST);
        const theme_colour persist = colour_of(frame, colour_token::PERSIST);
        const rect icon = bounds_in(kit_test::window_draw_list(pinned), persist, pin->bounds);
        CHECK_FALSE(icon.empty());
        CHECK(icon.width() <= 11.0f);
        CHECK(icon.height() <= 11.0f);
        marks.pin = pin_state::PARTIAL;
        (void) frame.frame(body);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->fill == colour_token::CLEAR);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->text == colour_token::PERSIST);
        marks.pin = pin_state::COVERED;
        (void) frame.frame(body);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->fill == colour_token::CLEAR);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->text == colour_token::PERSIST);
        CHECK_FALSE(first_of(frame, widget_kind::PIN_TOGGLE)->has(item_state_flags::INTERACTIVE));

        // pin_pressed reports the pin's press, never a covered one's.
        const math::vec2 pinAt = pin->bounds.centre();
        click(frame, pinAt, body);
        CHECK_FALSE(pinPressed);
        // editor UX round 2, item 14: the press of a shown pin (PINNED: it unpins), as the right pin's was of OFF.
        marks.pin = pin_state::PINNED;
        click(frame, pinAt, body);
        CHECK(pinPressed);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - the host of its values: left to right GAP_ROW apart, width 0 the rest, then a note") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        u32 bareId = 0;
        const std::function<void()> body = [&] {
            bareId = field_id("count");
            property_grid grid("inspector");
            property_section section(grid, "cell", {.title = "CellBehaviour"});
            {
                // The mockup's Revealed row: a checkbox, then the inline note.
                property_row row(section, "revealed", {.label = "Revealed"});
                (void) checkbox("value", {.checked = true});
                row.note("changed by play");
            }
            {
                // Two placed values: a measured one, then one that takes the rest.
                const property_row row(section, "adjacent", {.label = "Adjacent"});
                i32 adjacent = 2;
                (void) number_field("count", adjacent, {.width = 60.0f});
                std::string text = "rest";
                (void) text_field("rest", text);
            }
            // A widget in the section without a rectangle goes on the body's next line, across it.
            label({.text = "a line of the body"});
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const record_item revealed = recorded(frame, "revealed");
        const record_item *check = first_of(frame, widget_kind::CHECKBOX);
        REQUIRE(check != nullptr);
        // editor UX round 2, item 14: the values start at 119 (after the label's gap, #419) and reach the row's end
        // at 330 (no pin slot).
        CHECK(check->bounds.min.x == 119.0f);
        CHECK(check->bounds.width() == 14.0f);
        CHECK(check->bounds.centre().y == revealed.bounds.centre().y);
        const record_item *note = with_text(frame, "changed by play");
        REQUIRE(note != nullptr);
        CHECK(note->bounds.min.x == 119.0f + 14.0f + 6.0f);
        CHECK(note->bounds.max.x == 330.0f);
        CHECK(note->role == type_role::CAPTION);
        CHECK(note->text == colour_token::FAINT);

        const record_item adjacent = recorded(frame, "adjacent");
        const record_item *count = frame.kit().record().find("##count");
        const record_item *rest = frame.kit().record().find("##rest");
        REQUIRE(count != nullptr);
        REQUIRE(rest != nullptr);
        const f32 top = adjacent.bounds.min.y;
        const f32 bottom = adjacent.bounds.max.y;
        // editor UX round 2, item 14: from 119 (#419) to the row's end at 330.
        CHECK(count->bounds == rect{math::vec2(119.0f, top), math::vec2(179.0f, bottom)});
        CHECK(rest->bounds == rect{math::vec2(185.0f, top), math::vec2(330.0f, bottom)});
        // The values' ids are scoped under their row: "count" is the row's own.
        CHECK(count->id != bareId);

        const record_item *line = with_text(frame, "a line of the body");
        REQUIRE(line != nullptr);
        CHECK(line->bounds.min.x == 10.0f);
        CHECK(line->bounds.min.y == adjacent.bounds.max.y + 5.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - a matrix row of four lines, line() for each, and a read-only or mixed row's marks") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<rect, 5> lines = {};
        rect values = {};
        field_mark_flags readOnly = field_mark_flags::NONE;
        field_mark_flags mixed = field_mark_flags::NONE;
        (void) frame.frame([&] {
            property_grid grid("inspector");
            property_section section(grid, "matrix", {.title = "Matrix"});
            {
                const property_row row(section, "world", {.label = "World", .lines = 4});
                values = row.values();
                for (u32 index = 0; index < 5; ++index) {
                    lines[index] = row.line(index);
                }
            }
            {
                const property_row row(section, "guid", {.label = "Guid", .readOnly = true});
                readOnly = row.field_marks();
            }
            {
                const property_row_props props = {.label = "Speed", .marks = {.persisted = true}, .mixed = true};
                const property_row row(section, "speed", props);
                mixed = row.field_marks();
            }
        });
        const record_item world = recorded(frame, "world");
        // Four lines of 22, 5 apart: 103 tall, the label and the marks on the first.
        CHECK(world.bounds.height() == 22.0f * 4.0f + 5.0f * 3.0f);
        // editor UX round 2, item 14: the values from 119 (#419) to the row's end at 330 (no pin slot).
        CHECK(values == rect{math::vec2(119.0f, world.bounds.min.y), math::vec2(330.0f, world.bounds.max.y)});
        for (u32 index = 0; index < 4; ++index) {
            CAPTURE(index);
            CHECK(lines[index].min.y == world.bounds.min.y + 27.0f * static_cast<f32>(index));
            CHECK(lines[index].height() == 22.0f);
            CHECK(lines[index].min.x == 119.0f);
            CHECK(lines[index].max.x == 330.0f);
        }
        // An index past the end is the last line.
        CHECK(lines[4] == lines[3]);
        CHECK(recorded(frame, "guid").bounds.min.y == world.bounds.max.y + 5.0f);
        CHECK(readOnly == field_mark_flags::READ_ONLY);
        CHECK(mixed == (field_mark_flags::PERSISTED | field_mark_flags::MIXED));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_group - a chevron and its label in the label slot, the rows inside indented, collapsing") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        bool open = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "script", {.title = "Script"});
            {
                const property_group_props props = {.label = "fields", .detail = "2 values", .defaultOpen = true};
                property_group fields(section, "/fields", props);
                open = fields.open();
                if (fields.open()) {
                    {
                        const property_row row(section, "/fields/speed", {.label = "speed"});
                    }
                    {
                        const property_group nested(section, "/fields/inner", {.label = "inner", .defaultOpen = true});
                        if (nested.open()) {
                            const property_row deep(section, "/fields/inner/x", {.label = "x"});
                        }
                    }
                }
            }
            const property_row after(section, "after", {.label = "after"});
        };
        (void) frame.frame(body);
        const ImGuiWindow *window = frame.frame(body);
        CHECK(open);
        const record_item group = recorded(frame, "/fields");
        CHECK(group.kind == widget_kind::PROPERTY_GROUP);
        CHECK(group.has(item_state_flags::INTERACTIVE));
        CHECK(frame.kit().record().text_of(group) == "fields 2 values");
        // The chevron at the label slot's start, the label after it and GAP_ICON_TEXT (editor UX round 2, item 14:
        // the label slot starts at 27, after the 11 px status column).
        const rect chevron = bounds_in(kit_test::window_draw_list(window), colour_of(frame, colour_token::MUTED),
          rect{math::vec2(27.0f, group.bounds.min.y), math::vec2(37.0f, group.bounds.max.y)});
        CHECK_FALSE(chevron.empty());
        // The rows inside: their own ids under the group's, their labels in 14 px per depth; the slots stay.
        const record_item *speed = with_text(frame, "speed");
        const record_item *deep = with_text(frame, "x");
        REQUIRE(speed != nullptr);
        REQUIRE(deep != nullptr);
        CHECK(speed->bounds.min.x == 10.0f);
        CHECK(speed->bounds.min.y == group.bounds.max.y + 5.0f);
        const record_item after = recorded(frame, "after");
        CHECK(frame.kit().record().text_of(after) == "after");
        // Label text positions: depth 0 at 27, depth 1 at 41, depth 2 at 55 (the glyphs start there; editor UX round
        // 2, item 14: 5 px further in than at 22, 36, 50, after the 11 px status column).
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const theme_colour muted = colour_of(frame, colour_token::MUTED);
        CHECK(bounds_in(drawList, muted, after.bounds).min.x >= 26.0f);
        CHECK(bounds_in(drawList, muted, after.bounds).min.x < 29.0f);
        CHECK(bounds_in(drawList, muted, speed->bounds).min.x >= 40.0f);
        CHECK(bounds_in(drawList, muted, speed->bounds).min.x < 43.0f);
        CHECK(bounds_in(drawList, muted, deep->bounds).min.x >= 54.0f);
        CHECK(bounds_in(drawList, muted, deep->bounds).min.x < 57.0f);

        // A click on the group collapses it and its rows; the row after it moves up.
        const f32 afterOpen = after.bounds.min.y;
        click(frame, group.bounds.centre(), body);
        CHECK_FALSE(open);
        (void) frame.frame(body);
        CHECK(with_text(frame, "speed") == nullptr);
        CHECK(recorded(frame, "after").bounds.min.y < afterOpen);
        CHECK(recorded(frame, "after").bounds.min.y == recorded(frame, "/fields").bounds.max.y + 5.0f);
    }

    TEST_CASE("property_reveal - a collapsed section and group open on the way, the row scrolls into view, lit") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 800.0f));
        // The bundled fonts: the row's label is drawn, over the highlight.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        property_reveal reveal;
        const std::function<void()> body = [&] {
            // The panel's scrolling content: 200 tall, the sections far taller.
            ImGui::BeginChild("content", ImVec2(INSPECTOR, 200.0f));
            {
                property_grid grid("inspector", {.reveal = &reveal});
                for (const std::string_view key : {"a", "b", "c", "d", "e"}) {
                    property_section section(grid, key, {.title = key, .defaultOpen = key != "e"});
                    if (!section.open()) {
                        continue;
                    }
                    for (const std::string_view row : {"one", "two", "three", "four"}) {
                        const property_row line(section, row, {.label = row});
                    }
                    if (key == "e") {
                        const property_group group(section, "/material", {.label = "material"});
                        if (group.open()) {
                            const property_row colour(section, "/material/colour", {.label = "colour"});
                        }
                    }
                }
            }
            ImGui::EndChild();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        ImGuiWindow *content = nullptr;
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (std::string_view(window->Name).starts_with("Kit/content_")) {
                content = window;
            }
        }
        REQUIRE(content != nullptr);
        CHECK(content->Scroll.y == 0.0f);
        CHECK(frame.kit().record().find("/material/colour") == nullptr);

        // The section "e" is closed and its group too: both open on the way to the row.
        reveal.request("e", "/material/colour");
        CHECK(reveal.pending());
        (void) frame.frame(body);
        CHECK_FALSE(reveal.pending());
        const record_item *target = frame.kit().record().find("/material/colour");
        REQUIRE(target != nullptr);
        CHECK(reveal.highlighted() == target->id);
        // The scroll lands the next frame: the row inside the content's view.
        (void) frame.frame(body);
        target = frame.kit().record().find("/material/colour");
        REQUIRE(target != nullptr);
        CHECK(content->Scroll.y > 0.0f);
        CHECK(target->bounds.min.y >= content->InnerRect.Min.y);
        CHECK(target->bounds.max.y <= content->InnerRect.Max.y);
        // Lit: a persistSoft band behind the row, reaching 4 across and 2 down past it.
        const theme_colour band = colour_of(frame, colour_token::PERSIST_SOFT);
        const rect lit = bounds_in(*content->DrawList, band, target->bounds.inset(-6.0f));
        CHECK(kit_test::near(lit, target->bounds.inset(-4.0f, -2.0f)));
        // Painted before the row's label, which lies over it, in text while the band shows (muted has 4.39:1 on
        // persistSoft in Synthwave, 3.16.12).
        const theme_colour text = colour_of(frame, colour_token::BODY_TEXT);
        const usize bandAt = first_written_in(*content->DrawList, band, target->bounds.inset(-6.0f));
        const usize labelAt = first_written_in(*content->DrawList, text, target->bounds);
        CHECK(bandAt < labelAt);
        CHECK(labelAt < static_cast<usize>(content->DrawList->VtxBuffer.Size));
        // The section and group stay open afterwards.
        (void) frame.frame(body);
        CHECK(frame.kit().record().find("/material/colour") != nullptr);

        // A request of a section alone lights its header and scrolls it into view.
        reveal.request("a");
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(reveal.highlighted() == recorded(frame, "a").id);
        CHECK(content->Scroll.y == 0.0f);
        CHECK(vertices_in(*content->DrawList, band, recorded(frame, "a").bounds) > 0);
    }

    TEST_CASE("property_reveal - a request for a part of a row's value is met by that row, a lookalike key is not") {
        // A row draws its value whole (a vector's components), so an agent's pin of "position.x" ("/position/0") goes
        // to the row "/position": its key extends the row's as a path does, by '/', '.' or '['.
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        property_reveal reveal;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "transform", {.title = "Transform"});
            for (const std::string_view key : {"/positional", "/position", "/scale"}) {
                const property_row row(section, key, {.label = key});
            }
        };
        (void) frame.frame(body);
        for (const std::string_view part : {"/position/0", "/position.x", "/position[1]"}) {
            CAPTURE(part);
            reveal.request("transform", part);
            (void) frame.frame(body);
            CHECK_FALSE(reveal.pending());
            CHECK(reveal.highlighted() == recorded(frame, "/position").id);
            reveal.cancel();
        }
        // The row itself is still met by its own key, and the row before it, whose key only starts alike, never is.
        reveal.request("transform", "/positional");
        (void) frame.frame(body);
        CHECK(reveal.highlighted() == recorded(frame, "/positional").id);
        // A key that only starts like a row's ("/positionX" is no part of "/position") meets nothing and is dropped.
        reveal.cancel();
        reveal.request("transform", "/positionX");
        for (u32 frameIndex = 0; frameIndex < REVEAL_PATIENCE; ++frameIndex) {
            (void) frame.frame(body);
        }
        CHECK_FALSE(reveal.pending());
        CHECK(reveal.highlighted() == 0);
    }

    TEST_CASE("property_reveal - the highlight holds REVEAL_HOLD_SECONDS, fades over REVEAL_FADE_SECONDS, is gone") {
        // reveal_strength, pure.
        CHECK(reveal_strength(-1.0) == 1.0f);
        CHECK(reveal_strength(0.0) == 1.0f);
        CHECK(reveal_strength(static_cast<f64>(REVEAL_HOLD_SECONDS)) == 1.0f);
        const f64 halfway = static_cast<f64>(REVEAL_HOLD_SECONDS) + static_cast<f64>(REVEAL_FADE_SECONDS) * 0.5;
        CHECK(reveal_strength(halfway) == doctest::Approx(0.5f));
        CHECK(reveal_strength(static_cast<f64>(REVEAL_HOLD_SECONDS + REVEAL_FADE_SECONDS)) == 0.0f);
        CHECK(reveal_strength(100.0) == 0.0f);
        CHECK(reveal_strength(std::numeric_limits<f64>::quiet_NaN()) == 0.0f);
        CHECK(reveal_strength(std::numeric_limits<f64>::infinity()) == 0.0f);

        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        property_reveal reveal;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "transform", {.title = "Transform"});
            const property_row row(section, "position", {.label = "Position"});
        };
        (void) frame.frame(body);
        reveal.request("transform", "position");
        const ImGuiWindow *window = frame.frame(body);
        const u32 id = recorded(frame, "position").id;
        const theme_colour soft = colour_of(frame, colour_token::PERSIST_SOFT);
        const rect area = recorded(frame, "position").bounds.inset(-4.0f, -2.0f);
        CHECK(vertices_in(kit_test::window_draw_list(window), soft, area) > 0);
        CHECK(reveal.strength(id, ImGui::GetTime()) == 1.0f);
        CHECK(reveal.strength(id + 1, ImGui::GetTime()) == 0.0f);
        CHECK(reveal.strength(0, ImGui::GetTime()) == 0.0f);
        // Halfway through the fade the band is half as opaque.
        ImGui::GetCurrentContext()->Time += halfway;
        window = frame.frame(body);
        theme_colour faded = soft;
        faded.a = static_cast<u8>(std::lround(static_cast<f32>(soft.a) * reveal.strength(id, ImGui::GetTime())));
        CHECK(faded.a < soft.a);
        CHECK(faded.a > 0);
        CHECK(vertices_in(kit_test::window_draw_list(window), soft, area) == 0);
        CHECK(vertices_in(kit_test::window_draw_list(window), faded, area) > 0);
        // Then it is gone.
        ImGui::GetCurrentContext()->Time += static_cast<f64>(REVEAL_FADE_SECONDS);
        window = frame.frame(body);
        CHECK(reveal.strength(id, ImGui::GetTime()) == 0.0f);
        // No vertex of persistSoft's colour, at any opacity.
        usize band = 0;
        for (const ImDrawVert &vertex : kit_test::window_draw_list(window).VtxBuffer) {
            const ImU32 rgb = vertex.col & IM_COL32(255, 255, 255, 0);
            band += rgb == IM_COL32(soft.r, soft.g, soft.b, 0) ? 1 : 0;
        }
        CHECK(band == 0);
    }

    TEST_CASE("property_reveal - a target that never shows is dropped after REVEAL_PATIENCE frames, cancel clears") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        property_reveal reveal;
        bool drawGrid = true;
        const std::function<void()> body = [&] {
            if (!drawGrid) {
                return;
            }
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "transform", {.title = "Transform"});
            const property_row row(section, "position", {.label = "Position"});
        };
        (void) frame.frame(body);
        reveal.request("transform", "missing");
        for (u32 frameIndex = 0; frameIndex + 1 < REVEAL_PATIENCE; ++frameIndex) {
            (void) frame.frame(body);
            CHECK(reveal.pending());
        }
        (void) frame.frame(body);
        CHECK_FALSE(reveal.pending());
        CHECK(reveal.highlighted() == 0);
        CHECK(reveal.section() == "transform");
        CHECK(reveal.row() == "missing");

        // Frames that draw no grid (the panel hidden) do not count: the request waits for the grid.
        reveal.request("transform", "position");
        drawGrid = false;
        for (u32 frameIndex = 0; frameIndex < REVEAL_PATIENCE * 2; ++frameIndex) {
            (void) frame.frame(body);
        }
        CHECK(reveal.pending());
        drawGrid = true;
        (void) frame.frame(body);
        CHECK_FALSE(reveal.pending());
        CHECK(reveal.highlighted() == recorded(frame, "position").id);

        // A new request replaces the pending one; cancel drops it and the highlight.
        reveal.request("transform", "missing");
        reveal.request("other");
        CHECK(reveal.section() == "other");
        CHECK(reveal.row().empty());
        reveal.cancel();
        CHECK_FALSE(reveal.pending());
        CHECK(reveal.highlighted() == 0);
    }

    TEST_CASE("property_grid - a custom block is revealed by its own key and lit behind its contents") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        property_reveal reveal;
        bool lit = false;
        const rect block{math::vec2(0.0f, 0.0f), math::vec2(INSPECTOR, 90.0f)};
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            lit = grid.reveal("entity", block);
            label({.text = "Cell (19)"}, block);
        };
        (void) frame.frame(body);
        CHECK_FALSE(lit);
        // A request with a row is no block's.
        reveal.request("entity", "position");
        (void) frame.frame(body);
        CHECK_FALSE(lit);
        CHECK(reveal.pending());
        reveal.request("entity");
        const ImGuiWindow *window = frame.frame(body);
        CHECK(lit);
        CHECK_FALSE(reveal.pending());
        CHECK(vertices_in(kit_test::window_draw_list(window), colour_of(frame, colour_token::PERSIST_SOFT), block) > 0);
        // A grid without a reveal lights nothing.
        (void) frame.frame([&] {
            property_grid grid("inspector");
            CHECK_FALSE(grid.reveal("entity", block));
            CHECK(grid.width() == INSPECTOR);
            CHECK(grid.left() == 0.0f);
            CHECK(grid.pin_column());
        });
    }

    TEST_CASE("property_section - note() lines in CAPTION, and a row of a closed section asserts") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        (void) frame.frame([] {
            property_grid grid("inspector");
            property_section section(grid, "tag", {.title = "Tag"});
            section.note("(no editable data)");
            section.note("could not read it", colour_token::ERR);
        });
        const record_item *first = with_text(frame, "(no editable data)");
        const record_item *second = with_text(frame, "could not read it");
        REQUIRE(first != nullptr);
        REQUIRE(second != nullptr);
        CHECK(first->role == type_role::CAPTION);
        CHECK(first->text == colour_token::FAINT);
        CHECK(first->bounds.min == math::vec2(10.0f, 1.0f + 28.0f + 8.0f));
        CHECK(first->bounds.width() == 320.0f);
        CHECK(first->bounds.height() == 16.0f);
        CHECK(second->text == colour_token::ERR);
        CHECK(second->bounds.min.y == first->bounds.max.y + 5.0f);

        conjure::testing::expect_assert asserts = {};
        (void) frame.frame([] {
            property_grid grid("inspector");
            property_section section(grid, "tag", {.title = "Tag", .defaultOpen = false});
            if (!section.open()) {
                const property_row row(section, "position", {.label = "Position"});
            }
        });
        CHECK(asserts.count() == 2);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property containers - steady frames allocate nothing, and every id of an inspector is unique") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 800.0f));
        property_reveal reveal;
        std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
        std::array<f32, 3> colour = {1.0f, 0.8f, 0.6f};
        std::string texture = "cell_open";
        usize space = 1;
        constexpr std::array<std::string_view, 2> SPACES = {"Local", "World"};
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            transform_section(grid, position, true);
            property_section sprite(grid, "sprite", {.title = "Sprite", .checked = true});
            if (sprite.open()) {
                {
                    const property_row row(sprite, "texture", {.label = "Texture"});
                    (void) asset_slot("value", texture, {.thumbnail = theme_colour{0xd6, 0xdb, 0xe3, 0xff}});
                }
                {
                    const property_row row(sprite, "colour", {.label = "Colour"});
                    (void) colour_swatch("value", colour);
                }
                {
                    const property_row row(sprite, "space", {.label = "Space"});
                    (void) enum_field("value", space, {.names = SPACES});
                }
                const property_group group(sprite, "/extra", {.label = "extra", .defaultOpen = true});
                if (group.open()) {
                    property_row row(sprite, "/extra/flag", {.label = "flag"});
                    (void) checkbox("value", {.checked = false});
                    row.note("changed by play");
                }
            }
        };
        for (i32 warm = 0; warm < 3; ++warm) {
            (void) frame.frame(body);
        }
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        // Every id the frame recorded is its own (the values of different rows share keys such as "value").
        std::vector<u32> ids = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.id != 0) {
                ids.push_back(item.id);
            }
        }
        std::sort(ids.begin(), ids.end());
        CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
        CHECK(ids.size() > 10);
    }

    TEST_CASE("property containers - no row keeps a pin slot: with pinColumn or without, the values reach the end") {
        // editor UX round 2, item 14: the trailing pin slot is gone (was: pinColumn false gave the values its slot and
        // gap). The values end at the row's end either way, and a pinnable row with nothing pinned shows no pin.
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        rect values = {};
        for (const bool pinColumn : {false, true}) {
            CAPTURE(pinColumn);
            (void) frame.frame([&] {
                property_grid grid("inspector", {.pinColumn = pinColumn});
                property_section section(grid, "transform", {.title = "Transform"});
                const property_row row(section, "position", {.label = "Position", .marks = {.pinnable = true}});
                values = row.values();
            });
            CHECK(values.min.x == 119.0f);
            CHECK(values.max.x == 330.0f);
            CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 0);
        }
    }

    TEST_CASE("property_grid - width gives it its own width, and 0, a negative or no finite width the line's") {
        // A window much wider than the inspector: the grid at the mockup's 340 keeps the inspector's slots.
        kit_test::kit_test_frame frame(math::vec2(1000.0f, 400.0f));
        rect header = {};
        rect values = {};
        f32 width = 0.0f;
        math::vec2 below(0.0f);
        const auto draw = [&](f32 asked) {
            (void) frame.frame([&] {
                {
                    property_grid grid("inspector", {.width = asked});
                    width = grid.width();
                    property_section section(grid, "transform", {.title = "Transform"});
                    header = section.header();
                    const property_row row(section, "position", {.label = "Position", .marks = {.pinnable = true}});
                    values = row.values();
                }
                below = layout_cursor();
            });
        };
        draw(INSPECTOR);
        CHECK(width == INSPECTOR);
        CHECK(header.min.x == 0.0f);
        CHECK(header.max.x == INSPECTOR);
        // editor UX round 2, item 14: the inspector's values slot is 119 (#419) to 330 (no pin slot).
        CHECK(values.min.x == 119.0f);
        CHECK(values.max.x == 330.0f);
        // What follows the grid starts under it, at the window's left.
        CHECK(below.x == 0.0f);
        CHECK(below.y >= header.max.y);
        constexpr f32 NOT_A_NUMBER = std::numeric_limits<f32>::quiet_NaN();
        constexpr f32 INFINITE_WIDTH = std::numeric_limits<f32>::infinity();
        for (const f32 asked : {0.0f, -5.0f, NOT_A_NUMBER, INFINITE_WIDTH}) {
            CAPTURE(asked);
            draw(asked);
            CHECK(width == 1000.0f);
            CHECK(header.max.x == 1000.0f);
        }
    }

    TEST_CASE("property_label_width - a wider label slot at the kit's scale, never under LABEL_WIDTH") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        CHECK(property_label_width(0.0f, tokens) == 78.0f);
        CHECK(property_label_width(40.0f, tokens) == 78.0f);
        CHECK(property_label_width(-120.0f, tokens) == 78.0f);
        CHECK(property_label_width(std::numeric_limits<f32>::quiet_NaN(), tokens) == 78.0f);
        CHECK(property_label_width(std::numeric_limits<f32>::infinity(), tokens) == 78.0f);
        CHECK(property_label_width(140.0f, tokens) == 140.0f);
        CHECK(property_label_width(140.4f, tokens) == 140.0f);
        // At 150 %: the width scaled and rounded, LABEL_WIDTH scaled as the floor.
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.5f);
        const token_set &large = frame.kit().tokens();
        CHECK(property_label_width(140.0f, large) == 210.0f);
        CHECK(property_label_width(0.0f, large) == large.px(metric::LABEL_WIDTH));
        CHECK(property_label_width(60.0f, large) == large.px(metric::LABEL_WIDTH));

        // arrange_property_row with it: the label slot widens, the values start after it and take what is left.
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.0f);
        const rect row{math::vec2(10.0f, 40.0f), math::vec2(330.0f, 62.0f)};
        // editor UX round 2, item 14: the label after the 11 px status column, the values to the row's end (no pin).
        const property_row_slots slots = arrange_property_row(row, frame.kit().tokens(), 140.0f);
        CHECK(slots.label == rect{math::vec2(27.0f, 40.0f), math::vec2(167.0f, 62.0f)});
        CHECK(slots.values == rect{math::vec2(181.0f, 40.0f), math::vec2(330.0f, 62.0f)});
        CHECK(arrange_property_row(row, frame.kit().tokens(), 20.0f) ==
              arrange_property_row(row, frame.kit().tokens()));
    }

    TEST_CASE("property_section - the divider shows at rest in line2, stays line2 hovered and dragged, kept, resets") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        std::string_view panel = "inspector";
        f32 width = INSPECTOR;
        property_row_slots first = {};
        property_row_slots last = {};
        rect header = {};
        const std::function<void()> body = [&] {
            property_grid grid(panel, {.width = width, .resizable = true});
            property_section section(grid, "transform", {.title = "Transform"});
            header = section.header();
            {
                const property_row row(section, "position", {.label = "Position"});
                first = row.slots();
            }
            const property_group group(section, "extra", {.label = "Extra", .defaultOpen = true});
            REQUIRE(group.open());
            const property_row row(section, "scale", {.label = "Scale", .lines = 2});
            last = row.slots();
            CHECK(first.label.width() == section.label_width());
            CHECK(first.values.min.x == last.values.min.x);
        };
        const auto draw = [&](const math::vec2 &at, bool held) {
            frame.set_mouse(at, held);
            return frame.frame(body);
        };
        // The owner's ruling on form 17c: the divider shows at rest in quiet line2, so it can be found. His round 5
        // look changed this test's line, which ran from the first row to the last, faint hovered and accent dragged:
        // "Keep the line using the dark accent colour, I don't like the changing hovered or clicked. I think width
        // should be per component, a single line running from the header bar to the bottom of it's panel". So one
        // 1 px line2 line from just below the header to the section's bottom (the last row's, then the 10 px
        // padding), line2 at rest, under the pointer and while dragged.
        const ImGuiWindow *rest = frame.frame(body);
        const rect gap{
          math::vec2(first.label.max.x, first.label.min.y),
          math::vec2(first.values.min.x, first.label.max.y),
        };
        const theme_colour line = colour_of(frame, colour_token::LINE2);
        const theme_colour faint = colour_of(frame, colour_token::FAINT);
        const theme_colour accent = colour_of(frame, colour_token::ACCENT);
        const auto runs = [&gap](const ImGuiWindow *window, const theme_colour &colour) {
            return editor_test::drawn_runs(kit_test::window_draw_list(window), colour, gap.min.x, gap.max.x);
        };
        const f32 bottom = last.values.max.y + 10.0f;
        CHECK(first.label.width() == 78.0f);
        const std::vector<rect> restRuns = runs(rest, line);
        REQUIRE(restRuns.size() == 1);
        CHECK(restRuns.front().width() == 1.0f);
        CHECK(restRuns.front().min.y == header.max.y);
        CHECK(restRuns.front().max.y == bottom);
        CHECK(runs(rest, accent).empty());
        CHECK(runs(rest, faint).empty());
        const math::vec2 from(gap.centre().x, last.values.max.y - 5.0f);
        const ImGuiWindow *hover = draw(from, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const std::vector<rect> hoverRuns = runs(hover, line);
        REQUIRE(hoverRuns.size() == 1);
        CHECK(hoverRuns.front().width() == 1.0f);
        CHECK(hoverRuns.front().min.y == header.max.y);
        CHECK(hoverRuns.front().max.y == bottom);
        CHECK(runs(hover, faint).empty());
        CHECK(runs(hover, accent).empty());
        (void) draw(from, true);
        const ImGuiWindow *held = draw(from - math::vec2(70.0f, 0.0f), true);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const rect heldGap{
          math::vec2(first.label.max.x, first.label.min.y),
          math::vec2(first.values.min.x, first.label.max.y),
        };
        const std::vector<rect> heldRuns =
          editor_test::drawn_runs(kit_test::window_draw_list(held), line, heldGap.min.x, heldGap.max.x);
        REQUIRE(heldRuns.size() == 1);
        CHECK(heldRuns.front().width() == 1.0f);
        CHECK(heldRuns.front().min.y == header.max.y);
        CHECK(editor_test::drawn_runs(kit_test::window_draw_list(held), accent, heldGap.min.x, heldGap.max.x).empty());
        CHECK(first.label.width() == 48.0f);
        (void) draw(from + math::vec2(150.0f, 0.0f), true);
        CHECK(first.values.width() == 165.0f);
        (void) draw(from, true);
        CHECK(first.label.width() == 78.0f);
        const math::vec2 moved = from + math::vec2(30.0f, 0.0f);
        (void) draw(moved, true);
        (void) draw(moved, false);
        CHECK(first.label.width() == 108.0f);

        panel = "another";
        (void) frame.frame(body);
        CHECK(first.label.width() == 78.0f);
        panel = "inspector";
        width = 260.0f;
        (void) frame.frame(body);
        CHECK(first.label.width() == 78.0f);
        // Clicking without moving on a clamped divider keeps the width chosen in the wider panel.
        click(frame, gap.centre(), body);
        width = INSPECTOR;
        (void) frame.frame(body);
        CHECK(first.label.width() == 108.0f);
        click(frame, moved, body);
        click(frame, moved, body);
        (void) frame.frame(body);
        CHECK(first.label.width() == 78.0f);
        // A quick drag can first move in the frame the button comes up.
        (void) draw(from, false);
        (void) draw(from, true);
        (void) draw(from - math::vec2(15.0f, 0.0f), false);
        CHECK(first.label.width() == 63.0f);
    }

    TEST_CASE("property_grid - labelWidth widens every row's and group's label slot, 0 keeps LABEL_WIDTH") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        // The bundled fonts, so the group's texts are drawn.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        property_row_slots rowSlots = {};
        f32 gridLabel = 0.0f;
        const ImGuiWindow *window = nullptr;
        const auto draw = [&](f32 labelWidth) {
            window = frame.frame([&] {
                property_grid grid("settings", {.width = INSPECTOR, .pinColumn = false, .labelWidth = labelWidth});
                gridLabel = grid.label_width();
                property_section section(grid, "time", {.title = "Time"});
                {
                    const property_row row(section, "steps", {.label = "Max fixed steps per frame"});
                    rowSlots = row.slots();
                }
                const property_group group(section, "layers", {.label = "Layers", .detail = "3 items"});
            });
        };
        const auto group_area = [&frame]() {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::PROPERTY_GROUP) {
                    return item.bounds;
                }
            }
            FAIL("no group recorded");
            return rect{};
        };
        draw(0.0f);
        CHECK(gridLabel == 78.0f);
        CHECK(rowSlots.label.width() == 78.0f);
        const f32 restValues = rowSlots.values.min.x;
        // The group's detail ("3 items", muted) starts in the values slot, right after the 78 px label.
        const rect group = group_area();
        const rect between{math::vec2(restValues, group.min.y), math::vec2(restValues + 60.0f, group.max.y)};
        const theme_colour muted = colour_of(frame, colour_token::MUTED);
        CHECK(vertices_in(kit_test::window_draw_list(window), muted, between) > 0);

        draw(150.0f);
        CHECK(gridLabel == 150.0f);
        CHECK(rowSlots.label.width() == 150.0f);
        CHECK(rowSlots.values.min.x == restValues + 72.0f);
        CHECK(rowSlots.values.max.x == INSPECTOR - 10.0f);
        // The group's label slot widened with the rows': its detail starts past that band, its short label before it.
        CHECK(vertices_in(kit_test::window_draw_list(window), muted, between) == 0);
        const rect moved{math::vec2(restValues + 72.0f, group.min.y), math::vec2(INSPECTOR, group.max.y)};
        CHECK(vertices_in(kit_test::window_draw_list(window), muted, moved) > 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("to_string - pin states and overlay corners") {
        CHECK(to_string(pin_state::OFF) == "off");
        CHECK(to_string(pin_state::PINNED) == "pinned");
        CHECK(to_string(pin_state::COVERED) == "covered");
        CHECK(to_string(pin_state::PARTIAL) == "partial");
        CHECK(to_string(static_cast<pin_state>(200)).empty());
        CHECK(to_string(overlay_corner::TOP_LEFT) == "top_left");
        CHECK(to_string(overlay_corner::TOP_RIGHT) == "top_right");
        CHECK(to_string(overlay_corner::BOTTOM_LEFT) == "bottom_left");
        CHECK(to_string(overlay_corner::BOTTOM_RIGHT) == "bottom_right");
        CHECK(to_string(static_cast<overlay_corner>(200)).empty());
    }

    TEST_CASE("place_overlay and arrange_overlay - corners and offsets scaled, lines, gaps and trailing spans") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        const token_set &tokens = frame.kit().tokens();
        const rect picture{math::vec2(263.0f, 130.0f), math::vec2(1259.0f, 606.0f)};
        const math::vec2 size(120.0f, 30.0f);
        CHECK(place_overlay({picture, overlay_corner::TOP_LEFT, {12.0f, 12.0f}}, size, tokens).min ==
          math::vec2(275.0f, 142.0f));
        CHECK(place_overlay({picture, overlay_corner::TOP_RIGHT, {12.0f, 12.0f}}, size, tokens).min ==
          math::vec2(1259.0f - 12.0f - 120.0f, 142.0f));
        CHECK(place_overlay({picture, overlay_corner::BOTTOM_LEFT, {12.0f, 10.0f}}, size, tokens).min ==
          math::vec2(275.0f, 606.0f - 10.0f - 30.0f));
        const rect corner = place_overlay({picture, overlay_corner::BOTTOM_RIGHT, {12.0f, 10.0f}}, size, tokens);
        CHECK(corner.max == math::vec2(1259.0f - 12.0f, 606.0f - 10.0f));
        CHECK(corner.size() == size);
        // An offset that is no number is none; at 150 % the offset scales.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(place_overlay({picture, overlay_corner::TOP_LEFT, {nan, 4.0f}}, size, tokens).min ==
          math::vec2(263.0f, 134.0f));
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.5f);
        CHECK(place_overlay({picture, overlay_corner::TOP_LEFT, {12.0f, 12.0f}}, size, frame.kit().tokens()).min ==
          math::vec2(281.0f, 148.0f));
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.0f);

        // Four lines of MONO_SMALL (16 tall), 3 apart, padded 10 8: the stats card.
        const std::array<overlay_span, 4> stats = {
            overlay_span{.text = "frame 1284 sim 21.40 s"},
            overlay_span{.text = "cpu 1.21 ms", .lineBreak = true},
            overlay_span{.text = "draw calls 3 sprites 66", .lineBreak = true},
            overlay_span{.text = "entities 67", .lineBreak = true},
        };
        const overlay_arrangement card = arrange_overlay(stats, math::vec2(10.0f, 8.0f), 3.0f, 0.0f, metrics, tokens);
        const f32 cell = 11.0f * 0.6f;
        CHECK(card.count == 4);
        // Rounded up to whole pixels, so an overlay's edges both land on them.
        CHECK(card.size == math::vec2(std::ceil(23.0f * cell + 20.0f), 16.0f * 4.0f + 3.0f * 3.0f + 16.0f));
        CHECK(card.spans[0].min == math::vec2(10.0f, 8.0f));
        CHECK(card.spans[1].min == math::vec2(10.0f, 8.0f + 19.0f));
        CHECK(card.spans[3].min == math::vec2(10.0f, 8.0f + 57.0f));

        // One line: spans GAP_ROW apart, an icon ICON_STATUS and GAP_ICON_TEXT before its text; trailing spans to the
        // right edge of a wider overlay.
        const std::array<overlay_span, 3> line = {
            overlay_span{.text = "Prefab", .role = type_role::BODY},
            overlay_span{.text = "prefabs/cell", .icon = "entity.prefab"},
            overlay_span{.text = "2 overrides", .role = type_role::BODY, .trailing = true},
        };
        const overlay_arrangement banner = arrange_overlay(line, math::vec2(8.0f, 5.0f), 0.0f, 320.0f, metrics, tokens);
        CHECK(banner.size.x == 320.0f);
        CHECK(banner.spans[0].min.x == 8.0f);
        CHECK(banner.spans[1].min.x == 8.0f + 6.0f * 12.0f * 0.6f + 6.0f);
        CHECK(banner.spans[1].width() == doctest::Approx(11.0f + 4.0f + 12.0f * cell));
        CHECK(banner.spans[2].max.x == 320.0f - 8.0f);
        // Each span centred on its line, which is as tall as its tallest (the path's MONO_SMALL, 16).
        CHECK(banner.size.y == 16.0f + 10.0f);
        CHECK(banner.spans[1].centre().y == doctest::Approx(banner.spans[0].centre().y).epsilon(0.05));

        // More spans than an overlay holds are left out; none gives an empty overlay of its padding.
        std::array<overlay_span, MAX_OVERLAY_SPANS + 2> many = {};
        CHECK(arrange_overlay(many, math::vec2(1.0f), 0.0f, 0.0f, metrics, tokens).count == MAX_OVERLAY_SPANS);
        CHECK(arrange_overlay({}, math::vec2(4.0f, 2.0f), 0.0f, 0.0f, metrics, tokens).size == math::vec2(8.0f, 4.0f));
    }

    TEST_CASE("overlay_card - the stats card and the cursor chip at their corners on the overlay fill, no item") {
        kit_test::kit_test_frame frame(math::vec2(1000.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect picture{math::vec2(100.0f, 50.0f), math::vec2(900.0f, 550.0f)};
        math::vec2 before(0.0f);
        math::vec2 after(0.0f);
        const ImGuiWindow *window = frame.frame([&] {
            before = layout_cursor();
            {
                overlay_card stats("stats", {.anchor = {picture, overlay_corner::TOP_LEFT, {12.0f, 12.0f}}});
                stats.span({.text = "frame 1284 sim 21.40 s"});
                stats.span({.text = "entities 67", .lineBreak = true});
            }
            {
                overlay_card chip("cursor", {
                  .anchor = {picture, overlay_corner::BOTTOM_LEFT, {12.0f, 10.0f}}, .look = overlay_look::CHIP,
                });
                chip.span({.text = "cursor -1.25, 0.75"});
                chip.span({.text = "zoom 100%", .colour = colour_token::MUTED});
            }
            after = layout_cursor();
        });
        // Over the picture: the layout cursor is where it was.
        CHECK(after == before);
        const record_item stats = recorded(frame, "stats");
        CHECK(stats.kind == widget_kind::OVERLAY);
        CHECK(stats.fill == colour_token::OVERLAY);
        CHECK_FALSE(stats.has(item_state_flags::HOVERED));
        CHECK(stats.bounds.min == math::vec2(112.0f, 62.0f));
        CHECK(stats.bounds.height() == 8.0f + 16.0f + 3.0f + 16.0f + 8.0f);
        const record_item chip = recorded(frame, "cursor");
        CHECK(chip.bounds.min.x == 112.0f);
        CHECK(chip.bounds.max.y == 540.0f);
        CHECK(chip.bounds.height() == 4.0f + 16.0f + 4.0f);
        const record_item *zoom = with_text(frame, "zoom 100%");
        REQUIRE(zoom != nullptr);
        CHECK(zoom->kind == widget_kind::LABEL);
        CHECK(zoom->text == colour_token::MUTED);
        CHECK(zoom->role == type_role::MONO_SMALL);
        // Its padding: 8 at least, the size rounded up to whole pixels.
        CHECK(zoom->bounds.max.x <= chip.bounds.max.x - 8.0f);
        CHECK(zoom->bounds.max.x > chip.bounds.max.x - 9.0f);
        // The overlay fill, rounded RADIUS_GROUP for the card and RADIUS_CONTROL for the chip (both inside), and
        // the 1 px line edge on its outermost pixels (the v8 images: the fill alone vanished on an empty picture).
        // A chip's fill is the overlay colour made opaque (phase 5: the camera frame's dashes showed through the
        // cursor chip at the mockup's 82 %); a card's is the theme's overlay, translucent as the mockup's stats card
        // (the review of phase 5: every card was opaque, so the Theme editor's overlay alpha reached none of them).
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const theme_colour translucent = colour_of(frame, colour_token::OVERLAY);
        REQUIRE(translucent.a < 255);
        theme_colour overlay = translucent;
        overlay.a = 255;
        const theme_colour line = colour_of(frame, colour_token::LINE);
        CHECK(kit_test::near(bounds_in(drawList, translucent, stats.bounds.inset(-1.0f)), stats.bounds));
        CHECK(kit_test::near(bounds_in(drawList, overlay, chip.bounds.inset(-1.0f)), chip.bounds));
        CHECK(vertices_in(drawList, overlay, stats.bounds.inset(-1.0f)) == 0);
        CHECK(vertices_in(drawList, translucent, chip.bounds.inset(-1.0f)) == 0);
        CHECK(stats.line == colour_token::LINE);
        CHECK(chip.line == colour_token::LINE);
        CHECK(kit_test::near(bounds_in(drawList, line, stats.bounds.inset(-1.0f)), stats.bounds));
        CHECK(kit_test::near(bounds_in(drawList, line, chip.bounds.inset(-1.0f)), chip.bounds));
        // Past the rounded corners nothing inside is in the line's colour: an edge, not a second fill.
        CHECK(vertices_in(drawList, line, stats.bounds.inset(10.0f)) == 0);

        // A card holds MAX_OVERLAY_SPANS spans; one more asserts and is dropped.
        conjure::testing::expect_assert asserts = {};
        (void) frame.frame([&] {
            overlay_card full("full", {.anchor = {picture}});
            for (usize index = 0; index <= MAX_OVERLAY_SPANS; ++index) {
                full.span({.text = "x", .lineBreak = true});
            }
        });
        CHECK(asserts.count() == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("banner - the prefab banner across the line with its edge, the play banner at its corner") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect picture{math::vec2(0.0f, 200.0f), math::vec2(INSPECTOR, 600.0f)};
        math::vec2 below(0.0f);
        const ImGuiWindow *window = frame.frame([&] {
            {
                banner prefab("prefab", {.emphasis = tone::PREFAB});
                prefab.span({
                  .text = "Prefab", .icon = "entity.prefab", .role = type_role::BODY, .colour = colour_token::STRONG,
                });
                prefab.span({.text = "prefabs/cell", .role = type_role::MONO, .colour = colour_token::ACCENT});
                prefab.span({
                  .text = "2 overrides", .role = type_role::BODY, .colour = colour_token::MUTED, .trailing = true,
                });
            }
            below = layout_cursor();
            {
                const overlay_anchor corner = {picture, overlay_corner::BOTTOM_RIGHT, {12.0f, 10.0f}};
                banner play("play", {.emphasis = tone::PLAY, .anchor = corner});
                play.span({.text = "Play mode: changes are discarded on Stop, except", .role = type_role::CAPTION,
                  .colour = colour_token::PLAY_TEXT});
                play.span({.text = "4 persisted", .icon = "persist.pin", .role = type_role::CAPTION,
                  .colour = colour_token::PERSIST, .lineBreak = true});
            }
        });
        const record_item prefab = recorded(frame, "prefab");
        // In the flow: across the line, the mockup's 28 px (PREFAB_BANNER_HEIGHT; the text's line and padding 5 above
        // and below give 25), its spans centred in it.
        CHECK(prefab.bounds == rect{math::vec2(0.0f, 0.0f), math::vec2(INSPECTOR, 28.0f)});
        CHECK(prefab.fill == colour_token::PREFAB_SOFT);
        CHECK(prefab.line == colour_token::PREFAB_LINE);
        CHECK(below.y == prefab.bounds.max.y);
        const record_item *overrides = with_text(frame, "2 overrides");
        REQUIRE(overrides != nullptr);
        CHECK(overrides->bounds.max.x == INSPECTOR - 8.0f);
        const record_item *path = with_text(frame, "prefabs/cell");
        REQUIRE(path != nullptr);
        CHECK(path->text == colour_token::ACCENT);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(vertices_in(drawList, colour_of(frame, colour_token::PREFAB_LINE), prefab.bounds) > 0);

        // Anchored: as wide as its spans, one line (a line break is ignored), on the play fill without an edge.
        const record_item play = recorded(frame, "play");
        CHECK(play.fill == colour_token::PLAY_SOFT);
        CHECK(play.line == colour_token::CLEAR);
        CHECK(play.bounds.max == math::vec2(INSPECTOR - 12.0f, 590.0f));
        CHECK(play.bounds.height() == 4.0f + 16.0f + 4.0f);
        const record_item *persisted = with_text(frame, "4 persisted");
        REQUIRE(persisted != nullptr);
        CHECK(persisted->bounds.max.x <= play.bounds.max.x - 10.0f);
        CHECK(persisted->bounds.max.x > play.bounds.max.x - 11.0f);
        CHECK(persisted->bounds.centre().y == doctest::Approx(play.bounds.centre().y));
        const rect pinned = persisted->bounds.inset(-15.0f, 0.0f);
        CHECK(vertices_in(drawList, colour_of(frame, colour_token::PERSIST), pinned) > 0);
        CHECK(banner_padding(tone::PLAY, frame.kit().tokens()) == math::vec2(10.0f, 4.0f));
        CHECK(banner_padding(tone::PREFAB, frame.kit().tokens()) == math::vec2(8.0f, 5.0f));
        CHECK(banner_padding(tone::ACCENT, frame.kit().tokens()) == math::vec2(8.0f, 5.0f));

        // In a section, the banner takes the body's next line.
        (void) frame.frame([&] {
            property_grid grid("inspector");
            property_section section(grid, "entity", {.title = "Entity"});
            banner prefabInside("inside", {.emphasis = tone::PREFAB});
            prefabInside.span({.text = "Prefab", .role = type_role::BODY});
        });
        CHECK(recorded(frame, "inside").bounds.min.x == 10.0f);
        CHECK(recorded(frame, "inside").bounds.width() == 320.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("picture - the backdrop, the texture and the play border, a surface every button holds, NONE no hover") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr u64 TEXTURE = 0x1234u;
        picture_props props = {.texture = TEXTURE};
        picture_reply reply = {};
        const rect area{math::vec2(100.0f, 50.0f), math::vec2(500.0f, 350.0f)};
        const std::function<void()> body = [&] {
            reply = picture("scene", props, area);
        };
        (void) frame.frame(body);
        const ImGuiWindow *window = frame.frame(body);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        bool textured = false;
        for (const ImDrawCmd &command : drawList.CmdBuffer) {
            textured = textured || static_cast<u64>(command.GetTexID()) == TEXTURE;
        }
        CHECK(textured);
        CHECK(reply.bounds == area);
        CHECK(recorded(frame, "scene").kind == widget_kind::PICTURE);
        // NONE: passive and never hovered, even with the pointer on it.
        frame.set_mouse(area.centre(), false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK_FALSE(reply.hovered);
        CHECK_FALSE(recorded(frame, "scene").has(item_state_flags::INTERACTIVE));

        // A surface: hovered, held by the right button too, pressed on release, and out of keyboard navigation.
        props.input = picture_input::SURFACE;
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(reply.hovered);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        (void) frame.frame(body);
        CHECK(reply.held);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        (void) frame.frame(body);
        CHECK(reply.pressed);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
        (void) frame.frame(body);
        CHECK(reply.held);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
        (void) frame.frame(body);
        frame.set_mouse(math::vec2(5.0f, 5.0f), false);
        (void) frame.frame(body);

        // The backdrops: the theme's viewport fill, black (data), or none; no texture, no image.
        props = {.texture = 0, .backdrop = picture_backdrop::BLACK, .playBorder = true};
        window = frame.frame(body);
        const ImDrawList &black = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(black, theme_colour{0, 0, 0, 255}) > 0);
        for (const ImDrawCmd &command : black.CmdBuffer) {
            CHECK(static_cast<u64>(command.GetTexID()) != TEXTURE);
        }
        // The play border: OVERLINE of play inside the edge.
        const rect border = kit_test::vertex_bounds(black, colour_of(frame, colour_token::PLAY));
        // A 2 px line is drawn from ImGui's line texture: its fringe vertices lie a pixel out, transparent there.
        CHECK(kit_test::near(border, area, 1.5f));
        CHECK(recorded(frame, "scene").line == colour_token::PLAY);
        props = {.backdrop = picture_backdrop::NONE};
        window = frame.frame(body);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), theme_colour{0, 0, 0, 255}) == 0);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), colour_of(frame, colour_token::PLAY)) == 0);

        // Without a rectangle it fills the rest of the content region.
        (void) frame.frame([&] {
            label({.text = "above"});
            reply = picture("rest", {});
        });
        CHECK(reply.bounds.min.x == 0.0f);
        CHECK(reply.bounds.max == math::vec2(800.0f, 600.0f));
        CHECK(reply.bounds.min.y > 0.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("screen - no frame: the global window border draws no line2 around the work area") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        // The style the unmigrated panels keep has a 1 px window border.
        ImGui::GetStyle().WindowBorderSize = 1.0f;
        const std::function<void()> body = [] {
            {
                const viewport_bar top("##top_bar", bar_edge::TOP, 27.0f);
            }
            // The test frame pushes a border of 0 around its body: the editor's style, with its border, around the
            // screen.
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
            {
                const screen shown("Start###kit_test_borderless", {.columnWidth = 400.0f});
                label({.text = "Open a project"});
            }
            ImGui::PopStyleVar();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const ImGuiWindow *window = ImGui::FindWindowByName("Start###kit_test_borderless");
        REQUIRE(window != nullptr);
        CHECK(window->WindowBorderSize == 0.0f);
        // ImGui draws a window's border in Border, line2: none at the screen's edges, the rule under the bar above
        // included.
        const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
        usize edges = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            edges += vertex.col == border ? 1 : 0;
        }
        CHECK(edges == 0);
        // The style outside the screen keeps its border.
        CHECK(ImGui::GetStyle().WindowBorderSize == 1.0f);
    }

    TEST_CASE("containers - no canary or stock item in the inspector, overlays, pictures, every built-in theme, 100 "
      "and 150 % [kit_conformance]") {
        kit_test::kit_test_frame frame(math::vec2(1600.0f, 900.0f));
        frame.kit().set_canary_enabled(true);
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        property_reveal reveal;
        std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
        const std::function<void()> body = [&] {
            const stock_canary_scope canary;
            ImGui::BeginChild("inspector", ImVec2(INSPECTOR, 600.0f));
            {
                property_grid grid("inspector", {.reveal = &reveal});
                transform_section(grid, position, true);
                property_section_props props = {.title = "Sprite", .icon = "component.sprite", .tag = "Game"};
                props.checked = true;
                props.marks = {.changedByPlay = true, .pinnable = true, .pin = pin_state::COVERED};
                property_section sprite(grid, "sprite", props);
                if (sprite.open()) {
                    sprite.note("(no editable data)");
                    const property_group group(sprite, "/a", {
                      .label = "a", .detail = "2", .marks = {.pinnable = true, .pin = pin_state::PARTIAL},
                      .defaultOpen = true,
                    });
                    if (group.open()) {
                        property_row row(sprite, "/a/b", {.label = "b", .marks = {.pinnable = true}});
                        row.note("changed by play");
                    }
                }
            }
            ImGui::EndChild();
            const rect area{math::vec2(400.0f, 0.0f), math::vec2(1400.0f, 600.0f)};
            (void) picture("scene", {.input = picture_input::SURFACE, .playBorder = true}, area);
            {
                overlay_card stats("stats", {.anchor = {area}});
                stats.span({.text = "frame 1284"});
            }
            {
                const overlay_anchor corner = {area, overlay_corner::BOTTOM_RIGHT};
                banner play("play", {.emphasis = tone::PLAY, .anchor = corner});
                play.span({.text = "4 persisted", .icon = "persist.pin", .colour = colour_token::PERSIST});
            }
        };
        for (const f32 scale : {1.0f, 1.5f}) {
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                CAPTURE(name);
                CAPTURE(scale);
                frame.kit().apply_theme(kit_test::builtin(name), scale);
                (void) frame.frame(body);
                reveal.request("transform", "position");
                probe.reset();
                (void) frame.frame(body);
                CHECK(frame.last_canary().vertices == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
            }
        }
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_section - the header and a group row are ghosts: hovered and focused step, held, disabled") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        item_state_flags look = item_state_flags::NONE;
        bool disabled = false;
        const std::function<void()> body = [&] {
            const disabled_scope off(disabled);
            const state_preview_scope preview(look);
            property_grid grid("inspector");
            property_section section(grid, "script", {.title = "Script"});
            if (section.open()) {
                const property_group group(section, "/fields", {.label = "fields", .defaultOpen = true});
            }
        };
        // At rest: head and a clear row, strong and muted.
        (void) frame.frame(body);
        CHECK(recorded(frame, "script").fill == colour_token::HEAD);
        CHECK(recorded(frame, "script").text == colour_token::STRONG);
        CHECK(recorded(frame, "/fields").fill == colour_token::CLEAR);
        CHECK(recorded(frame, "/fields").text == colour_token::MUTED);
        // Hovered or focused: the ghost's hovered fill; held: its held fill (the one state rule).
        for (const item_state_flags state : {item_state_flags::HOVERED, item_state_flags::FOCUSED}) {
            look = state;
            (void) frame.frame(body);
            CHECK(recorded(frame, "script").fill == colour_token::GHOST_HOVERED);
            CHECK(recorded(frame, "/fields").fill == colour_token::GHOST_HOVERED);
        }
        look = item_state_flags::HOVERED | item_state_flags::HELD;
        (void) frame.frame(body);
        CHECK(recorded(frame, "script").fill == colour_token::GHOST_HELD);
        CHECK(recorded(frame, "/fields").fill == colour_token::GHOST_HELD);
        // Disabled: no step, the content dimmed.
        look = item_state_flags::NONE;
        disabled = true;
        (void) frame.frame(body);
        CHECK(recorded(frame, "script").fill == colour_token::HEAD);
        CHECK(recorded(frame, "script").text == colour_token::DISABLED_TEXT);
        CHECK(recorded(frame, "/fields").fill == colour_token::CLEAR);
        CHECK(recorded(frame, "/fields").text == colour_token::DISABLED_TEXT);
        // A disabled header never toggles, by the pointer or an activation.
        ImGui::ActivateItemByID(recorded(frame, "script").id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(keyed(frame, "/fields") == 1);
        click(frame, recorded(frame, "script").bounds.centre(), body);
        (void) frame.frame(body);
        CHECK(keyed(frame, "/fields") == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_group - an activation toggles it, Left closes and Right opens it, kept per id") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        bool open = false;
        bool focus = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "script", {.title = "Script"});
            if (!section.open()) {
                return;
            }
            const property_group group(section, "/fields", {.label = "fields", .defaultOpen = true});
            open = group.open();
            if (focus) {
                ImGuiWindow *window = ImGui::GetCurrentWindowRead();
                // The group's own id: its key in the section's scope (the group scopes what follows under it).
                const record_item *row = frame.kit().record().find("/fields");
                REQUIRE(row != nullptr);
                ImGui::SetFocusID(row->id, window);
                ImGui::FocusWindow(window);
                ImGui::GetCurrentContext()->NavCursorVisible = true;
                focus = false;
            }
        };
        (void) frame.frame(body);
        CHECK(open);
        ImGui::ActivateItemByID(recorded(frame, "/fields").id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK_FALSE(open);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        focus = true;
        (void) frame.frame(body);
        (void) frame.frame(body);
        press_key(frame, ImGuiKey_RightArrow, body);
        CHECK(open);
        press_key(frame, ImGuiKey_LeftArrow, body);
        CHECK_FALSE(open);
        CHECK(ImGui::GetCurrentContext()->NavId == recorded(frame, "/fields").id);
    }

    TEST_CASE("overlays and pictures - steady frames of the cards, banners and a picture allocate nothing") {
        kit_test::kit_test_frame frame(math::vec2(1000.0f, 600.0f));
        const rect area{math::vec2(100.0f, 50.0f), math::vec2(900.0f, 550.0f)};
        const std::function<void()> body = [&] {
            (void) picture("scene", {.texture = 0x1234u, .input = picture_input::SURFACE, .playBorder = true}, area);
            {
                overlay_card stats("stats", {.anchor = {area}});
                stats.span({.text = "frame 1284 sim 21.40 s"});
                stats.span({.text = "entities 67", .lineBreak = true});
            }
            {
                const overlay_anchor corner = {area, overlay_corner::BOTTOM_RIGHT, {12.0f, 10.0f}};
                banner play("play", {.emphasis = tone::PLAY, .anchor = corner});
                play.span({.text = "Play mode", .role = type_role::CAPTION});
                play.span({.text = "4 persisted", .icon = "persist.pin", .colour = colour_token::PERSIST});
            }
            banner prefab("prefab");
            prefab.span({.text = "Prefab", .role = type_role::BODY});
            prefab.span({.text = "2 overrides", .trailing = true});
        };
        for (i32 warm = 0; warm < 3; ++warm) {
            (void) frame.frame(body);
        }
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
    }

    TEST_CASE("regression - phase3a props-3 a card and a banner over a surface leave the pointer to the picture") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        picture_reply reply = {};
        const rect area{math::vec2(0.0f, 0.0f), math::vec2(640.0f, 300.0f)};
        const std::function<void()> body = [&] {
            reply = picture("scene", {.input = picture_input::SURFACE}, area);
            {
                overlay_card stats("stats", {.anchor = {.area = area}});
                stats.span({.text = "60 fps  1.2 ms"});
            }
            banner play("play", {.emphasis = tone::PLAY, .anchor = overlay_anchor{area, overlay_corner::BOTTOM_RIGHT}});
            play.span({.text = "Playing", .colour = colour_token::PLAY_TEXT});
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        for (const std::string_view key : {std::string_view("stats"), std::string_view("play")}) {
            CAPTURE(key);
            const math::vec2 on = recorded(frame, key).bounds.centre();
            frame.set_mouse(on, false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(reply.hovered);
            CHECK_FALSE(recorded(frame, key).has(item_state_flags::HOVERED));
            frame.set_mouse(on, true);
            (void) frame.frame(body);
            CHECK(reply.held);
            frame.set_mouse(on, false);
            (void) frame.frame(body);
            CHECK(reply.pressed);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - #442 a picture's surface drawn first in the frame of a press takes it when told to") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const rect area{math::vec2(0.0f), math::vec2(640.0f, 300.0f)};
        picture_reply reply = {};
        bool takes = false;
        const auto draw = [&](bool shown) {
            reply = {};
            (void) frame.frame([&] {
                if (shown) {
                    reply = picture("scene", {.input = picture_input::SURFACE, .takesPress = takes}, area);
                }
            });
        };
        SUBCASE("told to") {
            takes = true;
        }
        SUBCASE("not told: another item may still overlap it") {}
        frame.set_mouse(area.centre(), false);
        draw(false);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw(true);
        CHECK(reply.hovered == takes);
        CHECK(reply.held == takes);
        // Held from the press on, by the ordinary surface too, and past the picture's edge.
        takes = false;
        const bool held = reply.held;
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        draw(true);
        CHECK(reply.held == held);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw(true);
        CHECK_FALSE(reply.held);
    }

    TEST_CASE("regression - phase3a props-4 a card's and a banner's key are copied: a temporary key keys them") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect area{math::vec2(0.0f, 0.0f), math::vec2(640.0f, 300.0f)};
        // Longer than any short-string buffer, so the temporary's text lives on the heap and is freed at once.
        const std::string stem = "scene-view-overlay-with-a-long-name-";
        (void) frame.frame([&] {
            overlay_card stats(stem + "stats", {.anchor = {.area = area}});
            stats.span({.text = "60 fps"});
            banner play(stem + "play", {.emphasis = tone::PLAY, .anchor = overlay_anchor{area}});
            play.span({.text = "Playing"});
        });
        CHECK(frame.kit().record().find(stem + "stats") != nullptr);
        CHECK(frame.kit().record().find(stem + "play") != nullptr);
        // A key longer than MAX_OVERLAY_KEY asserts and is cut there.
        const std::string longKey(MAX_OVERLAY_KEY + 10, 'k');
        conjure::testing::expect_assert asserts = {};
        (void) frame.frame([&] {
            overlay_card card(longKey, {.anchor = {.area = area}});
            card.span({.text = "x"});
        });
        CHECK(asserts.count() >= 1);
        CHECK(frame.kit().record().find(std::string_view(longKey).substr(0, MAX_OVERLAY_KEY)) != nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-6 rows keyed enabled and pin never share the header's or a group's ids") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const std::function<void()> body = [] {
            property_grid grid("inspector");
            property_section_props props = {.title = "Mine script"};
            props.checked = true;
            props.checkLabel = "Enabled";
            props.marks = {.pinnable = true, .pin = pin_state::OFF};
            property_section section(grid, "script", props);
            if (!section.open()) {
                return;
            }
            // A script with fields named "enabled" and "pin", keyed by member name as the header's example keys rows.
            // editor UX round 2, item 14: a row's pin shows only while pinned, so the rows are pinned to keep their
            // pins' ids in the check.
            constexpr row_marks PINNED = {.pinnable = true, .pin = pin_state::PINNED};
            bool enabled = true;
            {
                const property_row row(section, "enabled", {.label = "Enabled", .marks = PINNED});
                (void) checkbox("value", {.checked = enabled, .marks = row.field_marks()});
            }
            {
                const property_row row(section, "pin", {.label = "Pin"});
                std::string text = "keep";
                (void) text_field("value", text);
            }
            property_group_props material = {.label = "Material", .marks = PINNED};
            material.defaultOpen = true;
            const property_group group(section, "material", material);
            if (group.open()) {
                const property_row row(section, "pin", {.label = "Pin", .marks = PINNED});
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        // Every item with an id has its own.
        std::set<u32> ids = {};
        usize withId = 0;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.id == 0) {
                continue;
            }
            ids.insert(item.id);
            ++withId;
        }
        // editor UX round 2, item 14: the header's pin and the three pinned rows' status pins are among them.
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 4);
        CHECK(withId > 11);
        CHECK(ids.size() == withId);
        // The header's checkbox is named by its label in the record.
        const record_item *check = first_of(frame, widget_kind::CHECKBOX);
        REQUIRE(check != nullptr);
        CHECK(frame.kit().record().text_of(*check) == "Enabled");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-8 a row's hint shows over its values and label, never over its pin") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::string_view HINT = "Metres per second";
        constexpr std::string_view GROUP_HINT = "The sprite's material";
        f64 speed = 4.0;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            if (!section.open()) {
                return;
            }
            {
                // editor UX round 2, item 14: a pinned row, so its status column shows the pin (an OFF pin shows none).
                const property_row row(section, "speed", {
                  .label = "Speed", .hint = HINT, .marks = {.pinnable = true, .pin = pin_state::PINNED},
                  .pinLabel = "Pin this value",
                });
                (void) number_field("value", speed);
            }
            const property_group_props material = {.label = "Material", .detail = "2 fields", .hint = GROUP_HINT};
            const property_group group(section, "material", material);
        };
        const auto shown = [&](std::string_view text) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text) {
                    return true;
                }
            }
            return false;
        };
        const auto rest_on = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            for (i32 index = 0; index < 40; ++index) {
                (void) frame.frame(body);
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const record_item value = *first_of(frame, widget_kind::NUMBER_FIELD);
        const record_item row = recorded(frame, "speed");
        const record_item pin = *first_of(frame, widget_kind::PIN_TOGGLE);
        // Over the value, which has the hover: the hint.
        rest_on(value.bounds.centre());
        CHECK(shown(HINT));
        // Over the label.
        rest_on(math::vec2(40.0f, row.bounds.centre().y));
        CHECK(shown(HINT));
        // Over the pin: its own name, not the hint as well.
        rest_on(pin.bounds.centre());
        CHECK(shown("Pin this value"));
        CHECK_FALSE(shown(HINT));
        // A group's hint over its detail.
        rest_on(math::vec2(150.0f, recorded(frame, "material").bounds.centre().y));
        CHECK(shown(GROUP_HINT));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - a cut number shows itself on hover, one that fits leaves the row's hint") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::string_view HINT = "Metres per second";
        f64 speed = 4.0;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover", .defaultOpen = true});
            const property_row row(section, "speed", {.label = "Speed", .hint = HINT});
            const rect values = row.line(0);
            const rect narrow = rect::at(values.min, math::vec2(60.0f, values.height()));
            (void) number_field("value", speed, {}, narrow);
        };
        const auto shown = [&](std::string_view text) {
            const frame_record &record = frame.kit().record();
            return std::ranges::any_of(record.items(), [&](const record_item &item) {
                return item.kind == widget_kind::LABEL && record.text_of(item) == text;
            });
        };
        const auto rest_on = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            for (i32 index = 0; index < 40; ++index) {
                (void) frame.frame(body);
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const math::vec2 value = first_of(frame, widget_kind::NUMBER_FIELD)->bounds.centre();
        rest_on(value);
        CHECK(shown(HINT));
        speed = -4.76837158203125e-07;
        rest_on(value + math::vec2(1.0f, 0.0f));
        CHECK(shown("-4.76837158203125e-07"));
        CHECK_FALSE(shown(HINT));
        // Its help is still over the label.
        rest_on(math::vec2(40.0f, value.y));
        CHECK(shown(HINT));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-11 a surface picture is never a target of keyboard navigation") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const rect before = rect::at(math::vec2(100.0f, 10.0f), math::vec2(120.0f, 26.0f));
        const rect area{math::vec2(100.0f, 50.0f), math::vec2(500.0f, 350.0f)};
        const rect after = rect::at(math::vec2(100.0f, 360.0f), math::vec2(120.0f, 26.0f));
        const std::function<void()> body = [&] {
            (void) button("before", {.label = "Before"}, before);
            (void) picture("scene", {.input = picture_input::SURFACE}, area);
            (void) button("after", {.label = "After"}, after);
        };
        (void) frame.frame(body);
        click(frame, before.centre(), body);
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        (void) frame.frame(body);
        const u32 pictureId = recorded(frame, "scene").id;
        REQUIRE(pictureId != 0);
        REQUIRE(ImGui::GetCurrentContext()->NavId == recorded(frame, "before").id);
        // Down from Before skips the picture below it and lands on After; Up goes back to Before.
        press_key(frame, ImGuiKey_DownArrow, body);
        (void) frame.frame(body);
        CHECK(ImGui::GetCurrentContext()->NavId != pictureId);
        CHECK(ImGui::GetCurrentContext()->NavId == recorded(frame, "after").id);
        press_key(frame, ImGuiKey_UpArrow, body);
        (void) frame.frame(body);
        CHECK(ImGui::GetCurrentContext()->NavId != pictureId);
        CHECK(ImGui::GetCurrentContext()->NavId == recorded(frame, "before").id);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-12 without the pin column a section header shows no pin either") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool pinColumn = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.pinColumn = pinColumn});
            property_section section(grid, "transform", {.title = "Transform", .marks = {.pinnable = true}});
        };
        (void) frame.frame(body);
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 0);
        pinColumn = true;
        (void) frame.frame(body);
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 1);
        frame.kit().set_metrics(nullptr);
    }

    /*-----------------------------------------------------------------------*/
    // Phase 3b: a flush panel, a section's open state ahead, a pin's default name

    TEST_CASE("panel_shell - set_flush begins the window without padding, so the content spans it edge to edge") {
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        const auto draw = [&](panel_chrome &chrome, bool flush) {
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(340.0f, 400.0f), ImGuiCond_Always);
                // The padding of the global style, as the panels not migrated draw with (the test window has none).
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
                {
                    panel_shell shell(chrome);
                    shell.set_flush(flush);
                    REQUIRE(shell.begin());
                    if (shell.begin_content()) {
                        label({.text = "Cell", .role = type_role::BODY});
                    }
                }
                ImGui::PopStyleVar();
            });
        };
        const auto content_of = [](const char *name) {
            const ImGuiWindow *window = ImGui::FindWindowByName(name);
            REQUIRE(window != nullptr);
            for (const ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                if (candidate->ParentWindow == window && (candidate->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                    return std::make_pair(window, candidate);
                }
            }
            FAIL("no content child");
            return std::make_pair(window, window);
        };
        panel_chrome flushed("Inspector", "inspector");
        panel_chrome padded("History", "history");
        for (int round = 0; round < 2; ++round) {
            draw(flushed, true);
            draw(padded, false);
        }
        const auto [flushWindow, flushContent] = content_of("###inspector");
        CHECK(flushWindow->WindowPadding.x == doctest::Approx(0.0f));
        CHECK(flushContent->Pos.x == doctest::Approx(flushWindow->InnerRect.Min.x));
        CHECK(flushContent->Size.x == doctest::Approx(flushWindow->InnerRect.GetWidth()));
        // Another panel keeps the padding its stock widgets are laid out with, and so does what the flush one opens.
        const auto [paddedWindow, paddedContent] = content_of("###history");
        CHECK(paddedWindow->WindowPadding.x == doctest::Approx(8.0f));
        CHECK(paddedContent->Pos.x == doctest::Approx(paddedWindow->InnerRect.Min.x + 8.0f));
        // Set after begin, it asserts and changes nothing.
        for (int round = 0; round < 2; ++round) {
            (void) frame.frame([&] {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
                {
                    panel_shell shell(padded);
                    REQUIRE(shell.begin());
                    CONJURE_CHECK_ASSERTS(shell.set_flush(true));
                }
                ImGui::PopStyleVar();
            });
        }
        CHECK(content_of("###history").first->WindowPadding.x == doctest::Approx(8.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("panel_shell - set_window opens a centred window that never docks, with a header and a close button") {
        kit_test::kit_test_frame frame(math::vec2(1200.0f, 800.0f));
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        panel_chrome chrome("Preferences", "preferences");
        bool closed = false;
        rect side = {};
        rect page = {};
        std::string typed = "text";
        const std::function<void()> body = [&] {
            panel_shell shell(chrome);
            shell.set_window(math::vec2(900.0f, 560.0f));
            REQUIRE(shell.begin());
            closed = shell.close_requested();
            REQUIRE(shell.begin_side(200.0f, math::vec2(6.0f, 8.0f)));
            side = rect::at(layout_cursor(), available_size());
            (void) nav_row("graphics", {.label = "Graphics", .selected = true});
            shell.end_side();
            REQUIRE(shell.begin_content());
            page = rect::at(layout_cursor(), available_size());
            (void) text_field("name", typed);
        };
        for (int count = 0; count < 3; ++count) {
            (void) frame.frame(body);
        }
        const ImGuiWindow *window = ImGui::FindWindowByName("###preferences");
        REQUIRE(window != nullptr);
        CHECK(window->Size.x == 900.0f);
        CHECK(window->Size.y == 560.0f);
        CHECK(window->Pos.x == 150.0f);
        CHECK(window->Pos.y == 120.0f);
        constexpr ImGuiWindowFlags OWN = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
          ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
        CHECK((window->Flags & OWN) == OWN);
        CHECK((window->Flags & ImGuiWindowFlags_NoResize) == 0);
        CHECK((window->Flags & ImGuiWindowFlags_NoMove) == 0);
        const record_item &header = recorded(frame, WINDOW_HEADER_KEY);
        CHECK(header.bounds.height() == 28.0f);
        CHECK(frame.kit().record().text_of(header) == "Preferences");
        // The column, 200 wide with its padding, then the page with its own.
        CHECK(side.min == math::vec2(156.0f, 120.0f + 29.0f + 8.0f));
        CHECK(side.width() == 188.0f);
        CHECK(page.min == math::vec2(150.0f + 200.0f + 22.0f, 120.0f + 29.0f + 18.0f));
        CHECK(page.max.x == 150.0f + 900.0f - 22.0f);
        CHECK_FALSE(closed);

        // The close button asks once.
        const math::vec2 closeAt = recorded(frame, WINDOW_CLOSE_KEY).bounds.centre();
        frame.set_mouse(closeAt, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        frame.set_mouse(closeAt, true);
        (void) frame.frame(body);
        frame.set_mouse(closeAt, false);
        (void) frame.frame(body);
        CHECK(closed);
        (void) frame.frame(body);
        CHECK_FALSE(closed);

        // Escape in a field ends the typing; the next one closes the window.
        click(frame, recorded(frame, "##name").bounds.centre(), body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetIO().WantTextInput);
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame.frame(body);
        CHECK_FALSE(closed);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK_FALSE(closed);
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame.frame(body);
        CHECK(closed);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame.frame(body);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - a height of its own is the values' room, with the label beside its middle") {
        kit_test::kit_test_frame frame(math::vec2(700.0f, 600.0f));
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        rect bounds = {};
        rect values = {};
        rect label = {};
        rect next = {};
        f32 told = 0.0f;
        const std::function<void()> body = [&] {
            property_grid grid("page", {.width = 656.0f, .page = true});
            property_section section(grid, "scene", {.title = "Scene View"});
            told = section.values_width();
            {
                const property_row row(section, "cards", {.label = "Box selection", .height = 116.0f});
                bounds = row.bounds();
                values = row.values();
                label = row.slots().label;
            }
            const property_row row(section, "exposure", {.label = "Match game exposure"});
            next = row.bounds();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(bounds.height() == 116.0f);
        CHECK(values.min.y == bounds.min.y);
        CHECK(values.max.y == bounds.max.y);
        // Known before the row, so that what wraps to it can say how tall the row is.
        CHECK(told == values.width());
        CHECK(told == 442.0f);
        CHECK(label.height() == 26.0f);
        CHECK(label.centre().y == bounds.centre().y);
        CHECK(next.min.y == bounds.max.y + 9.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_grid - a page has its title, 26 px rows 9 apart after a 200 px label, and subheadings") {
        kit_test::kit_test_frame frame(math::vec2(700.0f, 600.0f));
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        rect value = {};
        bool open = true;
        const std::function<void()> body = [&] {
            property_grid grid("page", {.width = 656.0f, .page = true});
            {
                property_section section(grid, "graphics", {.title = "Graphics", .defaultOpen = false});
                open = section.open();
                {
                    const property_row row(section, "backend", {.label = "Backend"});
                    value = row.line(0);
                }
                {
                    const property_row row(section, "validation", {.label = "GPU validation"});
                }
                section.subheading("Advanced");
                {
                    const property_row row(section, "memory", {.label = "Text memory"});
                }
                const property_group group(section, "shadows", {.label = "Shadows", .defaultOpen = true});
                const property_row row(section, "bias", {.label = "Bias"});
            }
            const property_section second(grid, "more", {.title = "More"});
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        // Always open: nothing folds a page.
        CHECK(open);
        const record_item &title = recorded(frame, "graphics");
        CHECK(title.kind == widget_kind::SECTION);
        CHECK(title.role == type_role::PAGE_TITLE);
        CHECK(title.fill == colour_token::CLEAR);
        CHECK(title.bounds == rect{math::vec2(0.0f, 0.0f), math::vec2(656.0f, 20.0f)});
        CHECK(frame.kit().record().text_of(title) == "Graphics");
        const record_item &backend = recorded(frame, "backend");
        CHECK(backend.kind == widget_kind::PROPERTY_ROW);
        CHECK(backend.bounds == rect{math::vec2(0.0f, 34.0f), math::vec2(656.0f, 60.0f)});
        CHECK(value == rect{math::vec2(214.0f, 34.0f), math::vec2(656.0f, 60.0f)});
        CHECK(recorded(frame, "validation").bounds.min.y == 69.0f);
        // The subheading: 14 px, its 1 px line, 8 px, 16 px of text, then 14 px to the next row.
        CHECK(recorded(frame, "memory").bounds.min.y == 95.0f + 14.0f + 1.0f + 8.0f + 16.0f + 14.0f);
        // A group's rows line up with its title's label column.
        CHECK(recorded(frame, "shadows").role == type_role::HEADING);
        CHECK(recorded(frame, "bias").bounds.min.x == 0.0f);
        // A later section is a subheading of the page.
        CHECK(recorded(frame, "more").role == type_role::HEADING);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("panel_shell - set_scrollable(false) begins the window without a scrollbar or wheel scrolling") {
        // The Scene view's picture fills its panel and zooms with the wheel: its window must never scroll, whatever
        // lies past its edge. Every other panel keeps both.
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        const auto draw = [&](panel_chrome &chrome, bool scrollable, f32 wheel) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, wheel);
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f), ImGuiCond_Always);
                panel_shell shell(chrome);
                shell.set_flush(true);
                shell.set_scrollable(scrollable);
                REQUIRE(shell.begin());
                // Content twice the window's height, as an overlay past the picture's edge would make.
                ImGui::Dummy(ImVec2(100.0f, 400.0f));
            });
        };
        panel_chrome fixed("Scene", "scene");
        panel_chrome scrolling("History", "history");
        for (int round = 0; round < 2; ++round) {
            frame.set_mouse(math::vec2(100.0f, 100.0f), false);
            draw(fixed, false, 0.0f);
            frame.set_mouse(math::vec2(100.0f, 100.0f), false);
            draw(scrolling, true, 0.0f);
        }
        const ImGuiWindow *fixedWindow = ImGui::FindWindowByName("###scene");
        const ImGuiWindow *scrollingWindow = ImGui::FindWindowByName("###history");
        REQUIRE(fixedWindow != nullptr);
        REQUIRE(scrollingWindow != nullptr);
        CHECK((fixedWindow->Flags & ImGuiWindowFlags_NoScrollbar) != 0);
        CHECK((fixedWindow->Flags & ImGuiWindowFlags_NoScrollWithMouse) != 0);
        CHECK_FALSE(fixedWindow->ScrollbarY);
        CHECK((scrollingWindow->Flags & (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) == 0);
        CHECK(scrollingWindow->ScrollbarY);
        // The wheel over each: the fixed one stays where it was, the other scrolls.
        for (int round = 0; round < 3; ++round) {
            frame.set_mouse(math::vec2(100.0f, 100.0f), false);
            draw(fixed, false, round == 0 ? -1.0f : 0.0f);
        }
        CHECK(fixedWindow->Scroll.y == 0.0f);
        for (int round = 0; round < 3; ++round) {
            frame.set_mouse(math::vec2(100.0f, 100.0f), false);
            draw(scrolling, true, round == 0 ? -1.0f : 0.0f);
        }
        CHECK(scrollingWindow->Scroll.y > 0.0f);
        // Set after begin, it asserts and changes nothing.
        (void) frame.frame([&] {
            panel_shell shell(scrolling);
            REQUIRE(shell.begin());
            CONJURE_CHECK_ASSERTS(shell.set_scrollable(false));
        });
        CHECK((scrollingWindow->Flags & ImGuiWindowFlags_NoScrollWithMouse) == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_grid - section_open tells a section's open state ahead of it, a pending reveal included") {
        kit_test::kit_test_frame frame{};
        property_reveal reveal;
        bool openAhead = false;
        bool closedAhead = true;
        bool revealedAhead = false;
        bool collapsedOpen = true;
        const auto draw = [&]() {
            (void) frame.frame([&] {
                property_grid grid("inspector", {.reveal = &reveal});
                openAhead = grid.section_open("transform");
                closedAhead = grid.section_open("sprite", false);
                revealedAhead = grid.section_open("camera");
                {
                    const property_section transform(grid, "transform", {.title = "Transform"});
                }
                {
                    const property_section sprite(grid, "sprite", {.title = "Sprite", .defaultOpen = false});
                }
                {
                    const property_section camera(grid, "camera", {.title = "Camera"});
                    collapsedOpen = camera.open();
                }
                CHECK(grid.section_open("") == false);
            });
        };
        draw();
        CHECK(openAhead);
        CHECK_FALSE(closedAhead);
        CHECK(revealedAhead);
        // Collapsed by its header: closed ahead from the next frame on.
        ImGui::ActivateItemByID(recorded(frame, "camera").id);
        draw();
        draw();
        CHECK_FALSE(collapsedOpen);
        CHECK_FALSE(revealedAhead);
        // A reveal of it opens it: section_open says so before the section is drawn.
        reveal.request("camera");
        draw();
        CHECK(revealedAhead);
        CHECK(collapsedOpen);
    }

    TEST_CASE("property_row - a pin without a label is named after its row, its group or its section") {
        kit_test::kit_test_frame frame{};
        // editor UX round 2, item 14: the rows and the group pinned, so their status columns show their pins (an OFF
        // pin shows none: Alt + click pins); the section's header shows its OFF pin as before.
        constexpr row_marks PINNED = {.pinnable = true, .pin = pin_state::PINNED};
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform", .marks = {.pinnable = true}});
            {
                const property_row unnamed(section, "/position", {.label = "Position", .marks = PINNED});
            }
            {
                const property_row named(section, "/scale", {
                  .label = "Scale",
                  .marks = PINNED,
                  .pinLabel = "Keep the scale",
                });
            }
            {
                const property_group group(section, "/material", {.label = "Material", .marks = PINNED});
            }
            {
                // A long label is cut at MAX_DEFAULT_PIN_NAME (127) bytes, "Persist " and 119 of the label's.
                const std::string longLabel = std::string(200, 'a') + "\xC3\xA9";
                const property_row longRow(section, "/long", {.label = longLabel, .marks = PINNED});
            }
            {
                // Never inside a character: a two-byte one whose lead byte is the 127th goes whole...
                const std::string label = std::string(118, 'a') + "\xC3\xA9" + std::string(20, 'b');
                const property_row cutTwo(section, "/cut_two", {.label = label, .marks = PINNED});
            }
            {
                // ... a three-byte one that starts two bytes before the cut, or one before it, too...
                const std::string early = std::string(117, 'a') + "\xE2\x82\xAC" + std::string(20, 'b');
                const property_row cutThree(section, "/cut_three", {.label = early, .marks = PINNED});
            }
            {
                const std::string late = std::string(118, 'a') + "\xE2\x82\xAC" + std::string(20, 'b');
                const property_row cutLate(section, "/cut_late", {.label = late, .marks = PINNED});
            }
            {
                // ... while one that ends at the 127th byte is kept.
                const std::string fits = std::string(117, 'a') + "\xC3\xA9" + std::string(20, 'b');
                const property_row kept(section, "/kept", {.label = fits, .marks = PINNED});
            }
            {
                const property_row blank(section, "/blank", {.marks = PINNED});
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        std::vector<std::string> names = {};
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::PIN_TOGGLE) {
                names.emplace_back(frame.kit().record().text_of(item));
            }
        }
        REQUIRE(names.size() == 10);
        CHECK(names[0] == "Persist Transform");
        CHECK(names[1] == "Persist Position");
        CHECK(names[2] == "Keep the scale");
        CHECK(names[3] == "Persist Material");
        CHECK(names[4] == "Persist " + std::string(119, 'a'));
        CHECK(names[5] == "Persist " + std::string(118, 'a'));
        CHECK(names[6] == "Persist " + std::string(117, 'a'));
        CHECK(names[7] == "Persist " + std::string(118, 'a'));
        CHECK(names[8] == "Persist " + std::string(117, 'a') + "\xC3\xA9");
        for (const std::string &name : names) {
            CAPTURE(name);
            CHECK(name.size() <= 127);
            CHECK(core::str::is_valid_utf8(name));
        }
        CHECK(names[9] == "Persist");
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4a: a header repeats its rows' marks only while they are hidden, every ink reads on a reveal's band, the
// prefab banner's height

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_section - open, its header shows no change dot and a PARTIAL pin plain, collapsed both") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        pin_state pin = pin_state::PARTIAL;
        // editor UX round 2, item 14: a row's pin takes its status column in place of its dot, so the row that shows
        // its own dot is one with nothing pinned (was: changed, pinned, showing both).
        pin_state rowPin = pin_state::OFF;
        bool pinPressed = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section_props props = {.title = "Transform", .icon = "component.transform"};
            props.marks.changedByPlay = true;
            props.marks.pinnable = true;
            props.marks.pin = pin;
            props.pinLabel = "Persist Transform";
            property_section section(grid, "transform", props);
            pinPressed = pinPressed || section.pin_pressed();
            if (section.open()) {
                const property_row row(section, "position", {
                  .label = "Position", .marks = {.changedByPlay = true, .pinnable = true, .pin = rowPin},
                });
            }
        };
        const auto header_dots = [&frame](const record_item &header) {
            usize count = 0;
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::DOT && item.bounds.min.y < header.bounds.max.y) {
                    ++count;
                }
            }
            return count;
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        // Open: the row inside shows its own dot; the header neither repeats the dot nor lights its pin.
        const record_item *header = &recorded(frame, "transform");
        CHECK(header_dots(*header) == 0);
        CHECK(frame.kit().record().count(widget_kind::DOT) == 1);
        // editor UX round 2, item 14: a pinned row's pin hides its dot, and a dot not drawn is not counted: the open
        // header shows the change itself (the dot is counted only where it is drawn).
        rowPin = pin_state::PINNED;
        (void) frame.frame(body);
        CHECK(header_dots(recorded(frame, "transform")) == 1);
        CHECK(frame.kit().record().count(widget_kind::DOT) == 1);
        rowPin = pin_state::OFF;
        (void) frame.frame(body);
        header = &recorded(frame, "transform");
        CHECK(header_dots(*header) == 0);
        const record_item *headerPin = first_of(frame, widget_kind::PIN_TOGGLE);
        REQUIRE(headerPin != nullptr);
        CHECK(headerPin->bounds.max.y <= header->bounds.max.y);
        CHECK(headerPin->text == colour_token::FAINT);
        CHECK(headerPin->fill == colour_token::CLEAR);
        // Its press still pins the whole component.
        click(frame, headerPin->bounds.centre(), body);
        CHECK(pinPressed);
        // Collapsed: the dot shows, GAP_HEADER inside the pin, and the PARTIAL pin its persist outline.
        click(frame, math::vec2(120.0f, header->bounds.centre().y), body);
        (void) frame.frame(body);
        header = &recorded(frame, "transform");
        const record_item *dot = first_of(frame, widget_kind::DOT);
        REQUIRE(dot != nullptr);
        CHECK(dot->bounds.max.y <= header->bounds.max.y);
        CHECK(dot->bounds.max.x == 310.0f - 8.0f);
        const record_item *collapsedPin = first_of(frame, widget_kind::PIN_TOGGLE);
        REQUIRE(collapsedPin != nullptr);
        CHECK(collapsedPin->text == colour_token::PERSIST);
        // PINNED and COVERED show as they are, open or not.
        click(frame, math::vec2(120.0f, header->bounds.centre().y), body);
        pin = pin_state::PINNED;
        (void) frame.frame(body);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->fill == colour_token::PERSIST_SOFT);
        pin = pin_state::COVERED;
        (void) frame.frame(body);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->text == colour_token::PERSIST);
        CHECK(first_of(frame, widget_kind::PIN_TOGGLE)->fill == colour_token::PERSIST_SOFT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase4a widgets-4 an open section whose rows show no change keeps its header's dot") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        // What the section holds this frame: no row, a row unchanged, a row that shows the change, a closed group.
        enum class held : u8 {
            NOTHING,
            NOTE,
            UNCHANGED_ROW,
            CHANGED_ROW,
            CHANGED_GROUP
        };
        held inside = held::NOTHING;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section_props props = {.title = "Audio source", .changeLabel = "Changed by play"};
            props.marks.changedByPlay = true;
            property_section section(grid, "audio", props);
            if (!section.open()) {
                return;
            }
            if (inside == held::NOTE) {
                section.note("No editable data.");
            } else if (inside == held::UNCHANGED_ROW) {
                const property_row row(section, "volume", {.label = "Volume"});
            } else if (inside == held::CHANGED_ROW) {
                const property_row row(section, "volume", {.label = "Volume", .marks = {.changedByPlay = true}});
            } else if (inside == held::CHANGED_GROUP) {
                const property_group group(section, "/curve", {
                  .label = "curve", .marks = {.changedByPlay = true}, .defaultOpen = false,
                });
            }
        };
        // The dots drawn in the header's band, and the header.
        const auto header_dots = [&] {
            const record_item &header = recorded(frame, "audio");
            usize dots = 0;
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::DOT && item.bounds.min.y >= header.bounds.min.y &&
                  item.bounds.max.y <= header.bounds.max.y) {
                    ++dots;
                }
            }
            return dots;
        };
        // Open with no rows, a note or an unchanged row: the header shows the change, where a collapsed one would.
        for (const held contents : {held::NOTHING, held::NOTE, held::UNCHANGED_ROW}) {
            CAPTURE(static_cast<int>(contents));
            inside = contents;
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(header_dots() == 1);
        }
        const record_item *dot = first_of(frame, widget_kind::DOT);
        REQUIRE(dot != nullptr);
        CHECK(dot->bounds.max.x == INSPECTOR - 10.0f);
        // A row or a group that shows it: the header leaves the dot to them (3.16.12).
        for (const held contents : {held::CHANGED_ROW, held::CHANGED_GROUP}) {
            CAPTURE(static_cast<int>(contents));
            inside = contents;
            (void) frame.frame(body);
            CHECK(header_dots() == 0);
        }
        // The title keeps its place whether the late dot shows or not (the dot's slot is kept).
        inside = held::CHANGED_ROW;
        const ImGuiWindow *withRow = frame.frame(body);
        const theme_colour strong = frame.kit().tokens().colour(colour_token::STRONG);
        const rect titleWithRow = kit_test::vertex_bounds(kit_test::window_draw_list(withRow), strong);
        inside = held::NOTHING;
        const ImGuiWindow *empty = frame.frame(body);
        CHECK(kit_test::vertex_bounds(kit_test::window_draw_list(empty), strong) == titleWithRow);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_reveal - every ink on the band reads: the label in text, the header pin's outline muted") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        property_reveal reveal;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "transform", {
              .title = "Transform", .marks = {.pinnable = true}, .pinLabel = "Persist Transform",
            });
            if (section.open()) {
                {
                    const property_row row(section, "scale", {.label = "Scale", .marks = {.pinnable = true}});
                }
                const property_group group(section, "/extra", {.label = "extra", .marks = {.pinnable = true}});
            }
        };
        (void) frame.frame(body);
        const auto pin_of = [&](std::string_view parent) {
            const record_item &owner = recorded(frame, parent);
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::PIN_TOGGLE && item.bounds.min.y >= owner.bounds.min.y - 1.0f &&
                    item.bounds.max.y <= owner.bounds.max.y + 1.0f) {
                    return item;
                }
            }
            FAIL("no pin on the row");
            return record_item{};
        };
        // editor UX round 2, item 14: a row or group with nothing pinned shows no pin (no faint outline to light on
        // the band); only the header's OFF pin does. The labels take text on the band as before.
        CHECK(frame.kit().record().count(widget_kind::PIN_TOGGLE) == 1);
        CHECK(recorded(frame, "scale").text == colour_token::MUTED);
        reveal.request("transform", "scale");
        (void) frame.frame(body);
        CHECK(recorded(frame, "scale").text == colour_token::BODY_TEXT);
        // The others keep theirs.
        CHECK(recorded(frame, "/extra").text == colour_token::MUTED);
        CHECK(pin_of("transform").text == colour_token::FAINT);
        // A lit group's label, and a lit header's pin, the same way. The row drawn before the new target is met keeps
        // the old highlight that frame; from the next the new one alone shows.
        reveal.request("transform", "/extra");
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(recorded(frame, "/extra").text == colour_token::BODY_TEXT);
        CHECK(recorded(frame, "scale").text == colour_token::MUTED);
        reveal.request("transform");
        (void) frame.frame(body);
        CHECK(pin_of("transform").text == colour_token::MUTED);
        // Once the band is gone, the inks are the rest's again.
        reveal.cancel();
        (void) frame.frame(body);
        CHECK(pin_of("transform").text == colour_token::FAINT);
        CHECK(recorded(frame, "/extra").text == colour_token::MUTED);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("banner_height - a prefab banner is at least 28 px at 100 % (42 at 150 %), a play banner its spans'") {
        const fixed_text_metrics metrics;
        const std::array<overlay_span, 2> spans = {{
            {.text = "Prefab", .icon = "entity.prefab", .role = type_role::BODY, .colour = colour_token::STRONG},
            {.text = "prefabs/cell", .role = type_role::MONO, .colour = colour_token::PREFAB},
        }};
        const token_set normal = make_token_set(kit_test::builtin("Midnight"));
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(banner_height(tone::PREFAB, spans, metrics, normal) == 28.0f);
        CHECK(banner_height(tone::PREFAB, spans, fixed_text_metrics(0.6f, 1.5f), large) == 42.0f);
        // Every tone but PLAY draws as PREFAB, so takes its height.
        CHECK(banner_height(tone::NONE, spans, metrics, normal) == 28.0f);
        // A play banner: its spans' line and padding 4 above and below.
        const f32 line = metrics.measure(type_role::MONO, "x").y;
        CHECK(banner_height(tone::PLAY, spans, metrics, normal) == std::ceil(line + 8.0f));
        // Spans taller than the least height keep theirs.
        const std::array<overlay_span, 1> tall = {{{.text = "Tall", .role = type_role::LOG}}};
        const fixed_text_metrics huge(0.6f, 3.0f);
        CHECK(banner_height(tone::PREFAB, tall, huge, normal) ==
          arrange_overlay(tall, banner_padding(tone::PREFAB, normal), 0.0f, 0.0f, huge, normal).size.y);
    }

    TEST_CASE("banner - a prefab banner's spans are centred in its 28 px, the path in the prefab tone reads there") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 200.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        (void) frame.frame([] {
            banner prefab("prefab", {.emphasis = tone::PREFAB});
            prefab.span({.text = "Prefab", .role = type_role::BODY, .colour = colour_token::STRONG});
            prefab.span({.text = "prefabs/cell", .role = type_role::MONO, .colour = colour_token::PREFAB});
        });
        const record_item &prefab = recorded(frame, "prefab");
        CHECK(prefab.bounds.height() == 28.0f);
        const record_item *path = with_text(frame, "prefabs/cell");
        REQUIRE(path != nullptr);
        CHECK(std::abs(path->bounds.centre().y - prefab.bounds.centre().y) <= 1.0f);
        // The path in the prefab tone reads on the banner in every built-in (3.16.12, the v9 images), the nine added
        // themes too (editor UX round 2, OWNER ADDENDUM: more built-in themes).
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const token_set tokens = make_token_set(kit_test::builtin(name));
            CHECK(theme_contrast_ratio(tokens.colour(colour_token::PREFAB), tokens.colour(colour_token::PREFAB_SOFT)) >=
              MIN_TEXT_CONTRAST);
        }
        frame.kit().set_metrics(nullptr);
    }
    TEST_CASE("regression - phase4a integration a banner narrower than its spans cuts them to lie inside it") {
        // The inspector's prefab banner at 150 % in a column laid out at 100 % (the default layout's sweep): its spans
        // ran past its right edge, the override count drawn outside the banner.
        constexpr f32 NARROW = 200.0f;
        kit_test::kit_test_frame frame(math::vec2(NARROW, 200.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const auto draw = [&](std::string_view path, bool count) {
            (void) frame.frame([&] {
                banner prefab("prefab", {.emphasis = tone::PREFAB});
                prefab.span({
                  .text = "Prefab", .icon = "entity.prefab", .role = type_role::BODY, .colour = colour_token::STRONG,
                });
                prefab.span({.text = path, .role = type_role::MONO, .colour = colour_token::PREFAB});
                if (count) {
                    prefab.span({
                      .text = "2 overrides", .role = type_role::BODY, .colour = colour_token::MUTED, .trailing = true,
                    });
                }
            });
        };
        draw("prefabs/a_long_folder/cell_with_a_long_name", true);
        const record_item prefab = recorded(frame, "prefab");
        // The banner keeps the line's width, never its spans' (the window's content stays inside it).
        CHECK(prefab.bounds.width() <= NARROW);
        const f32 inner = prefab.bounds.max.x - 8.0f;
        const record_item *overrides = with_text(frame, "2 overrides");
        REQUIRE(overrides != nullptr);
        // The trailing count whole at the right edge, before the padding.
        CHECK(overrides->bounds.max.x == doctest::Approx(inner));
        CHECK(overrides->bounds.width() == doctest::Approx(metrics.measure(type_role::BODY, "2 overrides").x));
        // The path cut to end a gap before it; "Prefab" whole.
        const record_item *path = with_text(frame, "prefabs/a_long_folder/cell_with_a_long_name");
        REQUIRE(path != nullptr);
        CHECK(path->bounds.max.x <= overrides->bounds.min.x - 6.0f + 0.01f);
        CHECK(path->bounds.width() < metrics.measure(type_role::MONO, "prefabs/a_long_folder/cell_with_a_long_name").x);
        const record_item *label = with_text(frame, "Prefab");
        REQUIRE(label != nullptr);
        CHECK(label->bounds.width() == doctest::Approx(metrics.measure(type_role::BODY, "Prefab").x));
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LABEL) {
                CAPTURE(frame.kit().record().text_of(item));
                CHECK(item.bounds.max.x <= inner + 0.01f);
                CHECK(item.bounds.min.x >= prefab.bounds.min.x);
            }
        }
        // Without trailing spans the last leading span ends at the padding.
        draw("prefabs/a_long_folder/cell_with_a_long_name", false);
        const record_item *alone = with_text(frame, "prefabs/a_long_folder/cell_with_a_long_name");
        REQUIRE(alone != nullptr);
        CHECK(alone->bounds.max.x == doctest::Approx(recorded(frame, "prefab").bounds.max.x - 8.0f));
        // Spans that fit keep their natural places.
        draw("p", true);
        const record_item *fits = with_text(frame, "p");
        REQUIRE(fits != nullptr);
        CHECK(fits->bounds.width() == doctest::Approx(metrics.measure(type_role::MONO, "p").x));
        frame.kit().set_metrics(nullptr);
    }
}

// Phase 4b: a flush body's overlay scrollbar

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("regression - phase4b images-1 a flush body scrolls under an overlay scrollbar, its rows keep 211 px") {
        // The inspector's content child took ImGui's 6 px scrollbar gutter, so its rows' values slot was 192 px and a
        // vector field's components too narrow for -1.25: a flush body's scrollbar lies over its right edge instead.
        kit_test::kit_test_frame frame{};
        const fixed_text_metrics metrics{};
        frame.kit().set_metrics(&metrics);
        rect values = {};
        f32 gridWidth = 0.0f;
        const auto draw = [&](panel_chrome &chrome, bool flush, f32 wheel) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, wheel);
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(340.0f, 300.0f), ImGuiCond_Always);
                panel_shell shell(chrome);
                shell.set_flush(flush);
                REQUIRE(shell.begin());
                if (!shell.begin_content()) {
                    return;
                }
                // Far more rows than the body shows: the content scrolls.
                property_grid grid("grid", {.pinColumn = true});
                gridWidth = grid.width();
                property_section section(grid, "transform", {.title = "Transform"});
                for (usize index = 0; index < 30 && section.open(); ++index) {
                    const id_scope ids(index);
                    const property_row row(section, "row", {.label = "Position"});
                    values = row.values();
                }
            });
        };
        panel_chrome flushed("Inspector", "inspector");
        panel_chrome padded("History", "history");
        for (int round = 0; round < 2; ++round) {
            frame.set_mouse(math::vec2(500.0f, 500.0f), false);
            draw(flushed, true, 0.0f);
        }
        const auto content_of = [](const char *name) {
            const ImGuiWindow *window = ImGui::FindWindowByName(name);
            REQUIRE(window != nullptr);
            for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                if (candidate->ParentWindow == window && (candidate->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                    return candidate;
                }
            }
            FAIL("no content child");
            return static_cast<ImGuiWindow *>(nullptr);
        };
        ImGuiWindow *content = content_of("###inspector");
        // No gutter: the grid spans the panel, and a row's values slot is the inspector's whole one (3.16.3; editor
        // UX round 2, item 14: to the row's end, no pin slot; 211 px since #419, was the mockup's 198).
        CHECK((content->Flags & ImGuiWindowFlags_NoScrollbar) != 0);
        CHECK_FALSE(content->ScrollbarY);
        CHECK(content->ScrollMax.y > 0.0f);
        CHECK(gridWidth == doctest::Approx(340.0f));
        CHECK(values.width() == doctest::Approx(211.0f));
        // The grab is painted over the body's right edge, inside the panel, in the scrollbar's colour, while the
        // pointer is over the body (at rest it is hidden, phase 5): its strip clear of the panel's edge by the hover
        // padding.
        for (int round = 0; round < 2; ++round) {
            frame.set_mouse(math::vec2(100.0f, 150.0f), false);
            draw(flushed, true, 0.0f);
        }
        const rect strip = detail::overlay_scrollbar_frame(*content);
        REQUIRE_FALSE(strip.empty());
        CHECK(strip.max.x == doctest::Approx(360.0f - ImGui::GetStyle().WindowBorderHoverPadding));
        const ImU32 grab = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab);
        usize grabVertices = 0;
        for (const ImDrawVert &vertex : content->DrawList->VtxBuffer) {
            const bool inside = vertex.pos.x >= strip.min.x - 0.5f && vertex.pos.x <= strip.max.x + 0.5f;
            grabVertices += vertex.col == grab && inside ? 1 : 0;
        }
        CHECK(grabVertices > 0);
        // It scrolls with the wheel, as before.
        for (int round = 0; round < 3; ++round) {
            frame.set_mouse(math::vec2(100.0f, 150.0f), false);
            draw(flushed, true, round == 0 ? -1.0f : 0.0f);
        }
        CHECK(content->Scroll.y > 0.0f);
        // A panel that is not flush keeps ImGui's own scrollbar and its gutter.
        for (int round = 0; round < 2; ++round) {
            frame.set_mouse(math::vec2(500.0f, 500.0f), false);
            draw(padded, false, 0.0f);
        }
        const ImGuiWindow *paddedContent = content_of("###history");
        CHECK((paddedContent->Flags & ImGuiWindowFlags_NoScrollbar) == 0);
        CHECK(paddedContent->ScrollbarY);
        frame.kit().set_metrics(nullptr);
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("regression - phase4b tools-8 a row's or group's label its slot cuts reads whole under the pointer") {
        // A row or a group without a hint showed its cut label ("viewport...") with nothing to read it whole. It read
        // whole in the tooltip until 2026-12-25; since then it shows whole in place (#399), and a row without a hint
        // has no tooltip.
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::string_view LONG_LABEL = "viewportBackdrop";
        constexpr std::string_view LONG_GROUP = "orthographicHeight";
        constexpr std::string_view HINT = "Its own hint";
        REQUIRE(metrics.measure(type_role::BODY, LONG_LABEL).x > frame.kit().tokens().px(metric::LABEL_WIDTH));
        f32 slotStart = 0.0f;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "fills", {.title = "Fills"});
            if (!section.open()) {
                return;
            }
            {
                const property_row row(section, "long", {.label = LONG_LABEL});
            }
            {
                const property_row row(section, "short", {.label = "Speed"});
                slotStart = row.slots().label.min.x;
            }
            {
                const property_row row(section, "hinted", {.label = LONG_LABEL, .hint = HINT});
            }
            const property_group group(section, "group", {.label = LONG_GROUP, .detail = "2 fields"});
        };
        const auto shown = [&](std::string_view text) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text) {
                    return true;
                }
            }
            return false;
        };
        const auto revealed = [&]() -> std::string {
            const record_item *item = frame.kit().record().find(detail::LABEL_REVEAL_KEY);
            return item != nullptr ? std::string(frame.kit().record().text_of(*item)) : std::string();
        };
        // In the label's slot, which a group's chevron and its gap come before.
        const auto rest_on = [&](std::string_view key) {
            const token_set &tokens = frame.kit().tokens();
            const f32 chevron = tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ICON_TEXT);
            const f32 start = slotStart + (key == "group" ? chevron : 0.0f);
            frame.set_mouse(math::vec2(start + 10.0f, recorded(frame, key).bounds.centre().y), false);
            for (i32 index = 0; index < 40; ++index) {
                (void) frame.frame(body);
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        rest_on("long");
        CHECK(revealed() == LONG_LABEL);
        CHECK_FALSE(shown(LONG_LABEL));
        // A label that fits has no tooltip, and nothing to reveal.
        rest_on("short");
        CHECK_FALSE(shown("Speed"));
        CHECK(revealed().empty());
        // A hint of its own is the row's tooltip, the label not added.
        rest_on("hinted");
        CHECK(shown(HINT));
        CHECK_FALSE(shown(LONG_LABEL));
        CHECK(revealed() == LONG_LABEL);
        // A group's label after its chevron.
        rest_on("group");
        CHECK(revealed() == LONG_GROUP);
        CHECK_FALSE(shown(LONG_GROUP));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_label_room - the widest label slot that leaves the values 190 px, never under 78") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"), 1.0f);
        // editor UX round 2, item 14: the rows keep their 11 px status column and no pin slot, so a 340 px grid of
        // long labels gives them 320 - 11 - 6 - 14 - 190 = 99. The values gave the 8 px the
        // label's gap grew by (#419), so the labels keep what they had.
        CHECK(property_label_room(340.0f, tokens) == 99.0f);
        CHECK(property_label_room(700.0f, tokens) == 459.0f);
        // Narrower, or a width that is no number: the kit's 78.
        CHECK(property_label_room(300.0f, tokens) == 78.0f);
        CHECK(property_label_room(0.0f, tokens) == 78.0f);
        CHECK(property_label_room(std::numeric_limits<f32>::infinity(), tokens) == 78.0f);
        CHECK(property_label_room(std::numeric_limits<f32>::quiet_NaN(), tokens) == 78.0f);
        // The room it gives leaves the row's values the 190 px.
        const rect row = rect::at(math::vec2(10.0f, 0.0f), math::vec2(320.0f, 22.0f));
        CHECK(arrange_property_row(row, tokens, property_label_room(340.0f, tokens)).values.width() ==
          PROPERTY_VALUES_WIDTH);
        // At 150 %, pixels at 100 %: the slot of a panel 1.5 times as wide leaves its values the 190 px at that scale.
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const f32 room = property_label_room(510.0f, large);
        CHECK(room >= 98.0f);
        CHECK(room <= 99.0f);
        const rect wide = rect::at(math::vec2(15.0f, 0.0f), math::vec2(480.0f, 33.0f));
        CHECK(arrange_property_row(wide, large, room).values.width() >= std::round(PROPERTY_VALUES_WIDTH * 1.5f));
    }
}

/*---------------------------------------------------------------------------*/
// Editor UX round 2, item 14: the status column, the pinned label, Alt + left click pins

namespace {
    /// <summary>
    /// Alt down (its modifier and the left key, as a backend sends them) for a frame with the pointer over 'point',
    /// a frame more, the left button down for a frame and up in the next, then Alt up for a frame.
    /// </summary>
    void alt_click(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &body) {
        frame.set_mouse(point, false);
        kit_test::key(ImGuiMod_Alt, true);
        kit_test::key(ImGuiKey_LeftAlt, true);
        (void) frame.frame(body);
        (void) frame.frame(body);
        frame.set_mouse(point, true);
        (void) frame.frame(body);
        frame.set_mouse(point, false);
        (void) frame.frame(body);
        kit_test::key(ImGuiMod_Alt, false);
        kit_test::key(ImGuiKey_LeftAlt, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
    }

    /// <summary>
    /// A click with Shift held at 'point': Shift down with the pointer there for two frames, the button down for one
    /// and up for the next, moved by 'moved' in three steps between them, then Shift up.
    /// </summary>
    void shift_click(
      kit_test::kit_test_frame &frame,
      const math::vec2 &point,
      ImGuiMouseButton button,
      const std::function<void()> &body,
      f32 moved = 0.0f
    ) {
        ImGuiIO &io = ImGui::GetIO();
        frame.set_mouse(point, false);
        kit_test::key(ImGuiMod_Shift, true);
        (void) frame.frame(body);
        (void) frame.frame(body);
        io.AddMouseButtonEvent(button, true);
        (void) frame.frame(body);
        for (const f32 part : {1.0f, 2.0f, 3.0f}) {
            if (moved != 0.0f) {
                io.AddMousePosEvent(point.x + moved * part / 3.0f, point.y);
                (void) frame.frame(body);
            }
        }
        io.AddMouseButtonEvent(button, false);
        (void) frame.frame(body);
        kit_test::key(ImGuiMod_Shift, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
    }

    /// <summary>
    /// The label slot 'slot' of a row by the row's first line.
    /// </summary>
    [[nodiscard]] rect label_band(const rect &slot, const record_item &row) {
        return rect{math::vec2(slot.min.x, row.bounds.min.y), math::vec2(slot.max.x, row.bounds.min.y + 22.0f)};
    }

    /// <summary>
    /// A section of rows in play for the pin a row offers under the pointer (#420): "speed", changed by play, whose
    /// field drags; "name", whose text is typed; "fixed", which cannot be pinned; and the group "material".
    /// </summary>
    struct offered_pin_bench {
        kit_test::kit_test_frame frame{math::vec2(INSPECTOR, 400.0f)};
        fixed_text_metrics metrics;
        f64 speed = 4.0;
        std::string name = "Lamp";
        bool disabled = false;
        rect cover = {};
        pin_state pin = pin_state::OFF;
        u32 speedPins = 0;
        u32 namePins = 0;
        u32 groupPins = 0;
        bool altPin = false;
        bool groupOpen = false;
        f32 labelX = 0.0f;

        offered_pin_bench() {
            frame.kit().set_metrics(&metrics);
            draw(2);
        }

        ~offered_pin_bench() {
            frame.kit().set_metrics(nullptr);
        }

        void body() {
            {
                const disabled_scope off(disabled);
                property_grid grid("inspector");
                property_section section(grid, "mover", {
                  .title = "Mover", .marks = {.changedByPlay = true}, .changeLabel = "Changed during play",
                });
                {
                    const property_row row(section, "speed", {
                      .label = "Speed", .marks = {.changedByPlay = true, .pinnable = true, .pin = pin},
                      .pinLabel = "Pin this value", .changeLabel = "Changed during play",
                    });
                    speedPins += row.pin_pressed() ? 1u : 0u;
                    altPin = altPin || row.alt_pin_at().has_value();
                    labelX = row.slots().label.min.x;
                    (void) number_field("value", speed);
                }
                {
                    const property_row row(section, "name", {.label = "Name", .marks = {.pinnable = true}});
                    namePins += row.pin_pressed() ? 1u : 0u;
                    (void) text_field("value", name);
                }
                {
                    const property_row row(section, "fixed", {.label = "Fixed"});
                }
                const property_group group(section, "material", {.label = "Material", .marks = {.pinnable = true}});
                groupPins += group.pin_pressed() ? 1u : 0u;
                groupOpen = group.open();
            }
            if (!cover.empty()) {
                ImGui::SetNextWindowPos(ImVec2(cover.min.x, cover.min.y));
                ImGui::SetNextWindowSize(ImVec2(cover.width(), cover.height()));
                const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                (void) ImGui::Begin("Cover", nullptr, flags);
                ImGui::End();
            }
        }

        void draw(u32 frames) {
            for (u32 index = 0; index < frames; ++index) {
                (void) frame.frame([this] { body(); });
            }
        }

        void point(const math::vec2 &at, bool down = false, u32 frames = 2) {
            frame.set_mouse(at, down);
            draw(frames);
        }

        /// <summary>
        /// A point of the row at 'x', and the centre of its status column.
        /// </summary>
        [[nodiscard]] math::vec2 on(std::string_view row, f32 x) {
            const rect &bounds = recorded(frame, row).bounds;
            return math::vec2(x, bounds.min.y + 11.0f);
        }

        [[nodiscard]] math::vec2 column(std::string_view row) {
            return on(row, 15.0f);
        }

        /// <summary>
        /// How many of the items of a kind lie on the row.
        /// </summary>
        [[nodiscard]] usize count_on(widget_kind kind, std::string_view row) {
            const rect bounds = recorded(frame, row).bounds;
            usize count = 0;
            for (const record_item &item : frame.kit().record().items()) {
                count += item.kind == kind && bounds.contains(item.bounds.centre()) ? 1u : 0u;
            }
            return count;
        }

        [[nodiscard]] usize pins_shown() {
            return frame.kit().record().count(widget_kind::PIN_TOGGLE);
        }
    };
}

/*---------------------------------------------------------------------------*/
// A property's label is one line (#399, 2026-12-25): cut at a character, whole on hover

namespace {
    constexpr std::string_view LABEL_ELLIPSIS = "\xE2\x80\xA6";

    /// <summary>
    /// A panel (a child window, so it clips) on the display, holding a resizable grid of one row and one group with the
    /// bundled fonts; what the pointer does is given frame by frame.
    /// </summary>
    struct label_bench {
        kit_test::kit_test_frame frame;
        f32 scale = 1.0f;
        rect panel = {};
        std::string label = "Max fixed steps per frame";
        std::string group = "Near clip plane distance";
        std::string hint = {};
        std::string value = "8";
        row_marks marks = {};
        bool nested = false;                    // four open groups in one another, and a row in the last
        bool popup = false;                     // opens a popup in the next frame
        bool started = false;                   // the value's field started an edit
        bool pinned = false;                    // the row reported a pin press
        bool groupOpen = false;
        rect labelSlot = {};
        rect valueSlot = {};
        rect deepSlot = {};
        const ImGuiWindow *window = nullptr;    // the panel's, as last drawn

        explicit label_bench(f32 uiScale = 1.0f) :
            frame(math::vec2(900.0f, 500.0f)),
            scale(uiScale),
            panel(rect::at(math::vec2(40.0f, 30.0f), math::vec2(INSPECTOR * uiScale, 300.0f))) {
            const theme &midnight = kit_test::builtin("Midnight");
            const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
            frame.kit().apply_theme(midnight, uiScale);
            CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, uiScale, folders));
            draw(2);
        }

        void draw(i32 frames = 1) {
            for (i32 index = 0; index < frames; ++index) {
                (void) frame.frame([this] { body(); });
            }
        }

        void body() {
            ImGui::SetCursorScreenPos(ImVec2(panel.min.x, panel.min.y));
            ImGui::BeginChild("panel", ImVec2(panel.width(), panel.height()));
            window = ImGui::GetCurrentWindowRead();
            {
                property_grid grid("settings", {.width = panel.width(), .resizable = true});
                property_section section(grid, "time", {.title = "Time"});
                {
                    property_row row(section, "row", {.label = label, .hint = hint, .marks = marks});
                    labelSlot = row.slots().label;
                    valueSlot = row.slots().values;
                    started = text_field("value", value).started || started;
                    pinned = pinned || row.pin_pressed();
                }
                {
                    const property_group folded(section, "group", {.label = group, .detail = "2 fields", .hint = hint});
                    groupOpen = folded.open();
                }
                if (nested) {
                    const property_group first(section, "first", {.label = "First", .defaultOpen = true});
                    const property_group second(section, "second", {.label = "Second", .defaultOpen = true});
                    const property_group third(section, "third", {.label = "Third", .defaultOpen = true});
                    const property_group fourth(section, "fourth", {.label = "Fourth group", .defaultOpen = true});
                    const property_row deep(section, "deep", {.label = "Deepest value"});
                    deepSlot = deep.slots().label;
                }
            }
            if (popup) {
                ImGui::OpenPopup("menu");
                popup = false;
            }
            if (ImGui::BeginPopup("menu")) {
                ImGui::Dummy(ImVec2(20.0f, 20.0f));
                ImGui::EndPopup();
            }
            ImGui::EndChild();
        }

        /// <summary>
        /// Moves the pointer to 'at', the left button up or 'held', and draws 'frames' frames.
        /// </summary>
        void rest(const math::vec2 &at, i32 frames = 3, bool held = false) {
            frame.set_mouse(at, held);
            draw(frames);
        }

        [[nodiscard]] math::vec2 on_label() const {
            return math::vec2(labelSlot.min.x + 20.0f * scale, labelSlot.centre().y);
        }

        [[nodiscard]] math::vec2 on_group() {
            return math::vec2(labelSlot.min.x + 30.0f * scale, recorded(frame, "group").bounds.centre().y);
        }

        /// <summary>
        /// The revealed label as the last frame recorded it; nullptr without one.
        /// </summary>
        [[nodiscard]] const record_item *revealed() {
            return frame.kit().record().find(detail::LABEL_REVEAL_KEY);
        }

        /// <summary>
        /// The revealed label's window while it is on the screen; nullptr otherwise.
        /// </summary>
        [[nodiscard]] static const ImGuiWindow *reveal_window() {
            const ImGuiWindow *found = ImGui::FindWindowByName("##kit_label_reveal");
            return found != nullptr && found->Active && !found->Hidden ? found : nullptr;
        }

        /// <summary>
        /// True while a tooltip shows 'text'.
        /// </summary>
        [[nodiscard]] bool tooltip_shows(std::string_view text) {
            const frame_record &record = frame.kit().record();
            return std::any_of(record.items().begin(), record.items().end(), [&](const record_item &item) {
                return item.kind == widget_kind::LABEL && record.text_of(item) == text;
            });
        }

        [[nodiscard]] const typography &type() {
            return frame.kit().type();
        }

        /// <summary>
        /// The width a label has in BODY with the ellipsis after it.
        /// </summary>
        [[nodiscard]] f32 cut_width(std::string_view text) {
            return type().measure(type_role::BODY, std::string(text) + std::string(LABEL_ELLIPSIS)).x;
        }

        /// <summary>
        /// The longest prefix fitting before the ellipsis, in whole UTF-8 characters.
        /// </summary>
        [[nodiscard]] std::string characters_that_fit(std::string_view text, f32 width) {
            const usize length = type().fitting_length(type_role::BODY, text, width - cut_width(""));
            return std::string(text.substr(0, length));
        }
    };

    /// <summary>
    /// The characters of 'text' ImGui draws a quad for: every one but the spaces.
    /// </summary>
    [[nodiscard]] usize inked_characters(std::string_view text) {
        return count_code_points(text) - static_cast<usize>(std::count(text.begin(), text.end(), ' '));
    }

    /// <summary>
    /// 'area' with room for the pixels a glyph reaches past its advance.
    /// </summary>
    [[nodiscard]] rect with_overhang(const rect &area) {
        return rect{area.min - math::vec2(2.0f, 2.0f), area.max + math::vec2(2.0f, 2.0f)};
    }

    /// <summary>
    /// The glyphs drawn in 'colour' in 'area'.
    /// </summary>
    [[nodiscard]] usize glyphs_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        return vertices_in(list, colour, with_overhang(area)) / 4;
    }

    /// <summary>
    /// The top-left corner of the first glyph drawn in 'colour' in 'area'; REQUIREd to be there.
    /// </summary>
    [[nodiscard]] math::vec2 first_glyph(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        const rect around = with_overhang(area);
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const math::vec2 at(vertex.pos.x, vertex.pos.y);
            if (vertex.col == packed && around.contains(at)) {
                return at;
            }
        }
        FAIL("no glyph in the area");
        return math::vec2(0.0f, 0.0f);
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_row - a label its slot cuts ends after its last character that fits, on one line") {
        for (const f32 uiScale : {1.0f, 1.25f, 1.5f}) {
            CAPTURE(uiScale);
            label_bench bench(uiScale);
            const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
            const f32 slot = bench.labelSlot.width();
            const std::string kept = bench.characters_that_fit(bench.label, slot);
            REQUIRE_FALSE(kept.empty());
            REQUIRE(kept.find(' ') != std::string::npos);
            CHECK(kept.back() != ' ');
            CHECK(bench.label[kept.size()] != ' ');
            const ImDrawList &list = kit_test::window_draw_list(bench.window);
            CHECK(glyphs_in(list, muted, bench.labelSlot) == inked_characters(kept) + 1);
            const f32 end = bench.labelSlot.min.x + bench.cut_width(kept);
            const rect ink = bounds_in(list, muted, with_overhang(bench.labelSlot));
            CHECK(ink.max.x <= end + 1.0f);
            CHECK(ink.max.x > end - 4.0f * uiScale);
            // One line, whatever the label; the record keeps it whole.
            const record_item &row = recorded(bench.frame, "row");
            CHECK(row.bounds.height() == bench.frame.kit().tokens().px(metric::ROW));
            CHECK(bench.frame.kit().record().text_of(row) == bench.label);
        }
    }

    TEST_CASE("property_row - a cut inside a run of two-byte characters keeps complete glyphs and the full hover") {
        label_bench bench;
        bench.label = "Un ";
        for (usize i = 0; i < 24; ++i) {
            bench.label += "\xc3\xa9";
        }
        bench.draw(2);
        const std::string kept = bench.characters_that_fit(bench.label, bench.labelSlot.width());
        REQUIRE(kept.size() > 3);
        REQUIRE(kept.size() < bench.label.size());
        CHECK((kept.size() - 3) % 2 == 0);
        const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
        const ImDrawList &list = kit_test::window_draw_list(bench.window);
        CHECK(glyphs_in(list, muted, bench.labelSlot) == inked_characters(kept) + 1);
        bench.rest(bench.on_label());
        REQUIRE(bench.revealed() != nullptr);
        CHECK(bench.frame.kit().record().text_of(*bench.revealed()) == bench.label);
    }

    TEST_CASE("property_row - a label whose first word does not fit is cut inside it") {
        label_bench bench;
        bench.label = "Counterproductively long";
        bench.draw(2);
        const f32 room = bench.labelSlot.width() - bench.cut_width("");
        const usize kept = bench.type().fitting_length(type_role::BODY, bench.label, room);
        REQUIRE(kept > 0);
        REQUIRE(kept < bench.label.find(' '));
        const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
        CHECK(glyphs_in(kit_test::window_draw_list(bench.window), muted, bench.labelSlot) == kept + 1);
    }

    TEST_CASE("property_row - the pointer on a cut label shows it whole in place, at once, and never keeps the value") {
        for (const f32 uiScale : {1.0f, 1.25f, 1.5f}) {
            CAPTURE(uiScale);
            label_bench bench(uiScale);
            const token_set &tokens = bench.frame.kit().tokens();
            const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
            const math::vec2 cut = first_glyph(kit_test::window_draw_list(bench.window), muted, bench.labelSlot);
            CHECK(bench.revealed() == nullptr);
            // At once: no delay past the frame ImGui hides a new window for.
            bench.rest(bench.on_label(), 1);
            CHECK(bench.revealed() != nullptr);
            bench.draw(2);
            REQUIRE(bench.revealed() != nullptr);
            const record_item shown = *bench.revealed();
            CHECK(bench.frame.kit().record().text_of(shown) == bench.label);
            CHECK(shown.role == type_role::BODY);
            CHECK(shown.fill == colour_token::POPUP);
            CHECK(shown.line == colour_token::POPUP_LINE);
            // On the row's line, as wide as the label and its padding, over the value.
            const f32 padding = tokens.px(metric::GAP_ICON_TEXT);
            const f32 text = std::ceil(bench.type().measure(type_role::BODY, bench.label).x);
            CHECK(shown.bounds.min.x == bench.labelSlot.min.x - padding);
            CHECK(shown.bounds.width() == doctest::Approx(text + 2.0f * padding));
            CHECK(shown.bounds.min.y == bench.labelSlot.min.y);
            CHECK(shown.bounds.height() == tokens.px(metric::ROW));
            CHECK(shown.bounds.max.x > bench.valueSlot.min.x);
            const ImGuiWindow *window = label_bench::reveal_window();
            REQUIRE(window != nullptr);
            // Every glyph, the first where the cut label has it: the same x and the same baseline.
            const ImDrawList &list = *window->DrawList;
            CHECK(first_glyph(list, muted, shown.bounds) == cut);
            CHECK(glyphs_in(list, muted, shown.bounds) == inked_characters(bench.label));
            // Raised: the popup's surface and edge.
            CHECK(kit_test::count_vertices(list, tokens.colour(colour_token::POPUP)) > 0);
            CHECK(kit_test::count_vertices(list, tokens.colour(colour_token::POPUP_LINE)) > 0);
            // The value under it is one press away: the pointer goes there and presses at once.
            const math::vec2 value(bench.valueSlot.min.x + 8.0f * uiScale, bench.valueSlot.centre().y);
            REQUIRE(shown.bounds.contains(value));
            bench.rest(value, 1);
            CHECK(bench.revealed() == nullptr);
            CHECK(label_bench::reveal_window() == nullptr);
            CHECK_FALSE(bench.started);
            bench.rest(value, 1, true);
            bench.rest(value, 1);
            CHECK(bench.started);
        }
    }

    TEST_CASE("property_row - a label that fits shows nothing more under the pointer") {
        label_bench bench;
        bench.label = "Width";
        bench.group = "Axis";
        bench.draw(2);
        bench.rest(bench.on_label(), 60);
        CHECK(bench.revealed() == nullptr);
        CHECK_FALSE(bench.tooltip_shows("Width"));
        bench.rest(bench.on_group(), 60);
        CHECK(bench.revealed() == nullptr);
        CHECK_FALSE(bench.tooltip_shows("Axis"));
    }

    TEST_CASE("property_row - a revealed label reaches past its panel and stays on the display") {
        label_bench bench;
        const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
        bench.label = "Forced frame delta seconds for the recording of every walkthrough";
        bench.draw(2);
        // No clip of the panel's ends it.
        bench.rest(bench.on_label());
        REQUIRE(bench.revealed() != nullptr);
        CHECK(bench.revealed()->bounds.max.x > bench.panel.max.x);
        const ImGuiWindow *window = label_bench::reveal_window();
        REQUIRE(window != nullptr);
        for (const ImDrawCmd &command : window->DrawList->CmdBuffer) {
            CHECK((command.ElemCount == 0 || command.ClipRect.z >= bench.revealed()->bounds.max.x));
        }
        // A panel at the display's right edge: the label moves left, whole.
        bench.panel = rect::at(math::vec2(900.0f - INSPECTOR, 30.0f), math::vec2(INSPECTOR, 300.0f));
        bench.draw(2);
        bench.rest(bench.on_label());
        REQUIRE(bench.revealed() != nullptr);
        const rect moved = bench.revealed()->bounds;
        CHECK(moved.max.x == 900.0f);
        CHECK(moved.min.x < bench.labelSlot.min.x);
        window = label_bench::reveal_window();
        REQUIRE(window != nullptr);
        CHECK(glyphs_in(*window->DrawList, muted, moved) == inked_characters(bench.label));
        // One wider than the display takes all of it and is cut at its edge.
        while (bench.type().measure(type_role::BODY, bench.label).x <= 900.0f) {
            bench.label += " and one more";
        }
        bench.draw(3);
        REQUIRE(bench.revealed() != nullptr);
        CHECK(bench.revealed()->bounds.min.x == 0.0f);
        CHECK(bench.revealed()->bounds.max.x == 900.0f);
        CHECK(bench.frame.kit().record().text_of(*bench.revealed()) == bench.label);
    }

    TEST_CASE("property_row - the hint shows as well, under the revealed label or above it, never over it") {
        const auto drawn_at = [](const ImGuiWindow *window) {
            const ImVector<ImGuiWindow *> &windows = ImGui::GetCurrentContext()->Windows;
            return std::find(windows.begin(), windows.end(), window) - windows.begin();
        };
        for (const bool atBottom : {false, true}) {
            CAPTURE(atBottom);
            label_bench bench;
            bench.hint = "time.max_fixed_steps_per_frame in project.json";
            if (atBottom) {
                // The row is the last thing on the display.
                bench.panel = rect::at(math::vec2(40.0f, 434.0f), math::vec2(INSPECTOR, 66.0f));
            }
            bench.draw(2);
            // At the row's top, where a tooltip at the pointer would lie over the label.
            const math::vec2 at(bench.labelSlot.min.x + 20.0f, bench.labelSlot.min.y + 2.0f);
            bench.rest(at, 1);
            CHECK(bench.revealed() != nullptr);
            CHECK_FALSE(bench.tooltip_shows(bench.hint));
            bench.draw(60);
            REQUIRE(bench.revealed() != nullptr);
            REQUIRE(bench.tooltip_shows(bench.hint));
            const rect label = bench.revealed()->bounds;
            const ImGuiWindow *tip = ImGui::FindWindowByName("##Tooltip_00");
            REQUIRE(tip != nullptr);
            const rect box = rect::at(math::vec2(tip->Pos.x, tip->Pos.y), math::vec2(tip->Size.x, tip->Size.y));
            CHECK((atBottom ? box.max.y < label.min.y : box.min.y > label.max.y));
            CHECK(box.min.x == at.x + 16.0f);
            CHECK(box.min.y >= 0.0f);
            CHECK(box.max.y <= 500.0f);
            // Over the label's window, whose shadow reaches under it.
            const ImGuiWindow *window = label_bench::reveal_window();
            REQUIRE(window != nullptr);
            CHECK(drawn_at(tip) > drawn_at(window));
            // Without a hint there is no tooltip.
            bench.hint.clear();
            bench.draw(60);
            CHECK(bench.revealed() != nullptr);
            CHECK_FALSE(bench.tooltip_shows(bench.label));
        }
    }

    TEST_CASE("property_row - no label is revealed under a held button, an open popup or away from its slot") {
        label_bench bench;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        const math::vec2 at = bench.on_label();
        bench.rest(at);
        REQUIRE(bench.revealed() != nullptr);
        bench.rest(at, 1, true);
        CHECK(bench.revealed() == nullptr);
        bench.rest(at, 2);
        CHECK(bench.revealed() != nullptr);
        // The right button, before the menu it opens.
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        bench.draw();
        CHECK(bench.revealed() == nullptr);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        bench.draw(2);
        CHECK(bench.revealed() != nullptr);
        bench.popup = true;
        bench.draw(2);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(bench.revealed() == nullptr);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        bench.draw();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        bench.draw(2);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        REQUIRE(bench.revealed() != nullptr);
        // The status column and the gap beside the slot are not the label.
        bench.rest(math::vec2(bench.labelSlot.min.x - 8.0f, at.y));
        CHECK(bench.revealed() == nullptr);
        bench.rest(math::vec2(bench.labelSlot.max.x + 3.0f, at.y));
        CHECK(bench.revealed() == nullptr);
    }

    TEST_CASE("property_row - a label is not revealed over the field being typed in, and is over any other") {
        label_bench bench;
        const math::vec2 value(bench.valueSlot.min.x + 8.0f, bench.valueSlot.centre().y);
        bench.rest(value, 1);
        bench.rest(value, 1, true);
        bench.rest(value, 1);
        REQUIRE(bench.started);
        // The pointer is moved out of the way, onto the label, and the person types.
        bench.rest(bench.on_label());
        REQUIRE(ImGui::GetActiveID() != 0);
        CHECK(bench.revealed() == nullptr);
        kit_test::type_text("42");
        bench.draw(2);
        CHECK(bench.revealed() == nullptr);
        // Another row's label covers nothing of the field.
        bench.rest(bench.on_group());
        REQUIRE(ImGui::GetActiveID() != 0);
        CHECK(bench.revealed() != nullptr);
        // Once the edit ends the label shows again.
        bench.rest(bench.on_label());
        CHECK(bench.revealed() == nullptr);
        kit_test::key(ImGuiKey_Enter, true);
        bench.draw();
        kit_test::key(ImGuiKey_Enter, false);
        bench.draw(2);
        CHECK(bench.value.find("42") != std::string::npos);
        CHECK(bench.revealed() != nullptr);
    }

    TEST_CASE("property_group - a label with no room for its ellipsis reads whole from anywhere in its label column") {
        label_bench bench;
        bench.nested = true;
        bench.draw(2);
        // The divider dragged to the least label width.
        const math::vec2 divider(bench.labelSlot.max.x + 3.0f, bench.labelSlot.centre().y);
        bench.rest(divider);
        bench.rest(divider, 1, true);
        bench.rest(divider - math::vec2(200.0f, 0.0f), 2, true);
        bench.rest(divider - math::vec2(200.0f, 0.0f), 2);
        REQUIRE(bench.labelSlot.width() == 48.0f);
        REQUIRE(bench.deepSlot.width() < bench.cut_width(""));
        const f32 padding = bench.frame.kit().tokens().px(metric::GAP_ICON_TEXT);
        for (const auto &[key, label] : {
               std::pair<std::string_view, std::string_view>("fourth", "Fourth group"),
               std::pair<std::string_view, std::string_view>("deep", "Deepest value"),
             }) {
            CAPTURE(key);
            const f32 line = recorded(bench.frame, key).bounds.centre().y;
            for (const f32 x : {bench.labelSlot.min.x + 1.0f, bench.labelSlot.max.x - 1.0f}) {
                CAPTURE(x);
                bench.rest(math::vec2(x, line));
                REQUIRE(bench.revealed() != nullptr);
                CHECK(bench.frame.kit().record().text_of(*bench.revealed()) == label);
                // Where its text would start: neither has room left, so at the column's end.
                CHECK(bench.revealed()->bounds.min.x == bench.labelSlot.max.x - padding);
            }
            bench.rest(math::vec2(bench.valueSlot.min.x + 20.0f, line));
            CHECK(bench.revealed() == nullptr);
        }
        // A slot with room for some of the label is the only place, as before.
        const f32 outer = recorded(bench.frame, "group").bounds.centre().y;
        bench.rest(math::vec2(bench.labelSlot.min.x + 1.0f, outer));
        CHECK(bench.revealed() == nullptr);
    }

    TEST_CASE("property_row - a revealed label moves up, its text with it, where the display ends in its row") {
        label_bench bench;
        const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
        const f32 inRow =
          first_glyph(kit_test::window_draw_list(bench.window), muted, bench.labelSlot).y - bench.labelSlot.min.y;
        // The panel hangs out of the display: ten of the row's pixels are left.
        bench.panel = rect::at(math::vec2(40.0f, 30.0f + 490.0f - bench.labelSlot.min.y), bench.panel.size());
        bench.draw(2);
        REQUIRE(bench.labelSlot.min.y == 490.0f);
        bench.rest(math::vec2(bench.labelSlot.min.x + 20.0f, 495.0f));
        REQUIRE(bench.revealed() != nullptr);
        const rect shown = bench.revealed()->bounds;
        CHECK(shown.max.y == 500.0f);
        CHECK(shown.height() == bench.frame.kit().tokens().px(metric::ROW));
        const ImGuiWindow *window = label_bench::reveal_window();
        REQUIRE(window != nullptr);
        CHECK(first_glyph(*window->DrawList, muted, shown).y == shown.min.y + inRow);
        CHECK(glyphs_in(*window->DrawList, muted, shown) == inked_characters(bench.label));
    }

    TEST_CASE("property_row - Alt + click on a revealed label pins its row, and the divider beside it still drags") {
        label_bench bench;
        bench.marks.pinnable = true;
        bench.rest(bench.on_label());
        REQUIRE(bench.revealed() != nullptr);
        alt_click(bench.frame, bench.on_label(), [&bench] { bench.body(); });
        CHECK(bench.pinned);
        CHECK_FALSE(bench.started);
        const f32 before = bench.labelSlot.width();
        const math::vec2 divider(bench.labelSlot.max.x + 3.0f, bench.labelSlot.centre().y);
        bench.rest(bench.on_label());
        CHECK(bench.revealed() != nullptr);
        bench.rest(divider);
        bench.rest(divider, 1, true);
        bench.rest(divider + math::vec2(30.0f, 0.0f), 2, true);
        bench.rest(divider + math::vec2(30.0f, 0.0f), 2);
        CHECK(bench.labelSlot.width() == doctest::Approx(before + 30.0f));
    }

    TEST_CASE("property_row - a row's help on the screen does not stop the divider beside its label from dragging") {
        label_bench bench;
        bench.hint = "How many fixed steps a slow frame may catch up, 8 by default. The time beyond is dropped, so the "
                     "game runs slower instead of freezing.";
        const f32 before = bench.labelSlot.width();
        const math::vec2 divider(bench.labelSlot.max.x + 3.0f, bench.labelSlot.centre().y);
        // The help shows, and lies beside the divider or over it.
        bench.rest(math::vec2(bench.labelSlot.max.x - 4.0f, bench.labelSlot.centre().y), 60);
        REQUIRE(bench.tooltip_shows(bench.hint));
        bench.rest(divider, 1);
        bench.rest(divider, 1, true);
        bench.rest(divider + math::vec2(30.0f, 0.0f), 2, true);
        // None shows while the divider is held, wherever the pointer rests.
        bench.rest(divider + math::vec2(30.0f, 0.0f), 60, true);
        CHECK_FALSE(bench.tooltip_shows(bench.hint));
        bench.rest(divider + math::vec2(30.0f, 0.0f), 2);
        CHECK(bench.labelSlot.width() == doctest::Approx(before + 30.0f));
    }

    TEST_CASE("property_group - a label is cut and revealed as a row's, after its chevron, and a click toggles it") {
        label_bench bench;
        const token_set &tokens = bench.frame.kit().tokens();
        const f32 start = bench.labelSlot.min.x + tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ICON_TEXT);
        const rect row = recorded(bench.frame, "group").bounds;
        const rect slot{math::vec2(start, row.min.y), math::vec2(bench.labelSlot.max.x, row.max.y)};
        const std::string kept = bench.characters_that_fit(bench.group, slot.width());
        REQUIRE_FALSE(kept.empty());
        const theme_colour muted = colour_of(bench.frame, colour_token::MUTED);
        CHECK(glyphs_in(kit_test::window_draw_list(bench.window), muted, slot) == inked_characters(kept) + 1);
        bench.rest(bench.on_group());
        REQUIRE(bench.revealed() != nullptr);
        CHECK(bench.frame.kit().record().text_of(*bench.revealed()) == bench.group);
        CHECK(bench.revealed()->bounds.min.x == start - tokens.px(metric::GAP_ICON_TEXT));
        CHECK(bench.revealed()->bounds.min.y == row.min.y);
        // The press is the group's.
        REQUIRE_FALSE(bench.groupOpen);
        bench.rest(bench.on_group(), 1, true);
        bench.rest(bench.on_group(), 1);
        CHECK(bench.groupOpen);
    }

    TEST_CASE("property_row - a revealed label reads on its surface in every built-in theme: plain, pinned, lit, "
      "disabled") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        property_reveal reveal;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "time", {.title = "Time"});
            {
                const property_row row(section, "plain", {.label = "Max fixed steps per frame"});
            }
            {
                const row_marks marks = {.pinnable = true, .pin = pin_state::PINNED};
                const property_row row(section, "pinned", {.label = "Forced frame delta seconds", .marks = marks});
            }
            {
                const property_row row(section, "lit", {.label = "Max frame delta seconds"});
            }
            const disabled_scope off(true);
            const property_row row(section, "disabled", {.label = "Interpolate physics always"});
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            reveal.cancel();
            (void) frame.frame(body);
            reveal.request("time", "lit");
            (void) frame.frame(body);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour surface = tokens.colour(colour_token::POPUP);
            for (const std::string_view key : {"plain", "pinned", "lit", "disabled"}) {
                CAPTURE(key);
                const rect row = recorded(frame, key).bounds;
                frame.set_mouse(math::vec2(row.min.x + 30.0f, row.centre().y), false);
                (void) frame.frame(body);
                const record_item *shown = frame.kit().record().find(detail::LABEL_REVEAL_KEY);
                REQUIRE(shown != nullptr);
                CHECK(theme_contrast_ratio(tokens.colour(shown->text), surface) >= MIN_TEXT_CONTRAST);
                // The label's own ink where that reads.
                const colour_token ink = recorded(frame, key).text;
                const bool reads = theme_contrast_ratio(tokens.colour(ink), surface) >= MIN_TEXT_CONTRAST;
                CHECK(shown->text == (reads ? ink : colour_token::BODY_TEXT));
            }
        }
        frame.kit().set_metrics(nullptr);
    }
}

/*---------------------------------------------------------------------------*/
// Editor UX round 2, item 14, continued: the status column, the pinned label, Alt + left click pins

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_row - the label starts at the same x with a pin, a dot or nothing (100 and 150 %)") {
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        for (const f32 uiScale : {1.0f, 1.5f}) {
            CAPTURE(uiScale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * uiScale, 400.0f));
            frame.kit().apply_theme(midnight, uiScale);
            CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, uiScale, folders));
            std::array<property_row_slots, 3> slots = {};
            const std::function<void()> body = [&] {
                property_grid grid("inspector");
                property_section section(grid, "mover", {.title = "Mover"});
                {
                    const property_row row(section, "plain", {.label = "Speed"});
                    slots[0] = row.slots();
                }
                {
                    const property_row row(section, "changed", {.label = "Speed", .marks = {.changedByPlay = true}});
                    slots[1] = row.slots();
                }
                {
                    const row_marks marks = {.changedByPlay = true, .pinnable = true, .pin = pin_state::PINNED};
                    const property_row row(section, "pinned", {.label = "Speed", .marks = marks});
                    slots[2] = row.slots();
                }
            };
            (void) frame.frame(body);
            const ImGuiWindow *window = frame.frame(body);
            const token_set &tokens = frame.kit().tokens();
            // The slot: after the body's padding, the status column and GAP_ROW, on a whole pixel.
            const f32 start =
              tokens.px(metric::PAD_CONTROL) + tokens.px(metric::ICON_STATUS) + tokens.px(metric::GAP_ROW);
            for (const property_row_slots &each : slots) {
                CHECK(each.label.min.x == start);
                CHECK(each.label.min.x == std::round(each.label.min.x));
                CHECK(each.status.width() == tokens.px(metric::ICON_STATUS));
            }
            // The glyphs start at one x, muted or in persist.
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            const theme_colour muted = colour_of(frame, colour_token::MUTED);
            const theme_colour persist = colour_of(frame, colour_token::PERSIST);
            const rect plain = bounds_in(drawList, muted, label_band(slots[0].label, recorded(frame, "plain")));
            const rect changed = bounds_in(drawList, muted, label_band(slots[1].label, recorded(frame, "changed")));
            const rect pinned = bounds_in(drawList, persist, label_band(slots[2].label, recorded(frame, "pinned")));
            REQUIRE_FALSE(plain.empty());
            CHECK(changed.min.x == plain.min.x);
            CHECK(pinned.min.x == plain.min.x);
            // The dot and the pin sit in the status column, left of the label.
            const record_item *dot = first_of(frame, widget_kind::DOT);
            const record_item *pin = first_of(frame, widget_kind::PIN_TOGGLE);
            REQUIRE(dot != nullptr);
            REQUIRE(pin != nullptr);
            CHECK(dot->bounds.max.x <= slots[1].status.max.x);
            CHECK(pin->bounds == rect{slots[2].status.min, math::vec2(slots[2].status.max.x, slots[2].status.min.y +
              tokens.px(metric::ROW))});
            CHECK(frame.kit().record().count(widget_kind::DOT) == 1);
        }
    }

    TEST_CASE("property_row - a pinned row's label takes the persist colour, readable on a reveal band in every "
      "built-in theme") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        property_reveal reveal;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.reveal = &reveal});
            property_section section(grid, "transform", {.title = "Transform"});
            for (const auto &[key, state] : std::array<std::pair<std::string_view, pin_state>, 4>{{
                   {"pinned", pin_state::PINNED},
                   {"partial", pin_state::PARTIAL},
                   {"covered", pin_state::COVERED},
                   {"plain", pin_state::OFF},
                 }}) {
                const property_row row(section, key, {.label = "Position", .marks = {.pinnable = true, .pin = state}});
            }
            const property_group group(section, "/material", {
              .label = "Material", .detail = "2 fields", .marks = {.pinnable = true, .pin = pin_state::PINNED},
            });
        };
        // The bundled fonts, so the group's detail is drawn.
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin(name), 1.0f, folders));
            reveal.cancel();
            (void) frame.frame(body);
            const ImGuiWindow *window = frame.frame(body);
            // Every row whose status column shows a pin has its label in persist; the others keep muted.
            CHECK(recorded(frame, "pinned").text == colour_token::PERSIST);
            CHECK(recorded(frame, "partial").text == colour_token::PERSIST);
            CHECK(recorded(frame, "covered").text == colour_token::PERSIST);
            CHECK(recorded(frame, "plain").text == colour_token::MUTED);
            CHECK(recorded(frame, "/material").text == colour_token::PERSIST);
            const theme_colour persist = colour_of(frame, colour_token::PERSIST);
            // Only the label: a pinned group's detail in its values (x 119 on) stays muted.
            const record_item &group = recorded(frame, "/material");
            const rect values{math::vec2(119.0f, group.bounds.min.y), group.bounds.max};
            CHECK(vertices_in(kit_test::window_draw_list(window), colour_of(frame, colour_token::MUTED), values) > 0);
            CHECK(vertices_in(kit_test::window_draw_list(window), persist, values) == 0);

            // On a reveal's band: persist where it reads on persistSoft at MIN_TEXT_CONTRAST, text otherwise; the ink
            // the record holds reads on the band either way.
            const token_set &tokens = frame.kit().tokens();
            const theme_colour band = tokens.colour(colour_token::PERSIST_SOFT);
            const bool reads = theme_contrast_ratio(persist, band) >= MIN_TEXT_CONTRAST;
            for (const std::string_view key : {std::string_view("pinned"), std::string_view("/material")}) {
                CAPTURE(key);
                reveal.request("transform", key);
                (void) frame.frame(body);
                (void) frame.frame(body);
                const colour_token ink = recorded(frame, key).text;
                CHECK(ink == (reads ? colour_token::PERSIST : colour_token::BODY_TEXT));
                CHECK(theme_contrast_ratio(tokens.colour(ink), band) >= MIN_TEXT_CONTRAST);
            }
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row, property_group - #430 the label of a value that is not the default takes the text colour, "
      "a pinned one keeps persist, a disabled one stays disabled") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        row_marks marks = {};
        bool disabled = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            const disabled_scope off(disabled);
            {
                const property_row row(section, "speed", {.label = "Speed", .marks = marks});
            }
            const property_group group(section, "/material", {.label = "Material", .marks = marks});
        };
        const auto inks = [&](colour_token expected) {
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(recorded(frame, "speed").text == expected);
            CHECK(recorded(frame, "/material").text == expected);
        };
        inks(colour_token::MUTED);
        marks.differs = true;
        inks(colour_token::BODY_TEXT);
        marks.changedByPlay = true;
        inks(colour_token::BODY_TEXT);
        marks.pinnable = true;
        marks.pin = pin_state::PINNED;
        inks(colour_token::PERSIST);
        marks = {.differs = true};
        disabled = true;
        inks(colour_token::DISABLED_TEXT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - the status pin is pressable and reports pin_pressed, a covered one is passive") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        pin_state state = pin_state::PINNED;
        bool rowPressed = false;
        bool groupPressed = false;
        bool groupOpen = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform"});
            {
                const property_row row(section, "position", {
                  .label = "Position", .marks = {.pinnable = true, .pin = state}, .pinLabel = "Persist Position",
                });
                rowPressed = rowPressed || row.pin_pressed();
                CHECK_FALSE(row.alt_pin_at().has_value());
            }
            const property_group group(section, "/material", {
              .label = "Material", .marks = {.pinnable = true, .pin = state}, .pinLabel = "Persist Material",
            });
            groupPressed = groupPressed || group.pin_pressed();
            groupOpen = group.open();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const auto pin_named = [&frame](std::string_view label) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::PIN_TOGGLE && frame.kit().record().text_of(item) == label) {
                    return item;
                }
            }
            FAIL("no pin of that name");
            return record_item{};
        };
        for (const pin_state pressable : {pin_state::PINNED, pin_state::PARTIAL}) {
            CAPTURE(to_string(pressable));
            state = pressable;
            (void) frame.frame(body);
            const record_item rowPin = pin_named("Persist Position");
            const record_item groupPin = pin_named("Persist Material");
            CHECK(rowPin.has(item_state_flags::INTERACTIVE));
            // A click on the row's pin, and on the group's, which does not toggle the group.
            rowPressed = false;
            click(frame, rowPin.bounds.centre(), body);
            CHECK(rowPressed);
            groupPressed = false;
            const bool wasOpen = groupOpen;
            click(frame, groupPin.bounds.centre(), body);
            CHECK(groupPressed);
            CHECK(groupOpen == wasOpen);
            // The keyboard's activation (Enter, Space) presses it too.
            rowPressed = false;
            ImGui::ActivateItemByID(rowPin.id);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(rowPressed);
        }
        // Covered: passive, never pressed by a click or an activation.
        state = pin_state::COVERED;
        (void) frame.frame(body);
        const record_item covered = pin_named("Persist Position");
        CHECK_FALSE(covered.has(item_state_flags::INTERACTIVE));
        rowPressed = false;
        click(frame, covered.bounds.centre(), body);
        ImGui::ActivateItemByID(covered.id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK_FALSE(rowPressed);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - a section's checkbox and pins show the hand, the forbidden sign disabled, "
      "the arrow covered") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        pin_state rowPin = pin_state::PINNED;
        bool disabled = false;
        bool cover = false;
        math::vec2 at(0.0f);
        const std::function<void()> body = [&] {
            {
                const disabled_scope off(disabled);
                property_grid grid("inspector");
                property_section section(grid, "transform", {
                  .title = "Transform", .checked = true, .checkLabel = "Enabled",
                  .marks = {.pinnable = true, .pin = pin_state::OFF}, .pinLabel = "Persist Transform",
                });
                const property_row row(section, "position", {
                  .label = "Position", .marks = {.pinnable = true, .pin = rowPin}, .pinLabel = "Persist Position",
                });
            }
            if (cover) {
                ImGui::SetNextWindowPos(ImVec2(at.x - 10.0f, at.y - 10.0f));
                ImGui::SetNextWindowSize(ImVec2(20.0f, 20.0f));
                const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                (void) ImGui::Begin("Cover", nullptr, flags);
                ImGui::End();
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const auto named = [&frame](widget_kind kind, std::string_view label) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == kind && frame.kit().record().text_of(item) == label) {
                    return item.bounds.centre();
                }
            }
            FAIL("no item of that name");
            return math::vec2(0.0f);
        };
        const math::vec2 check = named(widget_kind::CHECKBOX, "Enabled");
        const math::vec2 headerPin = named(widget_kind::PIN_TOGGLE, "Persist Transform");
        const math::vec2 statusPin = named(widget_kind::PIN_TOGGLE, "Persist Position");
        const math::vec2 title = frame.kit().record().find("transform")->bounds.min + math::vec2(60.0f, 10.0f);
        const auto pointer = [&](const math::vec2 &point) {
            at = point;
            frame.set_mouse(point, false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            return ImGui::GetMouseCursor();
        };
        for (const math::vec2 &point : {check, headerPin, statusPin}) {
            CHECK(pointer(point) == ImGuiMouseCursor_Hand);
        }
        // The header itself opens and closes the section, as a tree row does: the arrow.
        CHECK(pointer(title) == ImGuiMouseCursor_Arrow);
        // A row pin a wider pin covers never presses.
        rowPin = pin_state::COVERED;
        CHECK(pointer(statusPin) == ImGuiMouseCursor_Arrow);
        rowPin = pin_state::PINNED;
        disabled = true;
        for (const math::vec2 &point : {check, headerPin, statusPin}) {
            CHECK(pointer(point) == ImGuiMouseCursor_NotAllowed);
        }
        disabled = false;
        cover = true;
        for (const math::vec2 &point : {check, headerPin, statusPin}) {
            CHECK(pointer(point) == ImGuiMouseCursor_Arrow);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - Alt+click on a pinnable row reports pin_pressed and alt_pin_at, "
      "and its fields stay idle") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 2> MODES = {"Walk", "Run"};
        f64 speed = 4.0;
        bool flag = false;
        usize mode = 0;
        std::array<f32, 3> position = {1.0f, 2.0f, 3.0f};
        std::string texture = "crate";
        u32 pins = 0;
        std::optional<math::vec2> pinnedAt = std::nullopt;
        bool started = false;
        bool flagPressed = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            const auto count = [&](const property_row &row) {
                pins += row.pin_pressed() ? 1u : 0u;
                if (row.alt_pin_at().has_value()) {
                    pinnedAt = row.alt_pin_at();
                }
            };
            {
                const property_row row(section, "speed", {.label = "Speed", .marks = {.pinnable = true}});
                count(row);
                started = number_field("value", speed).started || started;
            }
            {
                const property_row row(section, "flag", {.label = "Flag", .marks = {.pinnable = true}});
                count(row);
                flagPressed = checkbox("value", {.checked = flag}) || flagPressed;
            }
            {
                const property_row row(section, "mode", {.label = "Mode", .marks = {.pinnable = true}});
                count(row);
                started = enum_field("value", mode, {.names = MODES}).started || started;
            }
            {
                const property_row row(section, "position", {.label = "Position", .marks = {.pinnable = true}});
                count(row);
                started = vector_field("value", position).started || started;
            }
            {
                const property_row row(section, "texture", {.label = "Texture", .marks = {.pinnable = true}});
                count(row);
                const theme_colour preview{0xd6, 0xdb, 0xe3, 0xff};
                const edit_result slot = asset_slot("value", texture, {.thumbnail = preview});
                started = slot.started || slot.changed || started;
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const auto expect_pinned_once = [&](const math::vec2 &at) {
            pins = 0;
            pinnedAt = std::nullopt;
            started = false;
            flagPressed = false;
            alt_click(frame, at, body);
            CHECK(pins == 1);
            REQUIRE(pinnedAt.has_value());
            // ImGui keeps the pointer on whole pixels.
            CHECK(*pinnedAt == math::vec2(std::floor(at.x), std::floor(at.y)));
            CHECK_FALSE(started);
            CHECK_FALSE(flagPressed);
            CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        };
        // On a number field, a checkbox, a dropdown, a vector's component, an asset slot's thumbnail and name, a label
        // and the status column.
        expect_pinned_once(CONJURE_REQUIRE_NOT_NULL(first_of(frame, widget_kind::NUMBER_FIELD)).bounds.centre());
        expect_pinned_once(CONJURE_REQUIRE_NOT_NULL(first_of(frame, widget_kind::CHECKBOX)).bounds.centre());
        expect_pinned_once(recorded(frame, "mode").bounds.centre() + math::vec2(80.0f, 0.0f));
        expect_pinned_once(CONJURE_REQUIRE_NOT_NULL(first_of(frame, widget_kind::VECTOR_FIELD)).bounds.centre());
        const record_item *slot = first_of(frame, widget_kind::ASSET_SLOT);
        REQUIRE(slot != nullptr);
        expect_pinned_once(slot->bounds.min + math::vec2(11.0f, 11.0f));
        expect_pinned_once(math::vec2(slot->bounds.max.x - 30.0f, slot->bounds.centre().y));
        expect_pinned_once(math::vec2(40.0f, recorded(frame, "flag").bounds.centre().y));
        expect_pinned_once(math::vec2(15.0f, recorded(frame, "speed").bounds.centre().y));
        CHECK(speed == 4.0);
        CHECK_FALSE(flag);
        CHECK(mode == 0);
        CHECK(position == std::array<f32, 3>{1.0f, 2.0f, 3.0f});
        CHECK(texture == "crate");
        // Without Alt the same click edits as ever: the checkbox presses, no pin.
        pins = 0;
        click(frame, first_of(frame, widget_kind::CHECKBOX)->bounds.centre(), body);
        CHECK(flagPressed);
        CHECK(pins == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row, property_group - #420 one that can be pinned offers its pin while the pointer is on it, "
      "and a click pins it") {
        offered_pin_bench bench;
        const f32 labelX = bench.labelX;
        CHECK(bench.pins_shown() == 0);
        for (const std::string_view row : {"speed", "name", "material"}) {
            CAPTURE(row);
            // On the label and on the values: the outline pin, faint, in the status column of this row alone.
            for (const f32 x : {40.0f, 200.0f}) {
                bench.point(bench.on(row, x));
                CHECK(bench.pins_shown() == 1);
                REQUIRE(bench.count_on(widget_kind::PIN_TOGGLE, row) == 1);
                const record_item *pin = first_of(bench.frame, widget_kind::PIN_TOGGLE);
                CHECK(pin->bounds.min.x == 10.0f);
                CHECK(pin->bounds.max.x == 21.0f);
                CHECK(pin->text == colour_token::FAINT);
                CHECK(pin->fill == colour_token::CLEAR);
                CHECK(pin->has(item_state_flags::INTERACTIVE));
                // Nothing moves, and the label does not read as pinned.
                CHECK(bench.labelX == labelX);
                CHECK(recorded(bench.frame, row).text == colour_token::MUTED);
            }
            // On the pin itself: muted, with the hand.
            bench.point(bench.column(row));
            REQUIRE(bench.pins_shown() == 1);
            CHECK(first_of(bench.frame, widget_kind::PIN_TOGGLE)->text == colour_token::MUTED);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
            // Held for several frames it stays, and the release presses it once.
            bench.point(bench.column(row), true, 5);
            CHECK(bench.pins_shown() == 1);
            CHECK(bench.speedPins + bench.namePins + bench.groupPins == 0);
            bench.point(bench.column(row));
            CHECK(bench.speedPins == (row == "speed" ? 1u : 0u));
            CHECK(bench.namePins == (row == "name" ? 1u : 0u));
            CHECK(bench.groupPins == (row == "material" ? 1u : 0u));
            CHECK_FALSE(bench.altPin);
            CHECK_FALSE(bench.groupOpen);
            CHECK(bench.speed == 4.0);
            bench.speedPins = 0;
            bench.namePins = 0;
            bench.groupPins = 0;
        }
        // Not on a row that cannot be pinned, nor once the pointer is gone.
        bench.point(bench.on("fixed", 40.0f));
        CHECK(bench.pins_shown() == 0);
        bench.point(math::vec2(-1000.0f, -1000.0f));
        CHECK(bench.pins_shown() == 0);
    }

    TEST_CASE("property_row - #420 the offered pin stands for the change dot, which the section's header never takes "
      "over, and its tooltip says both") {
        offered_pin_bench bench;
        CHECK(bench.count_on(widget_kind::DOT, "speed") == 1);
        CHECK(bench.count_on(widget_kind::DOT, "mover") == 0);
        for (const f32 x : {40.0f, 15.0f}) {
            bench.point(bench.on("speed", x), false, 1);
            for (u32 index = 0; index < 3; ++index) {
                CHECK(bench.count_on(widget_kind::DOT, "speed") == 0);
                CHECK(bench.count_on(widget_kind::DOT, "mover") == 0);
                CHECK(bench.count_on(widget_kind::PIN_TOGGLE, "speed") == 1);
                bench.draw(1);
            }
        }
        // Resting on the pin: what a click does, then what the dot would say, each a line of its own.
        bench.draw(40);
        CHECK(with_text(bench.frame, "Pin this value\nChanged during play") != nullptr);
        bench.point(math::vec2(-1000.0f, -1000.0f));
        CHECK(bench.count_on(widget_kind::DOT, "speed") == 1);
        CHECK(bench.count_on(widget_kind::DOT, "mover") == 0);
    }

    TEST_CASE("property_row - #420 no pin is offered during a drag, under a window, disabled, or for a press that "
      "leaves it") {
        offered_pin_bench bench;
        // A number dragged across the rows below it.
        const math::vec2 field = first_of(bench.frame, widget_kind::NUMBER_FIELD)->bounds.centre();
        bench.point(field);
        bench.point(field, true);
        bench.point(field + math::vec2(12.0f, 0.0f), true);
        bench.point(bench.on("name", 200.0f), true, 3);
        CHECK(bench.speed != 4.0);
        CHECK(bench.pins_shown() == 0);
        bench.point(bench.on("name", 200.0f));
        CHECK(bench.count_on(widget_kind::PIN_TOGGLE, "name") == 1);
        // A press on the pin that is let go outside the row pins nothing.
        bench.point(bench.column("name"));
        bench.point(bench.column("name"), true);
        bench.point(bench.on("fixed", 200.0f), true, 3);
        bench.point(bench.on("fixed", 200.0f));
        CHECK(bench.namePins == 0);
        CHECK(bench.pins_shown() == 0);
        // Something over the row.
        const math::vec2 at = bench.on("name", 40.0f);
        bench.cover = rect{at - math::vec2(10.0f, 10.0f), at + math::vec2(10.0f, 10.0f)};
        bench.point(at, false, 3);
        CHECK(bench.pins_shown() == 0);
        bench.cover = {};
        bench.point(at, false, 3);
        CHECK(bench.pins_shown() == 1);
        // Disabled: it takes no input at all.
        bench.disabled = true;
        bench.draw(2);
        CHECK(bench.pins_shown() == 0);
    }

    TEST_CASE("property_row - #420 while a text is typed one click on another row's offered pin still pins") {
        offered_pin_bench bench;
        const auto &text = CONJURE_REQUIRE_NOT_NULL(first_of(bench.frame, widget_kind::TEXT_FIELD));
        const math::vec2 field = text.bounds.centre();
        // The rows before and after the field in the draw order: "speed" and the group.
        for (const std::string_view row : {"speed", "material"}) {
            CAPTURE(row);
            bench.point(field);
            bench.point(field, true, 1);
            bench.point(field);
            REQUIRE(ImGui::GetCurrentContext()->ActiveId != 0);
            bench.point(bench.column(row));
            CHECK(bench.count_on(widget_kind::PIN_TOGGLE, row) == 1);
            bench.point(bench.column(row), true, 3);
            bench.point(bench.column(row));
            CHECK(bench.speedPins == (row == "speed" ? 1u : 0u));
            CHECK(bench.groupPins == (row == "material" ? 1u : 0u));
            bench.speedPins = 0;
            bench.groupPins = 0;
            // Longer than ImGui's double-click time.
            bench.draw(25);
        }
    }

    TEST_CASE("property_row - #420 the keyboard never stops on an offered pin") {
        offered_pin_bench bench;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bench.point(bench.on("speed", 40.0f));
        REQUIRE(bench.count_on(widget_kind::PIN_TOGGLE, "speed") == 1);
        const u32 pin = first_of(bench.frame, widget_kind::PIN_TOGGLE)->id;
        REQUIRE(pin != 0);
        for (u32 index = 0; index < 12; ++index) {
            press_key(bench.frame, ImGuiKey_Tab, [&bench] { bench.body(); });
            CHECK(ImGui::GetCurrentContext()->NavId != pin);
        }
    }

    TEST_CASE("property_row - Alt+click on a row that is not pinnable is an ordinary click") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool pinned = false;
        bool altAt = false;
        bool flagPressed = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector", {.pinColumn = false});
            property_section section(grid, "mover", {.title = "Mover"});
            const property_row row(section, "flag", {.label = "Flag"});
            pinned = pinned || row.pin_pressed();
            altAt = altAt || row.alt_pin_at().has_value();
            flagPressed = checkbox("value", {.checked = false}) || flagPressed;
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        alt_click(frame, first_of(frame, widget_kind::CHECKBOX)->bounds.centre(), body);
        CHECK(flagPressed);
        CHECK_FALSE(pinned);
        CHECK_FALSE(altAt);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_group - Alt+click on a pinnable group row reports pin_pressed") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool pinnable = true;
        u32 pins = 0;
        std::optional<math::vec2> pinnedAt = std::nullopt;
        bool open = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "sprite", {.title = "Sprite"});
            const property_group group(section, "/material", {
              .label = "Material", .detail = "2 fields", .marks = {.pinnable = pinnable},
            });
            pins += group.pin_pressed() ? 1u : 0u;
            if (group.alt_pin_at().has_value()) {
                pinnedAt = group.alt_pin_at();
            }
            open = group.open();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK_FALSE(open);
        const math::vec2 at = recorded(frame, "/material").bounds.centre();
        alt_click(frame, at, body);
        CHECK(pins == 1);
        REQUIRE(pinnedAt.has_value());
        CHECK(*pinnedAt == math::vec2(std::floor(at.x), std::floor(at.y)));
        // The claim keeps the click from the group's own row: it stays closed.
        CHECK_FALSE(open);
        // Not pinnable: an ordinary click, which opens it.
        pinnable = false;
        pins = 0;
        alt_click(frame, at, body);
        CHECK(pins == 0);
        CHECK(open);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row, property_group - #430 Shift+click asks to paste and Shift+right click to copy, once, and "
      "no value acts") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 2> MODES = {"Walk", "Run"};
        bool valueClicks = true;
        f64 speed = 4.0;
        usize mode = 0;
        bool flag = false;
        u32 pastes = 0;
        u32 copies = 0;
        u32 menus = 0;
        bool acted = false;
        bool open = false;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            const auto count = [&](const auto &row) {
                pastes += row.paste_requested() ? 1u : 0u;
                copies += row.copy_requested() ? 1u : 0u;
                menus += row.menu_requested() ? 1u : 0u;
            };
            {
                const property_row row(section, "speed", {.label = "Speed", .valueClicks = valueClicks});
                const edit_result edit = number_field("value", speed);
                acted = acted || edit.changed;
                count(row);
            }
            {
                const property_row row(section, "flag", {.label = "Flag", .valueClicks = valueClicks});
                acted = checkbox("value", {.checked = flag}) || acted;
                count(row);
            }
            {
                const property_row row(section, "mode", {.label = "Mode", .valueClicks = valueClicks});
                acted = enum_field("value", mode, {.names = MODES}).started || acted;
                count(row);
            }
            {
                const property_group group(section, "/material", {.label = "Material", .valueClicks = valueClicks});
                open = group.open();
                count(group);
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const math::vec2 number = CONJURE_REQUIRE_NOT_NULL(first_of(frame, widget_kind::NUMBER_FIELD)).bounds.centre();
        const math::vec2 box = CONJURE_REQUIRE_NOT_NULL(first_of(frame, widget_kind::CHECKBOX)).bounds.centre();
        const std::array<math::vec2, 5> places = {
          number,
          math::vec2(recorded(frame, "speed").bounds.min.x + 40.0f, number.y),
          box,
          first_of(frame, widget_kind::DROPDOWN)->bounds.centre(),
          recorded(frame, "/material").bounds.centre(),
        };
        for (const math::vec2 &at : places) {
            CAPTURE(at.x);
            CAPTURE(at.y);
            pastes = 0;
            copies = 0;
            menus = 0;
            shift_click(frame, at, ImGuiMouseButton_Left, body);
            CHECK(pastes == 1);
            CHECK(copies == 0);
            shift_click(frame, at, ImGuiMouseButton_Right, body);
            CHECK(pastes == 1);
            CHECK(copies == 1);
            CHECK(menus == 0);
            CHECK_FALSE(acted);
            CHECK_FALSE(open);
            CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
            CHECK_FALSE(ImGui::GetIO().WantTextInput);
        }
        // Twice quickly is two pastes, not the double click that types.
        pastes = 0;
        shift_click(frame, number, ImGuiMouseButton_Left, body);
        shift_click(frame, number, ImGuiMouseButton_Left, body);
        CHECK(pastes == 2);
        CHECK_FALSE(ImGui::GetIO().WantTextInput);
        // A press that moves away from the label is no click.
        pastes = 0;
        shift_click(frame, places[1], ImGuiMouseButton_Left, body, 30.0f);
        CHECK(pastes == 0);
        // Where the row does not ask for them, the clicks are the value's and the menu's.
        valueClicks = false;
        menus = 0;
        copies = 0;
        shift_click(frame, box, ImGuiMouseButton_Left, body);
        CHECK(pastes == 0);
        CHECK(acted);
        shift_click(frame, box, ImGuiMouseButton_Right, body);
        CHECK(copies == 0);
        CHECK(menus == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - #430 a drag with Shift held scrubs a number ten times as fast and pastes nothing") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        bool valueClicks = false;
        f64 speed = 0.0;
        u32 pastes = 0;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            const property_row row(section, "speed", {.label = "Speed", .valueClicks = valueClicks});
            (void) number_field("value", speed);
            pastes += row.paste_requested() ? 1u : 0u;
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const math::vec2 at = first_of(frame, widget_kind::NUMBER_FIELD)->bounds.centre();
        shift_click(frame, at, ImGuiMouseButton_Left, body, 30.0f);
        const f64 plain = speed;
        CHECK(plain > 0.0);
        speed = 0.0;
        // Long enough for the next press not to be the first one's double click.
        for (int rest = 0; rest < 30; ++rest) {
            (void) frame.frame(body);
        }
        valueClicks = true;
        shift_click(frame, at, ImGuiMouseButton_Left, body, 30.0f);
        CHECK(speed == doctest::Approx(plain));
        CHECK(pastes == 0);
        CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - #430 in the field being typed in Shift+click is the text's, a right click the menu's") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string title = "Swing";
        u32 pastes = 0;
        u32 copies = 0;
        u32 menus = 0;
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "mover", {.title = "Mover"});
            const property_row row(section, "title", {.label = "Title", .valueClicks = true});
            (void) text_field("value", title);
            pastes += row.paste_requested() ? 1u : 0u;
            copies += row.copy_requested() ? 1u : 0u;
            menus += row.menu_requested() ? 1u : 0u;
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const record_item field = *first_of(frame, widget_kind::TEXT_FIELD);
        ImGui::ActivateItemByID(field.id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetIO().WantTextInput);
        shift_click(frame, field.bounds.centre(), ImGuiMouseButton_Left, body);
        CHECK(pastes == 0);
        CHECK(ImGui::GetIO().WantTextInput);
        shift_click(frame, field.bounds.centre(), ImGuiMouseButton_Right, body);
        CHECK(copies == 0);
        CHECK(menus == 1);
        // Beside the field the row has them.
        const math::vec2 label(recorded(frame, "title").bounds.min.x + 40.0f, field.bounds.centre().y);
        shift_click(frame, label, ImGuiMouseButton_Right, body);
        CHECK(copies == 1);
        shift_click(frame, label, ImGuiMouseButton_Left, body);
        CHECK(pastes == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - an Alt+click leaves the menu bar unfocused after Alt is released") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bool pinnable = true;
        u32 pins = 0;
        ImGuiWindow *host = nullptr;
        const std::function<void()> body = [&] {
            // A window with a menu bar (a button on its menu layer), and the rows in its body.
            if (ImGui::BeginChild("host", ImVec2(INSPECTOR, 300.0f), ImGuiChildFlags_None, ImGuiWindowFlags_MenuBar)) {
                host = ImGui::GetCurrentWindow();
                if (ImGui::BeginMenuBar()) {
                    (void) button("file", {.label = "File"});
                    ImGui::EndMenuBar();
                }
                property_grid grid("inspector");
                property_section section(grid, "mover", {.title = "Mover"});
                const property_row row(section, "flag", {.label = "Flag", .marks = {.pinnable = pinnable}});
                pins += row.pin_pressed() ? 1u : 0u;
                (void) checkbox("value", {.checked = false});
            }
            ImGui::EndChild();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const math::vec2 label(40.0f, recorded(frame, "flag").bounds.centre().y);
        // A click puts the keyboard in the host; an Alt tap alone then moves it to the menu layer, and back.
        click(frame, first_of(frame, widget_kind::CHECKBOX)->bounds.centre(), body);
        REQUIRE(ImGui::GetCurrentContext()->NavWindow == host);
        press_key(frame, ImGuiKey_LeftAlt, body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetCurrentContext()->NavLayer == ImGuiNavLayer_Menu);
        press_key(frame, ImGuiKey_LeftAlt, body);
        (void) frame.frame(body);
        REQUIRE(ImGui::GetCurrentContext()->NavLayer == ImGuiNavLayer_Main);
        // Alt held around a click on a row: the keyboard stays in the body, pinnable or not.
        for (const bool each : {true, false}) {
            CAPTURE(each);
            pinnable = each;
            pins = 0;
            alt_click(frame, label, body);
            CHECK(pins == (each ? 1u : 0u));
            CHECK(ImGui::GetCurrentContext()->NavLayer == ImGuiNavLayer_Main);
            CHECK(ImGui::GetCurrentContext()->NavWindow == host);
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("property_row - Alt+click on the third line of a multi-line row pins it, "
      "and no field reacts on the release") {
        kit_test::kit_test_frame frame(math::vec2(INSPECTOR, 400.0f));
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<std::array<f32, 3>, 3> lines = {{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
        bool flag = false;
        u32 pins = 0;
        bool started = false;
        bool flagPressed = false;
        std::string fresh = {};
        u32 freshPins = 0;
        rect third = {};
        const std::function<void()> body = [&] {
            property_grid grid("inspector");
            property_section section(grid, "transform", {.title = "Transform"});
            {
                // The three-line TRANSFORM row: a vector on each line, and a checkbox after the third.
                const property_row row(section, "trs", {.label = "Transform", .marks = {.pinnable = true}, .lines = 3});
                pins += row.pin_pressed() ? 1u : 0u;
                for (u32 index = 0; index < 3; ++index) {
                    const id_scope ids(index);
                    rect area = row.line(index);
                    area.max.x -= 30.0f;
                    started = vector_field("value", lines[index], {}, area).started || started;
                }
                third = row.line(2);
                const rect box =
                  rect::at(math::vec2(third.max.x - 20.0f, third.min.y + 4.0f), math::vec2(14.0f, 14.0f));
                flagPressed = checkbox("flag", {.checked = flag}, box) || flagPressed;
            }
            if (!fresh.empty()) {
                // A row in its first frame: only its first line counts, as no rectangle of it was kept yet.
                const property_row row(section, fresh, {.label = "Fresh", .marks = {.pinnable = true}, .lines = 3});
                freshPins += row.pin_pressed() ? 1u : 0u;
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        // On the third line's vector, and on its checkbox: pinned, no edit, no toggle on the release.
        for (const math::vec2 at : {third.centre() - math::vec2(40.0f, 0.0f), third.max - math::vec2(13.0f, 11.0f)}) {
            CAPTURE(at.x);
            pins = 0;
            started = false;
            flagPressed = false;
            alt_click(frame, at, body);
            CHECK(pins == 1);
            CHECK_FALSE(started);
            CHECK_FALSE(flagPressed);
            CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
        }
        CHECK(lines[2] == std::array<f32, 3>{1.0f, 1.0f, 1.0f});
        CHECK_FALSE(flag);

        // A row that first shows in the frame of the click: its first line is hit, its third is not yet.
        const f32 below = recorded(frame, "trs").bounds.max.y + 5.0f;
        const auto click_fresh = [&](std::string_view key, f32 y) {
            fresh.clear();
            freshPins = 0;
            const math::vec2 at(150.0f, y);
            frame.set_mouse(at, false);
            kit_test::key(ImGuiMod_Alt, true);
            (void) frame.frame(body);
            fresh = key;
            frame.set_mouse(at, true);
            (void) frame.frame(body);
            frame.set_mouse(at, false);
            (void) frame.frame(body);
            kit_test::key(ImGuiMod_Alt, false);
            (void) frame.frame(body);
            return freshPins;
        };
        CHECK(click_fresh("fresh_first", below + 11.0f) == 1);
        CHECK(click_fresh("fresh_third", below + 22.0f * 2.0f + 5.0f * 2.0f + 11.0f) == 0);
        frame.kit().set_metrics(nullptr);
    }
}

// C1 round 5, the owner's divider look (#327). His words on the round 4 pictures: "Keep the line using the dark accent
// colour, I don't like the changing hovered or clicked. I think width should be per component, a single line running
// from the header bar to the bottom of it's panel, so you can then resize individual components rather than the whole
// inspector. It must not cross headings like the mock-up shows." So in a resizable grid each open section (a component)
// has its own label width and its own line: line2 at rest, under the pointer and while dragged, from just below its
// header to its bottom, never in a header; a drag from any part of it moves that section's rows only. A full-width
// note's box covers the line. Round 4's one line through every section, faint hovered and accent dragged, is gone.

namespace {
    constexpr std::array<f32, 2> DIVIDER_SCALES = {1.0f, 1.5f};

    /// <summary>
    /// A section as the last frame laid it out: its header, its bottom (the next section's line above, or its last
    /// line and the bottom padding), its first row's slots, its label width and every row's values' left edge.
    /// </summary>
    struct divider_span {
        rect header = {};
        f32 bottom = 0.0f;
        property_row_slots slots = {};
        f32 labelWidth = 0.0f;
        std::vector<f32> valuesLeft = {};
    };

    /// <summary>
    /// The pixels of the line between sections at the kit's scale.
    /// </summary>
    [[nodiscard]] f32 rule_px() {
        return require_kit().tokens().px(metric::LINE_WIDTH);
    }

    /// <summary>
    /// A section's bottom padding (10 at 100 %) at the kit's scale.
    /// </summary>
    [[nodiscard]] f32 bottom_padding_px() {
        return std::round(10.0f * require_kit().tokens().scale);
    }

    /// <summary>
    /// The x of a section's divider line: half of GAP_ROW after its first row's label, whole pixels (#419).
    /// </summary>
    [[nodiscard]] f32 line_x(const property_row_slots &slots) {
        return std::floor(slots.label.max.x + require_kit().tokens().px(metric::GAP_ROW) * 0.5f);
    }

    /// <summary>
    /// An Inspector-like grid of three sections: Transform (a row, an open group and a two-line row), a collapsed
    /// section, and Mover (a pinnable row with a number field, then a last row), with what the last frame laid out.
    /// </summary>
    struct divider_grid {
        f32 width = INSPECTOR;
        f64 speed = 4.0;
        u32 pins = 0;
        bool closedOpen = false;
        f32 labelWidth = 0.0f;                  // the grid's default
        rect first = {};
        rect scaleRow = {};
        rect speedRow = {};
        rect last = {};
        rect closedHeader = {};
        property_row_slots speedSlots = {};
        property_row_slots lastSlots = {};
        divider_span transform = {};
        divider_span mover = {};
        std::vector<rect> labels = {};          // every row's label slot

        void draw() {
            transform.valuesLeft.clear();
            mover.valuesLeft.clear();
            labels.clear();
            property_grid grid("inspector", {.width = width, .resizable = true});
            labelWidth = grid.label_width();
            const auto note = [this](divider_span &span, const property_row &row) {
                span.valuesLeft.push_back(row.values().min.x);
                labels.push_back(row.slots().label);
                pins += row.pin_pressed() ? 1u : 0u;
            };
            {
                property_section section(grid, "transform", {.title = "Transform"});
                transform.header = section.header();
                transform.labelWidth = section.label_width();
                {
                    const property_row row(section, "position", {.label = "Position"});
                    first = row.bounds();
                    transform.slots = row.slots();
                    note(transform, row);
                }
                const property_group group(section, "extra", {.label = "Extra", .defaultOpen = true});
                const property_row row(section, "scale", {.label = "Scale", .lines = 2});
                scaleRow = row.bounds();
                note(transform, row);
            }
            {
                const property_section closed(grid, "closed", {.title = "Closed", .defaultOpen = false});
                closedHeader = closed.header();
                closedOpen = closed.open();
            }
            transform.bottom = closedHeader.min.y - rule_px();
            property_section section(grid, "mover", {.title = "Mover"});
            mover.header = section.header();
            mover.labelWidth = section.label_width();
            {
                const property_row row(section, "speed", {.label = "Speed", .marks = {.pinnable = true}});
                speedRow = row.bounds();
                speedSlots = row.slots();
                mover.slots = row.slots();
                note(mover, row);
                (void) number_field("value", speed);
            }
            const property_row row(section, "last", {.label = "Last"});
            last = row.bounds();
            lastSlots = row.slots();
            note(mover, row);
            mover.bottom = last.max.y + bottom_padding_px();
        }
    };

    /// <summary>
    /// The runs of 'token' a frame drew down the label gap of 'slots' that reach into (top, bottom).
    /// </summary>
    [[nodiscard]] std::vector<rect> gap_runs(
      kit_test::kit_test_frame &frame,
      const ImGuiWindow *window,
      colour_token token,
      const property_row_slots &slots,
      f32 top = -FLT_MAX,
      f32 bottom = FLT_MAX
    ) {
        std::vector<rect> runs = editor_test::drawn_runs(
          kit_test::window_draw_list(window),
          colour_of(frame, token),
          slots.label.max.x,
          slots.values.min.x
        );
        std::erase_if(runs, [top, bottom](const rect &run) {
            return !(run.max.y > top && run.min.y < bottom);
        });
        return runs;
    }

    /// <summary>
    /// How many runs of line2, faint or accent a frame drew down the label gap of 'slots' into 'area' (a run that
    /// ends where the area starts is not in it).
    /// </summary>
    [[nodiscard]] usize lines_in(
      kit_test::kit_test_frame &frame,
      const ImGuiWindow *window,
      const property_row_slots &slots,
      const rect &area
    ) {
        usize count = 0;
        for (const colour_token token : {colour_token::LINE2, colour_token::FAINT, colour_token::ACCENT}) {
            count += gap_runs(frame, window, token, slots, area.min.y, area.max.y).size();
        }
        return count;
    }

    /// <summary>
    /// Checks that a frame drew 'span' one line2 line from just below its header to its bottom, LINE_WIDTH wide, where
    /// line_x() says in its label gap, and nothing in faint or accent there.
    /// </summary>
    void check_section_line(kit_test::kit_test_frame &frame, const ImGuiWindow *window, const divider_span &span) {
        const std::vector<rect> runs =
          gap_runs(frame, window, colour_token::LINE2, span.slots, span.header.min.y, span.bottom + 0.5f);
        REQUIRE(runs.size() == 1);
        const rect &run = runs.front();
        CHECK(run.min.y == span.header.max.y);
        CHECK(run.max.y == span.bottom);
        CHECK(run.width() == rule_px());
        CHECK(run.min.x == line_x(span.slots));
        CHECK(gap_runs(frame, window, colour_token::FAINT, span.slots).empty());
        CHECK(gap_runs(frame, window, colour_token::ACCENT, span.slots).empty());
    }

    /// <summary>
    /// The pointer over 'from' for two frames, held there for a frame, moved by 'by' held for two, then let go there
    /// for two: a drag.
    /// </summary>
    void drag_by(
      kit_test::kit_test_frame &frame,
      const math::vec2 &from,
      const math::vec2 &by,
      const std::function<void()> &body
    ) {
        frame.set_mouse(from, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
        frame.set_mouse(from, true);
        (void) frame.frame(body);
        frame.set_mouse(from + by, true);
        (void) frame.frame(body);
        (void) frame.frame(body);
        frame.set_mouse(from + by, false);
        (void) frame.frame(body);
        (void) frame.frame(body);
    }

    /// <summary>
    /// A section's strip under the pointer, or nullptr when none was submitted.
    /// </summary>
    [[nodiscard]] const record_item *grip_strip(kit_test::kit_test_frame &frame) {
        return frame.kit().record().find("#label_grip");
    }
}

TEST_SUITE("editor/kit/containers") {
    TEST_CASE("property_section - each open section has one line from below its header to its bottom, none in a "
      "header or a collapsed section") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const auto body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            const ImGuiWindow *rest = frame.frame(body);
            REQUIRE_FALSE(grid.closedOpen);
            // At rest every section has the grid's default, so both lines lie at one x: exactly two line2 runs down
            // that gap, Transform's and Mover's, and none in a header or the collapsed section.
            CHECK(grid.transform.labelWidth == grid.labelWidth);
            CHECK(grid.mover.labelWidth == grid.labelWidth);
            CHECK(gap_runs(frame, rest, colour_token::LINE2, grid.transform.slots).size() == 2);
            check_section_line(frame, rest, grid.transform);
            check_section_line(frame, rest, grid.mover);
            CHECK(grid.transform.bottom == grid.scaleRow.max.y + bottom_padding_px());
            for (const rect &header : {grid.transform.header, grid.closedHeader, grid.mover.header}) {
                CHECK(lines_in(frame, rest, grid.transform.slots, header) == 0);
            }
            // The line runs in every row's gap, never into a label or the values.
            const f32 lineLeft = line_x(grid.transform.slots);
            const f32 lineRight = lineLeft + rule_px();
            for (const property_row_slots &slots : {grid.transform.slots, grid.speedSlots, grid.lastSlots}) {
                CHECK(lineLeft >= slots.label.max.x);
                CHECK(lineRight <= slots.values.min.x);
            }
            for (const rect &label : grid.labels) {
                CHECK(label.max.x <= lineLeft);
            }
            for (const divider_span *span : {&grid.transform, &grid.mover}) {
                for (const f32 left : span->valuesLeft) {
                    CHECK(left >= lineRight);
                }
            }
        }
    }

    TEST_CASE("property_section - a persist scope seeds the width from the width store, which hears of it once at the "
              "release and at a reset, at 100 % (#352)") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 400.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            std::vector<std::pair<std::string, std::optional<f32>>> told = {};
            frame.kit().set_widths({
              .find = [](std::string_view key) {
                  return key == "inspector:Transform" ? std::optional<f32>(100.0f) : std::nullopt;
              },
              .remember = [&told](std::string_view key, std::optional<f32> width) {
                  CHECK((!width.has_value() || !ImGui::IsMouseDown(ImGuiMouseButton_Left)));  // never during a drag
                  told.emplace_back(key, width);
              },
            });
            property_row_slots slots = {};
            const std::function<void()> body = [&] {
                property_grid grid("grid", {.width = INSPECTOR * scale, .resizable = true, .persistScope = "inspector"}
                );
                property_section section(grid, "transform", {.title = "Transform", .widthKey = "Transform"});
                slots = property_row(section, "position", {.label = "Position"}).slots();
            };
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(slots.label.width() == doctest::Approx(100.0f * scale));
            const math::vec2 from((slots.label.max.x + slots.values.min.x) * 0.5f, slots.label.centre().y);
            const math::vec2 to = from + math::vec2(20.0f, 0.0f);       // a 340 px grid's labels go up to 124 (#419)
            drag_by(frame, from, to - from, body);
            CHECK(slots.label.width() == doctest::Approx(100.0f * scale + 20.0f));
            REQUIRE(told.size() == 1);
            CHECK(told[0].first == "inspector:Transform");
            CHECK(told[0].second.value_or(0.0f) == doctest::Approx(100.0f + 20.0f / scale));
            // A double click puts the grid's width back and the store forgets the key; its clicks tell nothing more.
            click(frame, to, body);
            click(frame, to, body);
            CHECK(slots.label.width() == doctest::Approx(78.0f * scale));
            REQUIRE(told.size() == 2);
            CHECK(told[1] == std::pair<std::string, std::optional<f32>>("inspector:Transform", std::nullopt));
        }
    }

    TEST_CASE("property_section - #419 the values of every kind of row have PAD_CONTROL on both sides, at the default "
      "width and a stored one") {
        for (const f32 scale : DIVIDER_SCALES) {
            for (const std::optional<f32> stored : {std::optional<f32>(), std::optional<f32>(100.0f)}) {
                CAPTURE(scale);
                CAPTURE(stored.value_or(0.0f));
                kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
                const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
                frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
                CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), scale, folders));
                frame.kit().set_widths({
                  .find = [stored](std::string_view) { return stored; },
                  .remember = [](std::string_view, std::optional<f32>) {},
                });
                property_row_slots slots = {};
                rect group = {};
                f32 right = 0.0f;
                std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
                std::string text = "cell_open";
                f64 number = 2.0;
                const std::function<void()> body = [&] {
                    const property_grid_props props = {
                      .width = INSPECTOR * scale, .resizable = true, .persistScope = "inspector",
                    };
                    property_grid grid("grid", props);
                    right = grid.left() + grid.width();
                    property_section section(grid, "all", {.title = "All"});
                    {
                        const property_row row(section, "vector", {.label = "Vector"});
                        slots = row.slots();
                        (void) vector_field("position", position);
                    }
                    {
                        const property_row row(section, "text", {.label = "Text"});
                        (void) text_field("text", text);
                    }
                    {
                        const property_row row(section, "number", {.label = "Number"});
                        (void) number_field("number", number);
                    }
                    const property_group items(section, "items", {.label = "Items", .detail = "3 items"});
                };
                (void) frame.frame(body);
                const ImGuiWindow *window = frame.frame(body);
                const f32 padding = frame.kit().tokens().px(metric::PAD_CONTROL);
                CHECK(slots.label.width() == doctest::Approx(stored.value_or(78.0f) * scale));
                // The drawn line, not only the slots: as much room right of it as right of the values.
                const std::vector<rect> lines = gap_runs(frame, window, colour_token::LINE2, slots);
                REQUIRE(lines.size() == 1);
                CHECK(slots.values.min.x - lines.front().max.x == padding);
                CHECK(right - slots.values.max.x == padding);
                // Every kind of field starts and ends there.
                CHECK(first_of(frame, widget_kind::VECTOR_FIELD)->bounds.min.x == slots.values.min.x);
                CHECK(first_of(frame, widget_kind::VECTOR_FIELD)->bounds.max.x == slots.values.max.x);
                for (const std::string_view key : {std::string_view("##text"), std::string_view("##number")}) {
                    CAPTURE(key);
                    CHECK(recorded(frame, key).bounds.min.x == slots.values.min.x);
                    CHECK(recorded(frame, key).bounds.max.x == slots.values.max.x);
                }
                // So does a group's detail, bare text in the same slot.
                group = recorded(frame, "items").bounds;
                const rect after{math::vec2(lines.front().max.x, group.min.y), group.max};
                const rect detail =
                  bounds_in(kit_test::window_draw_list(window), colour_of(frame, colour_token::MUTED), after);
                REQUIRE_FALSE(detail.empty());
                CHECK(detail.min.x >= slots.values.min.x - 1.0f);
                CHECK(detail.min.x <= slots.values.min.x + 3.0f * scale);
            }
        }
    }

    TEST_CASE("property_section - #419 a stored width the panel has no room for is shown narrower and kept") {
        kit_test::kit_test_frame frame(math::vec2(500.0f, 400.0f));
        usize told = 0;
        frame.kit().set_widths({
          .find = [](std::string_view) { return std::optional<f32>(132.0f); },
          .remember = [&told](std::string_view, std::optional<f32>) { ++told; },
        });
        property_row_slots slots = {};
        f32 width = INSPECTOR;
        const std::function<void()> body = [&] {
            property_grid grid("grid", {.width = width, .resizable = true, .persistScope = "inspector"});
            property_section section(grid, "transform", {.title = "Transform"});
            slots = property_row(section, "position", {.label = "Position"}).slots();
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CHECK(slots.label.width() == 124.0f);
        CHECK(slots.values.width() == 165.0f);
        width = 500.0f;
        (void) frame.frame(body);
        CHECK(slots.label.width() == 132.0f);
        CHECK(told == 0);
    }

    TEST_CASE("property_section - the pointer anywhere along a section's line shows the resize pointer, the line stays "
      "line2") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const auto body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 x = (grid.transform.slots.label.max.x + grid.transform.slots.values.min.x) * 0.5f;
            struct place {
                std::string_view name;
                const divider_span *span;
                f32 y;
            };
            const f32 transformTop = (grid.transform.header.max.y + grid.first.min.y) * 0.5f;
            const f32 moverTop = (grid.mover.header.max.y + grid.speedRow.min.y) * 0.5f;
            const std::array<place, 6> places = {
                place{"first row", &grid.transform, grid.first.centre().y},
                place{"Transform's top padding", &grid.transform, transformTop},
                place{"Mover's top padding", &grid.mover, moverTop},
                place{"gap between rows", &grid.mover, (grid.speedRow.max.y + grid.last.min.y) * 0.5f},
                place{"last row", &grid.mover, grid.last.centre().y},
                place{"Mover's bottom padding", &grid.mover, (grid.last.max.y + grid.mover.bottom) * 0.5f},
            };
            for (const place &at : places) {
                CAPTURE(at.name);
                frame.set_mouse(math::vec2(x, at.y), false);
                (void) frame.frame(body);
                const ImGuiWindow *hover = frame.frame(body);
                CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
                check_section_line(frame, hover, grid.transform);
                check_section_line(frame, hover, grid.mover);
                // The strip under the pointer is that section's line, from below its header to its bottom: hovered,
                // its line recorded line2.
                const record_item *strip = grip_strip(frame);
                REQUIRE(strip != nullptr);
                CHECK(strip->has(item_state_flags::HOVERED));
                CHECK(strip->line == colour_token::LINE2);
                CHECK(strip->bounds == rect{
                  math::vec2(at.span->slots.label.max.x, at.span->header.max.y),
                  math::vec2(at.span->slots.values.min.x, at.span->bottom),
                });
            }
            // On a header, open or collapsed, the gap's x is the header's: no resize pointer and no strip.
            for (const rect &header : {grid.transform.header, grid.closedHeader, grid.mover.header}) {
                CAPTURE(header.min.y);
                frame.set_mouse(math::vec2(x, header.centre().y), false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(ImGui::GetMouseCursor() != ImGuiMouseCursor_ResizeEW);
                CHECK(grip_strip(frame) == nullptr);
            }
        }
    }

    TEST_CASE("property_section - a drag from any part of a section's line moves that section's rows only, line2 while "
      "dragged") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const std::function<void()> body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 base = grid.labelWidth;
            REQUIRE(base == frame.kit().tokens().px(metric::LABEL_WIDTH));
            const f32 transformValues = grid.transform.valuesLeft.front();
            const f32 moverValues = grid.mover.valuesLeft.front();
            const f32 x = (grid.transform.slots.label.max.x + grid.transform.slots.values.min.x) * 0.5f;
            const f32 by = 30.0f;
            const f32 moverTop = (grid.mover.header.max.y + grid.speedRow.min.y) * 0.5f;
            const std::array<std::pair<std::string_view, f32>, 3> places = {
                std::pair{std::string_view("Mover's top padding"), moverTop},
                std::pair{std::string_view("speed row"), grid.speedRow.centre().y},
                std::pair{std::string_view("last row"), grid.last.centre().y},
            };
            for (const auto &[name, y] : places) {
                CAPTURE(name);
                const math::vec2 from(x, y);
                frame.set_mouse(from, false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                frame.set_mouse(from, true);
                (void) frame.frame(body);
                frame.set_mouse(from + math::vec2(by, 0.0f), true);
                (void) frame.frame(body);
                const ImGuiWindow *held = frame.frame(body);
                // Mover's rows take the new width; Transform's keep theirs.
                CHECK(grid.mover.labelWidth == base + by);
                CHECK(grid.transform.labelWidth == base);
                for (const f32 left : grid.mover.valuesLeft) {
                    CHECK(left == moverValues + by);
                }
                for (const f32 left : grid.transform.valuesLeft) {
                    CHECK(left == transformValues);
                }
                // Held, the strip and both lines stay line2, each line in its own section's gap.
                const record_item *strip = grip_strip(frame);
                REQUIRE(strip != nullptr);
                CHECK(strip->has(item_state_flags::HELD));
                CHECK(strip->line == colour_token::LINE2);
                CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
                check_section_line(frame, held, grid.mover);
                check_section_line(frame, held, grid.transform);
                frame.set_mouse(from + math::vec2(by, 0.0f), false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(grid.mover.labelWidth == base + by);
                // And back by the same drag, from the line where it is now.
                drag_by(frame, from + math::vec2(by, 0.0f), math::vec2(-by, 0.0f), body);
                CHECK(grid.mover.labelWidth == base);
                CHECK(grid.transform.labelWidth == base);
            }
            // Then Transform's line, from its first row: Transform's rows move, Mover's keep theirs.
            drag_by(frame, math::vec2(x, grid.first.centre().y), math::vec2(-20.0f, 0.0f), body);
            CHECK(grid.transform.labelWidth == base - 20.0f);
            CHECK(grid.mover.labelWidth == base);
            for (const f32 left : grid.transform.valuesLeft) {
                CHECK(left == transformValues - 20.0f);
            }
            for (const f32 left : grid.mover.valuesLeft) {
                CHECK(left == moverValues);
            }
            // Round 4 dragged from a press on the collapsed header's part of its one line; no line enters a header
            // now ("It must not cross headings"), so that press opens the section and drags nothing.
            click(frame, math::vec2(x, grid.closedHeader.centre().y), body);
            (void) frame.frame(body);
            CHECK(grid.closedOpen);
            CHECK(grid.transform.labelWidth == base - 20.0f);
            CHECK(grid.mover.labelWidth == base);
            CHECK(grid.pins == 0);
        }
    }

    TEST_CASE("property_section - the strip is only the gap: a value field and an Alt+click pin keep theirs") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const auto body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 base = grid.mover.labelWidth;
            const f32 y = grid.speedRow.centre().y;
            // Just inside the values: the number field has the pointer; no strip is hovered.
            frame.set_mouse(math::vec2(grid.speedSlots.values.min.x + 1.0f, y), false);
            (void) frame.frame(body);
            const ImGuiWindow *onField = frame.frame(body);
            const std::vector<record_item> fields = [&frame] {
                std::vector<record_item> found = {};
                for (const record_item &item : frame.kit().record().items()) {
                    if (item.kind == widget_kind::NUMBER_FIELD) {
                        found.push_back(item);
                    }
                }
                return found;
            }();
            REQUIRE(fields.size() == 1);
            CHECK(fields.front().has(item_state_flags::HOVERED));
            check_section_line(frame, onField, grid.transform);
            check_section_line(frame, onField, grid.mover);
            const auto strip_hovered = [&frame] {
                const record_item *strip = grip_strip(frame);
                return strip != nullptr && strip->has(item_state_flags::HOVERED);
            };
            CHECK_FALSE(strip_hovered());
            // Just inside the label: no strip is hovered.
            frame.set_mouse(math::vec2(grid.speedSlots.label.max.x - 1.0f, y), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK_FALSE(strip_hovered());
            // Between them, up to the values, it is the strip's (#419): a press there never reaches the row.
            for (const f32 at : {grid.speedSlots.label.max.x + 1.0f, grid.speedSlots.values.min.x - 1.0f}) {
                frame.set_mouse(math::vec2(at, y), false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(strip_hovered());
                CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
            }
            // Alt + click in the speed row's gap pins the row, and drags nothing.
            const math::vec2 gap((grid.speedSlots.label.max.x + grid.speedSlots.values.min.x) * 0.5f, y);
            grid.pins = 0;
            frame.set_mouse(gap, false);
            kit_test::key(ImGuiMod_Alt, true);
            kit_test::key(ImGuiKey_LeftAlt, true);
            (void) frame.frame(body);
            (void) frame.frame(body);
            frame.set_mouse(gap, true);
            (void) frame.frame(body);
            frame.set_mouse(gap + math::vec2(20.0f, 0.0f), true);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const record_item *held = grip_strip(frame);
            CHECK((held == nullptr || !held->has(item_state_flags::HELD)));
            frame.set_mouse(gap + math::vec2(20.0f, 0.0f), false);
            (void) frame.frame(body);
            kit_test::key(ImGuiMod_Alt, false);
            kit_test::key(ImGuiKey_LeftAlt, false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(grid.pins == 1);
            CHECK(grid.mover.labelWidth == base);
        }
    }

    TEST_CASE("property_section - a wobble of 1 or 2 px on the divider moves nothing, 4 px drags (round 3 nit 1)") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const auto body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 base = grid.mover.labelWidth;
            // ImGui's drag threshold, halved as the kit's drags take it: 3 px.
            REQUIRE(ImGui::GetIO().MouseDragThreshold * 0.5f == 3.0f);
            const f32 x = (grid.mover.slots.label.max.x + grid.mover.slots.values.min.x) * 0.5f;
            const math::vec2 from(x, grid.last.centre().y);
            for (const f32 wobble : {1.0f, 2.0f, -2.0f, 4.0f}) {
                CAPTURE(wobble);
                frame.set_mouse(from, false);
                for (i32 index = 0; index < 20; ++index) {
                    (void) frame.frame(body);
                }
                frame.set_mouse(from, true);
                (void) frame.frame(body);
                frame.set_mouse(from + math::vec2(wobble, 0.0f), true);
                (void) frame.frame(body);
                (void) frame.frame(body);
                frame.set_mouse(from + math::vec2(wobble, 0.0f), false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(grid.mover.labelWidth == (std::abs(wobble) < 3.0f ? base : base + wobble));
                CHECK(grid.transform.labelWidth == grid.labelWidth);
            }
        }
    }

    TEST_CASE("property_section - narrowed after a drag, a press that slips 3 px up or down keeps the width dragged "
      "to") {
        // Management's check of the dividers commit: a drag starts on horizontal travel only, so a press on the line
        // whose pointer slips down stores nothing, and the width dragged to (228) comes back as the panel widens.
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(520.0f * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = 500.0f * scale;
            const auto body = [&grid] {
                grid.draw();
            };
            const auto on_line = [&grid] {
                return math::vec2(
                  (grid.mover.slots.label.max.x + grid.mover.slots.values.min.x) * 0.5f,
                  grid.last.centre().y
                );
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 chosen = 228.0f * scale;
            drag_by(frame, on_line(), math::vec2(chosen - grid.mover.labelWidth, 0.0f), body);
            REQUIRE(grid.mover.labelWidth == doctest::Approx(chosen));
            grid.width = 300.0f * scale;
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 narrowed = grid.mover.labelWidth;
            REQUIRE(narrowed < chosen - 10.0f * scale);
            for (const f32 slip : {3.0f, -3.0f}) {
                CAPTURE(slip);
                const math::vec2 from = on_line();
                frame.set_mouse(from, false);
                for (i32 index = 0; index < 20; ++index) {
                    (void) frame.frame(body);
                }
                frame.set_mouse(from, true);
                (void) frame.frame(body);
                frame.set_mouse(from + math::vec2(0.0f, slip), true);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(grid.mover.labelWidth == narrowed);
                frame.set_mouse(from + math::vec2(0.0f, slip), false);
                (void) frame.frame(body);
                (void) frame.frame(body);
                CHECK(grid.mover.labelWidth == narrowed);
            }
            grid.width = 500.0f * scale;
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(grid.mover.labelWidth == doctest::Approx(chosen));
        }
    }

    TEST_CASE("property_section - scrolled between frames, the strip lies on its section's line piece and shows the "
      "resize pointer") {
        // Review round 5, S2: a section keeps its line's pieces as offsets from its header's bottom, so a strip made
        // from the last frame's pieces lies on the line however far the panel's content scrolled since.
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            f32 scrollTo = -1.0f;
            const auto body = [&] {
                // The panel's scrolling content, shorter than the grid.
                if (scrollTo >= 0.0f) {
                    ImGui::SetNextWindowScroll(ImVec2(0.0f, scrollTo));
                    scrollTo = -1.0f;
                }
                ImGui::BeginChild("content", ImVec2(INSPECTOR * scale, 160.0f * scale));
                grid.draw();
                ImGui::EndChild();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            ImGuiWindow *content = nullptr;
            for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                if (std::string_view(window->Name).starts_with("Kit/content_")) {
                    content = window;
                }
            }
            REQUIRE(content != nullptr);
            REQUIRE(content->ScrollMax.y > 60.0f * scale);
            struct step {
                std::string_view name;
                f32 scroll;
                const divider_span *span;
                const rect *row;
            };
            const std::array<step, 3> steps = {
                step{"Transform's two-line row, scrolled 40", 40.0f * scale, &grid.transform, &grid.scaleRow},
                step{"Mover's last row, scrolled to the end", content->ScrollMax.y, &grid.mover, &grid.last},
                step{"Transform's first row, scrolled back", 0.0f, &grid.transform, &grid.first},
            };
            for (const step &at : steps) {
                CAPTURE(at.name);
                // The pointer goes where the row will be once the scroll lands, in the same frame as the scroll.
                const f32 shift = content->Scroll.y - at.scroll;
                const math::vec2 point(
                  (at.span->slots.label.max.x + at.span->slots.values.min.x) * 0.5f,
                  at.row->centre().y + shift
                );
                scrollTo = at.scroll;
                frame.set_mouse(point, false);
                for (i32 index = 0; index < 2; ++index) {
                    CAPTURE(index);
                    (void) frame.frame(body);
                    REQUIRE(content->Scroll.y == doctest::Approx(at.scroll));
                    REQUIRE(at.row->contains(point));
                    CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
                    const record_item *strip = grip_strip(frame);
                    REQUIRE(strip != nullptr);
                    CHECK(strip->has(item_state_flags::HOVERED));
                    CHECK(strip->bounds == rect{
                      math::vec2(at.span->slots.label.max.x, at.span->header.max.y),
                      math::vec2(at.span->slots.values.min.x, at.span->bottom),
                    });
                    // The strip's top and bottom are those of the line drawn this frame, as far as the content
                    // shows it (the runs are what its clip lets through).
                    const f32 shownTop = std::max(strip->bounds.min.y, content->InnerClipRect.Min.y);
                    const f32 shownBottom = std::min(strip->bounds.max.y, content->InnerClipRect.Max.y);
                    const std::vector<rect> runs = gap_runs(
                      frame,
                      content,
                      colour_token::LINE2,
                      at.span->slots,
                      at.span->header.min.y,
                      at.span->bottom + 0.5f
                    );
                    REQUIRE(runs.size() == 1);
                    CHECK(runs.front().min.y == shownTop);
                    CHECK(runs.front().max.y == shownBottom);
                    CHECK(runs.front().min.x >= strip->bounds.min.x);
                    CHECK(runs.front().max.x <= strip->bounds.max.x);
                }
            }
        }
    }

    TEST_CASE("property_section - a width is kept by its key: across a section added above, shared by a widthKey, "
      "reset one at a time") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 700.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            bool added = false;
            // Transform, two scripts of one class (one widthKey) and another section, each with a row.
            std::array<f32, 4> widths = {};
            std::array<property_row_slots, 4> slots = {};
            f32 base = 0.0f;
            const std::function<void()> body = [&] {
                property_grid grid("inspector", {.width = INSPECTOR * scale, .resizable = true});
                base = grid.label_width();
                if (added) {
                    property_section section(grid, "added", {.title = "Added"});
                    const property_row row(section, "a", {.label = "A"});
                }
                const std::array<std::pair<std::string_view, std::string_view>, 4> sections = {
                    std::pair{std::string_view("transform"), std::string_view()},
                    std::pair{std::string_view("script[0]"), std::string_view("script:Game.Mover")},
                    std::pair{std::string_view("script[1]"), std::string_view("script:Game.Mover")},
                    std::pair{std::string_view("other"), std::string_view()},
                };
                for (usize index = 0; index < sections.size(); ++index) {
                    property_section section(
                      grid,
                      sections[index].first,
                      {.title = "Section", .widthKey = sections[index].second}
                    );
                    widths[index] = section.label_width();
                    const property_row row(section, "value", {.label = "Value"});
                    slots[index] = row.slots();
                }
            };
            const auto at = [&slots](usize index) {
                return math::vec2(line_x(slots[index]), slots[index].label.centre().y);
            };
            frame.set_mouse(math::vec2(1.0f, 690.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            REQUIRE(widths == std::array<f32, 4>{base, base, base, base});
            // Transform dragged 20 px wider: it alone.
            drag_by(frame, at(0), math::vec2(20.0f, 0.0f), body);
            CHECK(widths == std::array<f32, 4>{base + 20.0f, base, base, base});
            // A section added above moves Transform down; it keeps its width (kept by its key, not its place).
            added = true;
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(widths == std::array<f32, 4>{base + 20.0f, base, base, base});
            // The first script dragged 15 px narrower: both scripts of the class follow, the other section does not.
            drag_by(frame, at(1), math::vec2(-15.0f, 0.0f), body);
            CHECK(widths == std::array<f32, 4>{base + 20.0f, base - 15.0f, base - 15.0f, base});
            CHECK(slots[1].values.min.x == slots[2].values.min.x);
            // The second one dragged 5 px back: both again.
            drag_by(frame, at(2), math::vec2(5.0f, 0.0f), body);
            CHECK(widths == std::array<f32, 4>{base + 20.0f, base - 10.0f, base - 10.0f, base});
            // A double click on Transform's line puts Transform alone back on the default.
            click(frame, at(0), body);
            click(frame, at(0), body);
            (void) frame.frame(body);
            CHECK(widths == std::array<f32, 4>{base, base - 10.0f, base - 10.0f, base});
            // Without the section above, the widths stay.
            added = false;
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(widths == std::array<f32, 4>{base, base - 10.0f, base - 10.0f, base});
        }
    }

    TEST_CASE("property_section - a note covers its section's line: the line stops at the note's box and goes on "
      "below it") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 900.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            // A code font's advance and height, so a note's line has its caption's height.
            const fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            constexpr std::string_view SPLIT_NOTE = "A note under a row";
            constexpr std::string_view FIRST_NOTE = "A note before the rows";
            constexpr std::string_view ONLY_NOTE = "A note alone";
            constexpr std::string_view PLACED = "Placed across the body";
            constexpr std::string_view NARROW = "N";
            constexpr std::array<std::string_view, 5> KEYS = {"split", "first", "only", "placed", "narrow"};
            // Five sections: a row, a note, a row; a note then a row; a note alone; a row, a full-width placed label,
            // a row; a row, a narrow placed label left of the gap, a row.
            std::array<divider_span, 5> spans = {};
            std::array<rect, 5> boxes = {};
            f32 lastRowBottom = 0.0f;
            const std::function<void()> body = [&] {
                property_grid grid("inspector", {.width = INSPECTOR * scale, .resizable = true});
                const auto row = [&lastRowBottom](property_section &section, divider_span &span, std::string_view key) {
                    const property_row each(section, key, {.label = "Row"});
                    if (span.slots.label.empty()) {
                        span.slots = each.slots();
                    }
                    lastRowBottom = each.bounds().max.y;
                };
                for (usize index = 0; index < spans.size(); ++index) {
                    divider_span &span = spans[index];
                    span.slots = {};
                    property_section section(grid, KEYS[index], {.title = "Section"});
                    span.header = section.header();
                    if (index > 0) {
                        spans[index - 1].bottom = span.header.min.y - rule_px();
                    }
                    if (index == 0) {
                        row(section, span, "a");
                        section.note(SPLIT_NOTE);
                        row(section, span, "b");
                    } else if (index == 1) {
                        section.note(FIRST_NOTE);
                        row(section, span, "a");
                    } else if (index == 2) {
                        section.note(ONLY_NOTE);
                    } else {
                        // A full-width box in the fourth, a narrow one left of the gap in the fifth.
                        row(section, span, "a");
                        const f32 across = index == 3 ? 0.0f : 10.0f * scale;
                        boxes[index] = section.place(math::vec2(across, 22.0f * scale));
                        label({index == 3 ? PLACED : NARROW, type_role::BODY, colour_token::BODY_TEXT}, boxes[index]);
                        row(section, span, "b");
                    }
                }
                spans.back().bottom = lastRowBottom + bottom_padding_px();
            };
            frame.set_mouse(math::vec2(1.0f, 890.0f), false);
            (void) frame.frame(body);
            const ImGuiWindow *rest = frame.frame(body);
            const auto bounds_of = [&frame](std::string_view text) {
                const record_item *item = with_text(frame, text);
                REQUIRE(item != nullptr);
                return item->bounds;
            };
            boxes[0] = bounds_of(SPLIT_NOTE);
            boxes[1] = bounds_of(FIRST_NOTE);
            boxes[2] = bounds_of(ONLY_NOTE);
            // The note-only section has no row: its gap is the others' (every section at the default width).
            spans[2].slots = spans[0].slots;
            const auto runs_of = [&](usize index) {
                return gap_runs(
                  frame,
                  rest,
                  colour_token::LINE2,
                  spans[index].slots,
                  spans[index].header.min.y,
                  spans[index].bottom + 0.5f
                );
            };
            // A row, a note, a row: two pieces, split exactly at the note's box, nothing inside it.
            std::vector<rect> runs = runs_of(0);
            REQUIRE(runs.size() == 2);
            CHECK(runs[0].min.y == spans[0].header.max.y);
            CHECK(runs[0].max.y == boxes[0].min.y);
            CHECK(runs[1].min.y == boxes[0].max.y);
            CHECK(runs[1].max.y == spans[0].bottom);
            CHECK(lines_in(frame, rest, spans[0].slots, boxes[0]) == 0);
            // A note first: the line starts at the note's bottom, no stub above it.
            runs = runs_of(1);
            REQUIRE(runs.size() == 1);
            CHECK(runs[0].min.y == boxes[1].max.y);
            CHECK(runs[0].max.y == spans[1].bottom);
            // A note alone: nothing to resize, no line.
            CHECK(runs_of(2).empty());
            // A full-width placed widget covers the line as a note does.
            runs = runs_of(3);
            REQUIRE(runs.size() == 2);
            CHECK(runs[0].max.y == boxes[3].min.y);
            CHECK(runs[1].min.y == boxes[3].max.y);
            CHECK(lines_in(frame, rest, spans[3].slots, boxes[3]) == 0);
            // A narrow one left of the gap does not.
            REQUIRE(boxes[4].max.x < line_x(spans[4].slots));
            runs = runs_of(4);
            REQUIRE(runs.size() == 1);
            CHECK(runs[0].min.y == spans[4].header.max.y);
            CHECK(runs[0].max.y == spans[4].bottom);
            // The pointer over the note at the gap's x is the note's: no resize pointer, no strip.
            const f32 x = (spans[0].slots.label.max.x + spans[0].slots.values.min.x) * 0.5f;
            frame.set_mouse(math::vec2(x, boxes[0].centre().y), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(ImGui::GetMouseCursor() != ImGuiMouseCursor_ResizeEW);
            CHECK(grip_strip(frame) == nullptr);
            // Below the note, the strip is the piece under the pointer.
            frame.set_mouse(math::vec2(x, (boxes[0].max.y + spans[0].bottom) * 0.5f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
            const record_item *strip = grip_strip(frame);
            REQUIRE(strip != nullptr);
            CHECK(strip->bounds == rect{
              math::vec2(spans[0].slots.label.max.x, boxes[0].max.y),
              math::vec2(spans[0].slots.values.min.x, spans[0].bottom),
            });
            frame.kit().set_metrics(nullptr);
        }
    }

    TEST_CASE("property_section - a section with no row or group draws no line and has no strip") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            // A section of rows, an empty open one, one of a narrow placed label alone, and rows again.
            constexpr std::array<std::string_view, 4> KEYS = {"rows", "empty", "narrow", "more"};
            std::array<rect, 4> headers = {};
            property_row_slots slots = {};
            rect narrow = {};
            const std::function<void()> body = [&] {
                property_grid grid("inspector", {.width = INSPECTOR * scale, .resizable = true});
                for (usize index = 0; index < headers.size(); ++index) {
                    property_section section(grid, KEYS[index], {.title = "Section"});
                    headers[index] = section.header();
                    if (index == 0 || index == 3) {
                        {
                            const property_row row(section, "a", {.label = "Row"});
                            slots = row.slots();
                        }
                        const property_row other(section, "b", {.label = "Row"});
                    } else if (index == 2) {
                        narrow = section.place(math::vec2(10.0f * scale, 22.0f * scale));
                        label({"N", type_role::BODY, colour_token::BODY_TEXT}, narrow);
                    }
                }
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            const ImGuiWindow *rest = frame.frame(body);
            const rect between{math::vec2(0.0f, headers[1].max.y), math::vec2(INSPECTOR * scale, headers[3].min.y)};
            CHECK(lines_in(frame, rest, slots, between) == 0);
            CHECK(gap_runs(frame, rest, colour_token::LINE2, slots).size() == 2);
            frame.set_mouse(math::vec2(line_x(slots), narrow.centre().y), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            CHECK(ImGui::GetMouseCursor() != ImGuiMouseCursor_ResizeEW);
            CHECK(grip_strip(frame) == nullptr);
        }
    }

    TEST_CASE("property_section - at the least label (48 px) no line enters a header") {
        for (const f32 scale : DIVIDER_SCALES) {
            CAPTURE(scale);
            kit_test::kit_test_frame frame(math::vec2(INSPECTOR * scale, 600.0f));
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            divider_grid grid;
            grid.width = INSPECTOR * scale;
            const std::function<void()> body = [&grid] {
                grid.draw();
            };
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            (void) frame.frame(body);
            const f32 least = std::round(48.0f * scale);
            const math::vec2 left(-1000.0f, 0.0f);
            drag_by(frame, math::vec2(line_x(grid.mover.slots), grid.last.centre().y), left, body);
            drag_by(frame, math::vec2(line_x(grid.transform.slots), grid.first.centre().y), left, body);
            frame.set_mouse(math::vec2(1.0f, 590.0f), false);
            (void) frame.frame(body);
            const ImGuiWindow *rest = frame.frame(body);
            CHECK(grid.transform.labelWidth == least);
            CHECK(grid.mover.labelWidth == least);
            check_section_line(frame, rest, grid.transform);
            check_section_line(frame, rest, grid.mover);
            for (const rect &header : {grid.transform.header, grid.closedHeader, grid.mover.header}) {
                CHECK(lines_in(frame, rest, grid.mover.slots, header) == 0);
            }
        }
    }
}
