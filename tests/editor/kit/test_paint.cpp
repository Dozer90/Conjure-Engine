#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/soft_raster.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "editor/kit/typography.h"

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// paint.h (docs/design/04b_editor_widget_kit.md 3.16.4): text metrics, the chrome fills (their geometry included) and
// the painter, looked at through the vertices it writes in a headless frame and, for pixel coverage, through
// soft_raster.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    [[nodiscard]] theme_colour token_colour(const kit_test::kit_test_frame &frame, colour_token token) {
        return const_cast<kit_test::kit_test_frame &>(frame).kit().tokens().colour(token);
    }

    [[nodiscard]] bool whole(f32 value) noexcept {
        return value == std::floor(value);
    }

    [[nodiscard]] bool same_colour(const core::rgba8 &left, const core::rgba8 &right) noexcept {
        // Two levels of slack: the rasteriser's fixed-point sampling may round a full-coverage texel one level off.
        constexpr int SLACK = 2;
        return std::abs(left.r - right.r) <= SLACK && std::abs(left.g - right.g) <= SLACK &&
          std::abs(left.b - right.b) <= SLACK && std::abs(left.a - right.a) <= SLACK;
    }

    /// <summary>
    /// 'count' pixels from (x, y) in steps of (stepX, stepY), each 'L' when it is the line's colour, '.' when it is
    /// the background and '~' for anything between (a line half on the pixel).
    /// </summary>
    [[nodiscard]] std::string coverage(
      const testing::soft_raster &raster,
      const core::rgba8 &line,
      const core::rgba8 &background,
      i32 x,
      i32 y,
      i32 stepX,
      i32 stepY,
      i32 count
    ) {
        std::string pattern;
        for (i32 index = 0; index < count; ++index) {
            const u32 column = static_cast<u32>(x + stepX * index);
            const u32 row = static_cast<u32>(y + stepY * index);
            const core::rgba8 pixel = raster.pixel(column, row);
            if (same_colour(pixel, line)) {
                pattern += 'L';
            } else if (same_colour(pixel, background)) {
                pattern += '.';
            } else {
                pattern += '~';
            }
        }
        return pattern;
    }
}

TEST_SUITE("editor/kit/paint") {
    TEST_CASE("count_code_points - counts UTF-8 code points, not bytes") {
        CHECK(count_code_points("") == 0);
        CHECK(count_code_points("abc") == 3);
        CHECK(count_code_points("\xE2\x86\x92") == 1);          // U+2192
        CHECK(count_code_points("a\xC3\xA9z\xE2\x80\xA6") == 4); // a, e acute, z, ellipsis
        CHECK(count_code_points("\x80\x80") == 0);              // stray continuation bytes join nothing
        CHECK(count_code_points("\xC3") == 1);                  // a lead byte without its continuation
        CHECK(count_code_points("a\xE2\x86") == 2);             // a sequence cut short is still one
    }

    TEST_CASE("fixed_text_metrics - every character advances the role's size times the em advance") {
        const fixed_text_metrics metrics;
        CHECK(metrics.measure(type_role::BODY, "abcd") == math::vec2(4.0f * 12.0f * 0.6f, 15.0f));
        CHECK(metrics.measure(type_role::LOG, "ab") == math::vec2(2.0f * 11.5f * 0.6f, 19.0f));
        CHECK(metrics.measure(type_role::CAPTION, "").y == 16.0f);
        const fixed_text_metrics scaled(0.5f, 1.5f);
        CHECK(scaled.measure(type_role::TITLE, "ab") == math::vec2(2.0f * 13.0f * 0.5f * 1.5f, 16.0f * 1.5f));
        // Bad numbers fall back to the defaults.
        const fixed_text_metrics fallback(-1.0f, std::nanf(""));
        CHECK(fallback.measure(type_role::BODY, "a") == metrics.measure(type_role::BODY, "a"));
    }

    TEST_CASE("measure_text - the current kit's metrics, zero without a current kit") {
        CHECK(measure_text(type_role::BODY, "abc") == math::vec2(0.0f, 0.0f));
        kit_context kit;
        const fixed_text_metrics metrics;
        kit.set_metrics(&metrics);
        const current_kit_scope scope(kit);
        CHECK(measure_text(type_role::BODY, "abc") == metrics.measure(type_role::BODY, "abc"));
    }

    TEST_CASE("paint_theme_fill - flat, linear and radial fills, nothing for an empty rectangle") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            theme_fill flat = {};
            flat.colour = theme_colour{1, 2, 3, 255};
            CHECK(paint_theme_fill(drawList, rect::at(math::vec2(0.0f, 0.0f), math::vec2(10.0f, 10.0f)), flat) == 4);
            CHECK(paint_theme_fill(drawList, rect{}, flat) == 0);
            theme_fill linear = {};
            linear.kind = theme_fill_kind::LINEAR;
            linear.angle = 90.0f;
            // Two stretches (before and after the middle stop): one band of four corners each.
            linear.stops = {{theme_colour{0, 0, 0, 255}, 0.0f}, {theme_colour{255, 255, 255, 255}, 0.5f},
              {theme_colour{0, 0, 0, 255}, 1.0f}};
            CHECK(paint_theme_fill(drawList, rect::at(math::vec2(0.0f, 0.0f), math::vec2(100.0f, 20.0f)), linear) == 8);
            // A radial fill: the fan to the middle stop, then one more ring of segments.
            theme_fill radial = linear;
            radial.kind = theme_fill_kind::RADIAL;
            radial.stops.resize(3);
            CHECK(paint_theme_fill(drawList, rect::at(math::vec2(0.0f, 0.0f), math::vec2(100.0f, 20.0f)), radial) ==
              1 + RADIAL_FILL_SEGMENTS * 2);
            // A gradient with one stop is drawn flat in that stop's colour.
            theme_fill single = linear;
            single.stops.resize(1);
            CHECK(paint_theme_fill(drawList, rect::at(math::vec2(0.0f, 0.0f), math::vec2(10.0f, 10.0f)), single) == 4);
        });
    }

    TEST_CASE("painter - fills snap to whole pixels in the token's colour, rounded where asked") {
        kit_test::kit_test_frame frame;
        const theme_colour accent = token_colour(frame, colour_token::ACCENT);
        const ImGuiWindow *window = frame.frame([] {
            const painter paint = painter::window();
            paint.fill(rect{math::vec2(10.3f, 20.6f), math::vec2(40.4f, 31.5f)}, colour_token::ACCENT);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, accent) == 4);
        CHECK(kit_test::vertex_bounds(drawList, accent) == rect{math::vec2(10.0f, 21.0f), math::vec2(40.0f, 32.0f)});

        // A rounded fill writes more vertices, an axis tag rounds its left side only, a clear colour draws nothing.
        const ImGuiWindow *rounded = frame.frame([] {
            const painter paint = painter::window();
            paint.fill(rect::at(math::vec2(0.0f, 0.0f), math::vec2(14.0f, 22.0f)), colour_token::ACCENT, 4.0f,
              corner_flags::LEFT);
            paint.fill(rect::at(math::vec2(0.0f, 0.0f), math::vec2(14.0f, 22.0f)), colour_token::CLEAR);
            paint.fill_colour(rect::at(math::vec2(50.0f, 0.0f), math::vec2(10.0f, 10.0f)), theme_colour{9, 8, 7, 255});
            // A rectangle with an infinite edge is empty: nothing, rather than infinite vertices.
            const f32 infinity = std::numeric_limits<f32>::infinity();
            paint.fill_colour(rect{math::vec2(0.0f, 0.0f), math::vec2(infinity, 10.0f)}, theme_colour{1, 2, 3, 255});
        });
        const ImDrawList &roundedList = kit_test::window_draw_list(rounded);
        CHECK(kit_test::count_vertices(roundedList, accent) > 4);
        CHECK(kit_test::count_vertices(roundedList, theme_colour{9, 8, 7, 255}) == 4);
        CHECK(kit_test::count_vertices(roundedList, theme_colour{1, 2, 3, 255}) == 0);
    }

    TEST_CASE("painter - strokes draw inside the rectangle, rings outside it") {
        kit_test::kit_test_frame frame;
        const theme_colour line = token_colour(frame, colour_token::CONTROL_LINE);
        const theme_colour ring = token_colour(frame, colour_token::FOCUS_RING);
        const rect area = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 22.0f));
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            paint.stroke(area, colour_token::CONTROL_LINE);
            paint.ring(area, colour_token::FOCUS_RING, 0.0f, 0.0f, 1.0f);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // An anti-aliased 1 px line's geometry reaches 1.5 px each side of its centre line. The stroke's centre line
        // lies half a pixel inside the edge, so its outer vertices lie a pixel outside.
        const rect inside = kit_test::vertex_bounds(drawList, line);
        CHECK(kit_test::near(inside, area.inset(-1.0f), 0.01f));
        // A ring at offset 1 has its centre line 1.5 px outside: its geometry starts on the edge and reaches 3 px out.
        const rect outside = kit_test::vertex_bounds(drawList, ring);
        CHECK(kit_test::near(outside, area.inset(-3.0f), 0.01f));
    }

    TEST_CASE("painter - dashed outlines, crisp straight lines, dots, shadows and the packed colour") {
        kit_test::kit_test_frame frame;
        const theme_colour dashColour = token_colour(frame, colour_token::CONTROL_LINE);
        const theme_colour lineColour = token_colour(frame, colour_token::LINE2);
        const theme_colour dotColour = token_colour(frame, colour_token::PLAY);
        u32 packed = 0;
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            paint.dashed(rect::at(math::vec2(0.0f, 0.0f), math::vec2(40.0f, 28.0f)), colour_token::CONTROL_LINE, 4.0f,
              3.0f);
            paint.dashed(rect::at(math::vec2(0.0f, 0.0f), math::vec2(40.0f, 28.0f)), colour_token::CONTROL_LINE, 0.0f,
              3.0f);
            paint.line(math::vec2(0.0f, 100.5f), math::vec2(50.0f, 100.5f), colour_token::LINE2);
            paint.line(math::vec2(200.0f, 0.0f), math::vec2(200.0f, 30.0f), colour_token::LINE2);
            paint.line(math::vec2(0.0f, 0.0f), math::vec2(30.0f, 30.0f), colour_token::LINE2);
            paint.dot(math::vec2(300.0f, 300.0f), 6.0f, colour_token::PLAY);
            paint.dot(math::vec2(300.0f, 300.0f), 0.0f, colour_token::PLAY);
            paint.shadow(rect::at(math::vec2(400.0f, 400.0f), math::vec2(50.0f, 50.0f)), 5.0f, 8.0f);
            packed = paint.packed(colour_token::PLAY);
            CHECK(&paint.tokens() == &paint.kit()->tokens());
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // Each side of a 40 x 28 rectangle in 4 px dashes with 3 px gaps: 6 + 6 + 4 + 4 dashes of four vertices.
        CHECK(kit_test::count_vertices(drawList, dashColour) == 20 * 4);
        // The horizontal line is one pixel tall, starting at a whole pixel.
        CHECK(kit_test::count_vertices(drawList, lineColour) > 8);
        const rect dot = kit_test::vertex_bounds(drawList, dotColour);
        CHECK(dot.width() <= 7.0f);
        CHECK(packed == IM_COL32(dotColour.r, dotColour.g, dotColour.b, dotColour.a));
    }

    TEST_CASE("painter - a shadow is SHADOW_LAYERS layers of SHADE, never lighter than black, nothing when empty") {
        // A popup's shadow (3.16.12, phase 3a): black at a SHADOW_LAYERS-th of SHADE's opacity a layer, reaching 'size'
        // beyond the rectangle and half of that lower. The line2 shadow before it greyed High contrast's black.
        for (const char *name : {"Midnight", "High contrast"}) {
            CAPTURE(name);
            kit_test::kit_test_frame frame;
            frame.kit().apply_theme(kit_test::builtin(name));
            const theme_colour shade = token_colour(frame, colour_token::SHADE);
            theme_colour layer = shade;
            layer.a = static_cast<u8>(std::lround(static_cast<f32>(shade.a) / static_cast<f32>(SHADOW_LAYERS)));
            REQUIRE(layer.a > 0);
            const rect area = rect::at(math::vec2(400.0f, 400.0f), math::vec2(50.0f, 50.0f));
            const ImGuiWindow *window = frame.frame([&] {
                const painter paint = painter::window();
                paint.shadow(area, 5.0f, 8.0f);
                // Nothing for no size, a size that is not a number, or an empty rectangle.
                paint.shadow(rect::at(math::vec2(100.0f, 100.0f), math::vec2(20.0f, 20.0f)), 5.0f, 0.0f);
                paint.shadow(
                  rect::at(math::vec2(100.0f, 100.0f), math::vec2(20.0f, 20.0f)),
                  5.0f,
                  std::numeric_limits<f32>::quiet_NaN()
                );
                paint.shadow(rect::at(math::vec2(100.0f, 100.0f), math::vec2(0.0f, 20.0f)), 5.0f, 8.0f);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            CHECK(shade.r == 0);
            CHECK(shade.g == 0);
            CHECK(shade.b == 0);
            // The widest layer reaches 8 px beyond the rectangle and lies 4 px lower: x 392 to 458, y 396 to 462. Its
            // opaque vertices lie half a pixel inside that edge (ImGui's anti-aliased fringe takes the other half).
            const rect drawn = kit_test::vertex_bounds(drawList, layer);
            CHECK(drawn.min.x == doctest::Approx(392.5f));
            CHECK(drawn.max.x == doctest::Approx(457.5f));
            CHECK(drawn.min.y == doctest::Approx(396.5f));
            CHECK(drawn.max.y == doctest::Approx(461.5f));
            // Every translucent vertex is the layer's (the fringes fade it to nothing), and the shadows that had
            // nothing to draw drew nothing.
            usize others = 0;
            usize skipped = 0;
            for (const ImDrawVert &vertex : drawList.VtxBuffer) {
                const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFF;
                const bool layerColour = vertex.col == IM_COL32(layer.r, layer.g, layer.b, layer.a);
                others += alpha != 0 && alpha != 0xFF && !layerColour ? 1 : 0;
                skipped += vertex.pos.x > 80.0f && vertex.pos.x < 140.0f && vertex.pos.y > 80.0f &&
                  vertex.pos.y < 140.0f ? 1 : 0;
            }
            CHECK(others == 0);
            CHECK(skipped == 0);
            CHECK(kit_test::count_vertices(drawList, token_colour(frame, colour_token::LINE2)) == 0);
        }
    }

    TEST_CASE("painter - a rounded dashed outline: dashes between the corners, solid arcs at them") {
        kit_test::kit_test_frame frame;
        const theme_colour dashColour = token_colour(frame, colour_token::CONTROL_LINE);
        const rect area = rect::at(math::vec2(10.0f, 10.0f), math::vec2(40.0f, 28.0f));
        const ImGuiWindow *square = frame.frame([&] {
            painter::window().dashed(area, colour_token::CONTROL_LINE, 3.0f, 3.0f);
        });
        // Inside a corner, off both edges: only an arc draws there.
        const auto in_corner = [&](const ImDrawList &drawList) {
            usize count = 0;
            for (const ImDrawVert &vertex : drawList.VtxBuffer) {
                const bool coloured = vertex.col == IM_COL32(dashColour.r, dashColour.g, dashColour.b, dashColour.a);
                const bool inside = vertex.pos.x > area.min.x + 1.5f && vertex.pos.x < area.min.x + 4.0f &&
                  vertex.pos.y > area.min.y + 1.5f && vertex.pos.y < area.min.y + 4.0f;
                if (coloured && inside) {
                    ++count;
                }
            }
            return count;
        };
        CHECK(in_corner(kit_test::window_draw_list(square)) == 0);
        const ImGuiWindow *rounded = frame.frame([&] {
            painter::window().dashed(area, colour_token::CONTROL_LINE, 3.0f, 3.0f, 0.0f, 5.0f);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(rounded);
        CHECK(in_corner(drawList) > 0);
        const rect bounds = kit_test::vertex_bounds(drawList, dashColour);
        CHECK(bounds.min.x >= area.min.x - 1.0f);
        CHECK(bounds.max.x <= area.max.x + 1.0f);
        CHECK(bounds.max.y <= area.max.y + 1.0f);
        // No dash starts inside a corner: the first top dash begins after the radius.
        f32 firstTop = area.max.x;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            const bool onTop = vertex.pos.y == area.min.y && vertex.col == IM_COL32(dashColour.r, dashColour.g,
              dashColour.b, dashColour.a);
            if (onTop) {
                firstTop = std::min(firstTop, vertex.pos.x);
            }
        }
        CHECK(firstTop >= area.min.x + 5.0f - 1.0f);

        // A radius larger than half the rectangle is held to half its height (14): the arcs stay inside it and the
        // top dashes start right after the held radius.
        const ImGuiWindow *held = frame.frame([&] {
            painter::window().dashed(area, colour_token::CONTROL_LINE, 3.0f, 3.0f, 0.0f, 100.0f);
        });
        const ImDrawList &heldList = kit_test::window_draw_list(held);
        const rect heldBounds = kit_test::vertex_bounds(heldList, dashColour);
        CHECK(heldBounds.min.x >= area.min.x - 1.0f);
        CHECK(heldBounds.min.y >= area.min.y - 1.0f);
        CHECK(heldBounds.max.x <= area.max.x + 1.0f);
        CHECK(heldBounds.max.y <= area.max.y + 1.0f);
        f32 heldFirstTop = area.max.x;
        for (const ImDrawVert &vertex : heldList.VtxBuffer) {
            const bool onTop = vertex.pos.y == area.min.y && vertex.col == IM_COL32(dashColour.r, dashColour.g,
              dashColour.b, dashColour.a);
            if (onTop) {
                heldFirstTop = std::min(heldFirstTop, vertex.pos.x);
            }
        }
        CHECK(heldFirstTop == area.min.x + 14.0f);
    }

    TEST_CASE("painter - a dashed outline writes at most a dash per pixel, and only the dashes the clip shows") {
        kit_test::kit_test_frame frame;
        const theme_colour dashColour = token_colour(frame, colour_token::CONTROL_LINE);
        const rect area = rect::at(math::vec2(10.0f, 10.0f), math::vec2(700.0f, 28.0f));
        rect clip = {};
        const auto vertices_of = [&](const rect &outline, f32 dash, f32 gap) {
            const ImGuiWindow *window = frame.frame([&] {
                const ImDrawList &drawList = *ImGui::GetCurrentWindowRead()->DrawList;
                clip = rect{
                  math::vec2(drawList.GetClipRectMin().x, drawList.GetClipRectMin().y),
                  math::vec2(drawList.GetClipRectMax().x, drawList.GetClipRectMax().y)
                };
                painter::window().dashed(outline, colour_token::CONTROL_LINE, dash, gap);
            });
            return kit_test::count_vertices(kit_test::window_draw_list(window), dashColour);
        };
        // One-pixel dashes without gaps: one quad per pixel of the outline (700 + 700 + 28 + 28).
        const usize perPixel = vertices_of(area, 1.0f, 0.0f);
        CHECK(perPixel == 1456 * 4);
        // A shorter dash is a pixel long: no flood of slivers, and no loop that never ends when the dash is too short
        // to move a float position forward.
        CHECK(vertices_of(area, 0.01f, 0.0f) == perPixel);
        CHECK(vertices_of(area, 1.0e-6f, 0.0f) == perPixel);
        // A dash or a gap longer than the rectangle: one dash covers each edge.
        CHECK(vertices_of(area, 1.0e9f, 3.0f) == 4 * 4);
        CHECK(vertices_of(area, 2.0f, std::numeric_limits<f32>::infinity()) == 4 * 4);

        // An outline two million pixels wide: its long edges write only the dashes inside the window's clip
        // rectangle, a dash every two pixels; the short edges (14 dashes each) lie outside it but are short.
        const rect wide{math::vec2(-1.0e6f, 10.0f), math::vec2(1.0e6f, 38.0f)};
        const usize wideVertices = vertices_of(wide, 1.0f, 1.0f);
        REQUIRE_FALSE(clip.empty());
        const usize shownDashes = static_cast<usize>(clip.width()) / 2;
        CHECK(wideVertices >= (2 * (shownDashes - 1) + 28) * 4);
        CHECK(wideVertices <= (2 * (shownDashes + 1) + 28) * 4);
    }

    TEST_CASE("regression - verifyB-3 dashes on a draw list with no clip rectangle take its commands' clip rectangle") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {});
        const theme_colour dashColour = token_colour(frame, colour_token::CONTROL_LINE);
        const rect area = rect::at(math::vec2(10.0f, 10.0f), math::vec2(100.0f, 20.0f));

        // A module's own draw list whose last clip rectangle was popped: its stack is empty and its commands take the
        // full-screen clip, so every dash is written, one quad per pixel of the outline (100 + 100 + 20 + 20).
        ImDrawList popped(ImGui::GetDrawListSharedData());
        popped._ResetForNewFrame();
        popped.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(50.0f, 50.0f));
        popped.PopClipRect();
        REQUIRE(popped._ClipRectStack.Size == 0);
        painter(popped, frame.kit()).dashed(area, colour_token::CONTROL_LINE, 1.0f, 0.0f);
        CHECK(kit_test::count_vertices(popped, dashColour) == 240 * 4);
        CHECK(kit_test::near(kit_test::vertex_bounds(popped, dashColour), area, 0.01f));

        // One that never had a clip rectangle: its commands clip everything away, so no dash is written.
        ImDrawList unclipped(ImGui::GetDrawListSharedData());
        unclipped._ResetForNewFrame();
        painter(unclipped, frame.kit()).dashed(area, colour_token::CONTROL_LINE, 1.0f, 0.0f);
        CHECK(kit_test::count_vertices(unclipped, dashColour) == 0);
    }

    TEST_CASE("painter - a stroke covers exactly the pixels inside the edge, a ring exactly the pixels outside it") {
        kit_test::kit_test_frame frame;
        const rect stroked = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 22.0f));
        const rect thick = rect::at(math::vec2(20.0f, 60.0f), math::vec2(100.0f, 22.0f));
        const rect ringed = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const rect offset = rect::at(math::vec2(20.0f, 140.0f), math::vec2(100.0f, 22.0f));
        (void) frame.frame([&] {
            const painter paint = painter::window();
            // One pixel filled in the line's colour: what full coverage looks like.
            paint.fill(rect::at(math::vec2(300.0f, 20.0f), math::vec2(1.0f, 1.0f)), colour_token::STRONG);
            paint.stroke(stroked, colour_token::STRONG);
            paint.stroke(thick, colour_token::STRONG, 0.0f, 2.0f);
            paint.ring(ringed, colour_token::STRONG);
            paint.ring(offset, colour_token::STRONG, 0.0f, 0.0f, 1.0f);
        });
        const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
        const core::rgba8 line = raster.pixel(300, 20);
        const core::rgba8 background = raster.pixel(400, 400);
        REQUIRE_FALSE(same_colour(line, background));
        // Five pixels across the middle of each edge, from outside to inside: left (x 18 to 22 at the middle row),
        // right, top and bottom.
        const auto edges = [&](const rect &area, i32 outward) {
            const i32 left = static_cast<i32>(area.min.x);
            const i32 top = static_cast<i32>(area.min.y);
            const i32 right = static_cast<i32>(area.max.x) - 1;
            const i32 bottom = static_cast<i32>(area.max.y) - 1;
            const i32 middleX = static_cast<i32>(area.centre().x);
            const i32 middleY = static_cast<i32>(area.centre().y);
            return std::array<std::string, 4>{
              coverage(raster, line, background, left - outward, middleY, 1, 0, 5),
              coverage(raster, line, background, right + outward, middleY, -1, 0, 5),
              coverage(raster, line, background, middleX, top - outward, 0, 1, 5),
              coverage(raster, line, background, middleX, bottom + outward, 0, -1, 5)
            };
        };
        // 1 px inside: the edge pixel alone, its neighbours on both sides untouched.
        CHECK(edges(stroked, 2) == std::array<std::string, 4>{"..L..", "..L..", "..L..", "..L.."});
        // 2 px inside: the edge pixel and the one inside it.
        CHECK(edges(thick, 2) == std::array<std::string, 4>{"..LL.", "..LL.", "..LL.", "..LL."});
        // A ring at offset 0: the pixel just outside, never the rectangle's own edge pixel.
        CHECK(edges(ringed, 3) == std::array<std::string, 4>{"..L..", "..L..", "..L..", "..L.."});
        // At offset 1: one pixel further out.
        CHECK(edges(offset, 4) == std::array<std::string, 4>{"..L..", "..L..", "..L..", "..L.."});
    }

    TEST_CASE("painter - text_in shows nothing in a rectangle without width, and still logs and records the text") {
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        const theme_colour hidden = token_colour(frame, colour_token::MUTED);
        const theme_colour shown = token_colour(frame, colour_token::BODY_TEXT);
        REQUIRE(hidden != shown);
        std::string logged;
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::LogToBuffer();
            const widget_scope scope("search", rect::at(math::vec2(100.0f, 10.0f), math::vec2(30.0f, 22.0f)));
            const painter paint = scope.paint();
            // A 30 px search field's text starts after its 26 px icon and ends 8 px before its edge: -4 px wide.
            paint.text_in(type_role::BODY, rect{math::vec2(126.0f, 10.0f), math::vec2(122.0f, 32.0f)},
              colour_token::MUTED, "Search");
            paint.text_in(type_role::BODY, rect{math::vec2(126.0f, 40.0f), math::vec2(126.0f, 62.0f)},
              colour_token::MUTED, "Nothing", text_align::RIGHT);
            // With room, the same painter draws.
            paint.text_in(type_role::BODY, rect::at(math::vec2(100.0f, 80.0f), math::vec2(200.0f, 22.0f)),
              colour_token::BODY_TEXT, "Shown");
            logged = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, shown) > 0);
        CHECK(kit_test::count_vertices(drawList, hidden) == 0);
        const record_item *search = frame.kit().record().find("search");
        REQUIRE(search != nullptr);
        CHECK(frame.kit().record().text_of(*search) == "Search Nothing Shown");
        CHECK(logged.find("Search") != std::string::npos);
        CHECK(logged.find("Nothing") != std::string::npos);
    }

    TEST_CASE("painter - painting right after Begin leaves the title bar's hover test to ImGui") {
        kit_test::kit_test_frame frame;
        bool titleHovered = false;
        bool written = true;
        const auto draw = [&] {
            (void) frame.frame([&] {
                ImGui::SetNextWindowPos(ImVec2(100.0f, 100.0f));
                ImGui::SetNextWindowSize(ImVec2(200.0f, 120.0f));
                (void) ImGui::Begin("Titled", nullptr, ImGuiWindowFlags_NoSavedSettings);
                const painter paint = painter::window();
                paint.fill(rect::at(math::vec2(110.0f, 150.0f), math::vec2(20.0f, 20.0f)), colour_token::ACCENT);
                written = ImGui::GetCurrentWindowRead()->WriteAccessed;
                titleHovered = ImGui::IsItemHovered();
                ImGui::End();
            });
        };
        // On the title bar; ImGui hovers the windows of the frame before.
        frame.set_mouse(math::vec2(150.0f, 105.0f), false);
        draw();
        draw();
        CHECK_FALSE(written);
        CHECK(titleHovered);
    }

    TEST_CASE("painter - a ring rounds the corners asked for (a vector component's right side)") {
        kit_test::kit_test_frame frame;
        const theme_colour ringColour = token_colour(frame, colour_token::PERSIST_SOFT);
        const rect area = rect::at(math::vec2(20.0f, 20.0f), math::vec2(48.0f, 22.0f));
        const ImGuiWindow *all = frame.frame([&] {
            painter::window().ring(area, colour_token::PERSIST_SOFT, 4.0f);
        });
        const usize allVertices = kit_test::count_vertices(kit_test::window_draw_list(all), ringColour);
        const ImGuiWindow *right = frame.frame([&] {
            painter::window().ring(area, colour_token::PERSIST_SOFT, 4.0f, 0.0f, 0.0f, corner_flags::RIGHT);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(right), ringColour) < allVertices);
    }

    TEST_CASE("painter - a horizontal line is a snapped rectangle one pixel tall") {
        kit_test::kit_test_frame frame;
        const theme_colour lineColour = token_colour(frame, colour_token::LINE2);
        const ImGuiWindow *window = frame.frame([] {
            painter::window().line(math::vec2(10.0f, 50.2f), math::vec2(60.0f, 50.2f), colour_token::LINE2);
        });
        const rect bounds = kit_test::vertex_bounds(kit_test::window_draw_list(window), lineColour);
        CHECK(bounds.height() == 1.0f);
        CHECK(whole(bounds.min.y));
        CHECK(bounds.width() == 50.0f);
    }

    TEST_CASE("painter - icons draw from the kit's registry in the token's colour") {
        kit_test::kit_test_frame frame;
        const theme_colour muted = token_colour(frame, colour_token::MUTED);
        const ImGuiWindow *window = frame.frame([] {
            painter::window().icon("chevron.down", math::vec2(5.0f, 5.0f), 10.0f, colour_token::MUTED);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), muted) > 0);
    }

    TEST_CASE("painter - texts go to the frame record of the widget being drawn") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        const fixed_text_metrics metrics;
        kit.set_metrics(&metrics);
        math::vec2 measured(0.0f, 0.0f);
        (void) frame.frame([&] {
            const widget_scope scope("snap", math::vec2(100.0f, 26.0f));
            const painter paint = scope.paint();
            measured = paint.text(type_role::CONTROL, math::vec2(10.2f, 4.7f), colour_token::BODY_TEXT, "Snap");
            paint.text_in(type_role::MONO, scope.bounds(), colour_token::MUTED, "0.5", text_align::RIGHT);
            paint.text_in(type_role::BODY, rect::at(math::vec2(0.0f, 0.0f), math::vec2(10.0f, 20.0f)),
              colour_token::MUTED, "a text far wider than its rectangle", text_align::CENTRE);
            // A painter without a record item records nothing.
            painter::window().text(type_role::BODY, math::vec2(0.0f, 0.0f), colour_token::BODY_TEXT, "unrecorded");
        });
        CHECK(measured == metrics.measure(type_role::CONTROL, "Snap"));
        const record_item *snap = kit.record().find("snap");
        REQUIRE(snap != nullptr);
        CHECK(kit.record().text_of(*snap) == "Snap 0.5 a text far wider than its rectangle");
        CHECK(kit.record().items().size() == 1);
        kit.set_metrics(nullptr);
    }

    TEST_CASE("painter - window() needs a current kit context") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            set_current(nullptr);
            CONJURE_CHECK_ASSERTS((void) painter::window());
            // Without a kit it is a painter that draws nothing.
            const painter none = [] {
                const testing::expect_assert expected = {};
                return painter::window();
            }();
            CHECK(none.kit() == nullptr);
            CHECK(none.draw_list() == nullptr);
            none.fill(rect::at(math::vec2(0.0f, 0.0f), math::vec2(4.0f, 4.0f)), colour_token::ACCENT);
            const math::vec2 origin(0.0f, 0.0f);
            const math::vec2 measured = none.text(type_role::BODY, origin, colour_token::BODY_TEXT, "x");
            CHECK(measured == math::vec2(0.0f, 0.0f));
            CHECK(none.tokens().scale == 1.0f);
        });
    }
}

// Phase 3's painting (docs/design/04b_editor_widget_kit.md 3.16.4, 3.16.5): a texture stretched over a rectangle (the
// picture's) and an icon turned a quarter (a collapsed section's chevron).

TEST_SUITE("editor/kit/paint") {
    TEST_CASE("painter::image - one textured quad over the snapped rectangle, untinted, nothing for 0 or empty") {
        kit_test::kit_test_frame frame;
        constexpr u64 TEXTURE = 0xC0FFEEu;
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            paint.image(TEXTURE, rect{math::vec2(10.4f, 20.6f), math::vec2(110.4f, 70.6f)}, math::vec2(0.25f, 0.5f),
              math::vec2(0.75f, 1.0f));
            paint.image(0, rect{math::vec2(0.0f), math::vec2(50.0f)});
            paint.image(TEXTURE, rect{math::vec2(50.0f), math::vec2(50.0f)});
            paint.image(TEXTURE, rect{math::vec2(0.0f), math::vec2(std::numeric_limits<f32>::infinity())});
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        usize commands = 0;
        u32 first = 0;
        u32 count = 0;
        for (const ImDrawCmd &command : drawList.CmdBuffer) {
            if (static_cast<u64>(command.GetTexID()) == TEXTURE) {
                ++commands;
                first = command.IdxOffset;
                count = command.ElemCount;
            }
        }
        REQUIRE(commands == 1);
        // One quad: six indices, four vertices at the snapped corners, white, with the uv given.
        CHECK(count == 6);
        f32 minX = std::numeric_limits<f32>::max();
        f32 maxY = std::numeric_limits<f32>::lowest();
        f32 minU = std::numeric_limits<f32>::max();
        f32 maxV = std::numeric_limits<f32>::lowest();
        for (u32 offset = 0; offset < count; ++offset) {
            const ImDrawVert &vertex = drawList.VtxBuffer[drawList.IdxBuffer[static_cast<int>(first + offset)]];
            CHECK(vertex.col == IM_COL32_WHITE);
            minX = std::min(minX, vertex.pos.x);
            maxY = std::max(maxY, vertex.pos.y);
            minU = std::min(minU, vertex.uv.x);
            maxV = std::max(maxV, vertex.uv.y);
        }
        CHECK(minX == 10.0f);
        CHECK(maxY == 71.0f);
        CHECK(minU == 0.25f);
        CHECK(maxV == 1.0f);
    }

    TEST_CASE("painter::icon - a quarter turn points chevron.down right about its square's centre") {
        kit_test::kit_test_frame frame;
        const math::vec2 corner(40.0f, 40.0f);
        const f32 size = 10.0f;
        const theme_colour muted = token_colour(frame, colour_token::MUTED);
        const auto drawn = [&](icon_turn turn) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().icon("chevron.down", corner, size, colour_token::MUTED, turn);
            });
            return kit_test::vertex_bounds(kit_test::window_draw_list(window), muted);
        };
        const rect down = drawn(icon_turn::NONE);
        const rect right = drawn(icon_turn::QUARTER);
        // Wider than tall pointing down; turned, taller than wide, the same extents swapped about the centre.
        CHECK(down.width() > down.height());
        CHECK(right.height() > right.width());
        CHECK(right.width() == doctest::Approx(down.height()));
        CHECK(right.height() == doctest::Approx(down.width()));
        const math::vec2 centre = corner + math::vec2(size * 0.5f, size * 0.5f);
        CHECK(right.centre().y == doctest::Approx(centre.y).epsilon(0.02));
        CHECK(right.min.x >= corner.x - 1.0f);
        CHECK(right.max.x <= corner.x + size + 1.0f);
        // The arrow's point, its lowest vertex pointing down, is its rightmost turned.
        CHECK(right.max.x - centre.x == doctest::Approx(down.max.y - centre.y).epsilon(0.05));
        // Without a turn the overload draws as the plain one.
        const ImGuiWindow *plain = frame.frame([&] {
            painter::window().icon("chevron.down", corner, size, colour_token::MUTED);
        });
        CHECK(kit_test::vertex_bounds(kit_test::window_draw_list(plain), muted) == down);
    }

    TEST_CASE("painter::icon - a half turn points chevron.down up about its square's centre (an open dropdown)") {
        kit_test::kit_test_frame frame;
        const math::vec2 corner(40.0f, 40.0f);
        const f32 size = 10.0f;
        const theme_colour muted = token_colour(frame, colour_token::MUTED);
        const auto drawn = [&](icon_turn turn) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().icon("chevron.down", corner, size, colour_token::MUTED, turn);
            });
            return kit_test::vertex_bounds(kit_test::window_draw_list(window), muted);
        };
        const rect down = drawn(icon_turn::NONE);
        const rect up = drawn(icon_turn::HALF);
        // The same extents turned about the square's centre: the point, lowest down, is highest up.
        const math::vec2 centre = corner + math::vec2(size * 0.5f, size * 0.5f);
        CHECK(up.width() == doctest::Approx(down.width()));
        CHECK(up.height() == doctest::Approx(down.height()));
        CHECK(up.min.x == doctest::Approx(centre.x * 2.0f - down.max.x));
        CHECK(up.min.y == doctest::Approx(centre.y * 2.0f - down.max.y));
        CHECK(up.max.y == doctest::Approx(centre.y * 2.0f - down.min.y));
        // The apex: the mean height of the vertices on the chevron's middle line, below its middle pointing down and
        // above it turned (its extents alone match when it is centred in its square).
        const ImU32 packed = IM_COL32(muted.r, muted.g, muted.b, muted.a);
        const auto apex_side = [&](icon_turn turn) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().icon("chevron.down", corner, size, colour_token::MUTED, turn);
            });
            const ImDrawList &list = kit_test::window_draw_list(window);
            const rect bounds = kit_test::vertex_bounds(list, muted);
            f32 sum = 0.0f;
            int count = 0;
            for (const ImDrawVert &vertex : list.VtxBuffer) {
                if (vertex.col == packed && std::abs(vertex.pos.x - bounds.centre().x) < 1.0f) {
                    sum += vertex.pos.y;
                    ++count;
                }
            }
            REQUIRE(count > 0);
            return sum / static_cast<f32>(count) - bounds.centre().y;
        };
        CHECK(apex_side(icon_turn::NONE) > 0.0f);
        CHECK(apex_side(icon_turn::HALF) < 0.0f);
    }

    TEST_CASE("painter::dashed_line - dashes from its start along an axis, crisp, in either direction") {
        kit_test::kit_test_frame frame;
        const theme_colour colour = token_colour(frame, colour_token::FRAME);
        const auto dashes_of = [&](const math::vec2 &from, const math::vec2 &to, f32 dash, f32 gap) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().dashed_line(from, to, colour_token::FRAME, dash, gap);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            std::vector<rect> quads = {};
            for (int index = 0; index + 3 < drawList.VtxBuffer.Size; ++index) {
                const ImDrawVert &first = drawList.VtxBuffer[index];
                if (first.col != IM_COL32(colour.r, colour.g, colour.b, colour.a)) {
                    continue;
                }
                const ImDrawVert &third = drawList.VtxBuffer[index + 2];
                quads.push_back(rect{math::vec2(first.pos.x, first.pos.y), math::vec2(third.pos.x, third.pos.y)});
                index += 3;
            }
            return quads;
        };
        // A 20 px line in 3 px dashes and 3 px gaps: dashes at 0, 6, 12 and 18 (the last cut to 2 px), one pixel tall
        // on whole pixels.
        const std::vector<rect> right = dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 3.0f, 3.0f);
        REQUIRE(right.size() == 4);
        CHECK(right[0] == rect{math::vec2(10.0f, 20.0f), math::vec2(13.0f, 21.0f)});
        CHECK(right[1] == rect{math::vec2(16.0f, 20.0f), math::vec2(19.0f, 21.0f)});
        CHECK(right[3] == rect{math::vec2(28.0f, 20.0f), math::vec2(30.0f, 21.0f)});
        // Drawn from the other end, its first dash is at that end.
        const std::vector<rect> left = dashes_of(math::vec2(30.0f, 20.0f), math::vec2(10.0f, 20.0f), 3.0f, 3.0f);
        REQUIRE(left.size() == 4);
        CHECK(left[0] == rect{math::vec2(27.0f, 20.0f), math::vec2(30.0f, 21.0f)});
        CHECK(left[3] == rect{math::vec2(10.0f, 20.0f), math::vec2(12.0f, 21.0f)});
        // Down a column, its ends snapped to whole pixels.
        const std::vector<rect> down = dashes_of(math::vec2(40.4f, 10.4f), math::vec2(40.4f, 19.6f), 4.0f, 2.0f);
        REQUIRE(down.size() == 2);
        CHECK(down[0] == rect{math::vec2(40.0f, 10.0f), math::vec2(41.0f, 14.0f)});
        CHECK(down[1] == rect{math::vec2(40.0f, 16.0f), math::vec2(41.0f, 20.0f)});
        // A dash or gap longer than the line: one dash covers it; a dash under a pixel is a pixel.
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 1.0e9f, 3.0f).size() == 1);
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 0.01f, 0.0f).size() == 20);
        // Nothing without length, without a dash, or with a coordinate that is not finite.
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(10.0f, 20.0f), 3.0f, 3.0f).empty());
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 0.0f, 3.0f).empty());
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(dashes_of(math::vec2(nan, 20.0f), math::vec2(30.0f, 20.0f), 3.0f, 3.0f).empty());
    }

    TEST_CASE("painter::dashed_line - a phase runs the pattern on from the line before, its dashes kept whole") {
        // The Scene view's trigger outlines (prelanding scene-6): a circle drawn as short lines passes on the length
        // drawn so far, so its dashes run on across the joins instead of each short line starting with a dash.
        kit_test::kit_test_frame frame;
        const theme_colour colour = token_colour(frame, colour_token::FRAME);
        const auto dashes_of = [&](const math::vec2 &from, const math::vec2 &to, f32 phase) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().dashed_line(from, to, colour_token::FRAME, 3.0f, 3.0f, 0.0f, phase);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            std::vector<rect> quads = {};
            for (int index = 0; index + 3 < drawList.VtxBuffer.Size; ++index) {
                const ImDrawVert &first = drawList.VtxBuffer[index];
                if (first.col != IM_COL32(colour.r, colour.g, colour.b, colour.a)) {
                    continue;
                }
                const ImDrawVert &third = drawList.VtxBuffer[index + 2];
                quads.push_back(rect{math::vec2(first.pos.x, first.pos.y), math::vec2(third.pos.x, third.pos.y)});
                index += 3;
            }
            return quads;
        };
        // 2 px into the pattern: the dash's last pixel, a gap, then whole dashes from 14.
        const std::vector<rect> on = dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 2.0f);
        REQUIRE(on.size() == 4);
        CHECK(on[0] == rect{math::vec2(10.0f, 20.0f), math::vec2(11.0f, 21.0f)});
        CHECK(on[1] == rect{math::vec2(14.0f, 20.0f), math::vec2(17.0f, 21.0f)});
        CHECK(on[3] == rect{math::vec2(26.0f, 20.0f), math::vec2(29.0f, 21.0f)});
        // A phase of whole periods is none; one in a gap starts with the gap's rest.
        const std::vector<rect> whole = dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 12.0f);
        REQUIRE_FALSE(whole.empty());
        CHECK(whole.front() == rect{math::vec2(10.0f, 20.0f), math::vec2(13.0f, 21.0f)});
        const std::vector<rect> gap = dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), 4.0f);
        REQUIRE_FALSE(gap.empty());
        CHECK(gap.front() == rect{math::vec2(12.0f, 20.0f), math::vec2(15.0f, 21.0f)});
        // A line shorter than a dash: in a gap it draws nothing; without a phase it is one dash, its whole length.
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(12.0f, 20.0f), 4.0f).empty());
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(12.0f, 20.0f), 0.0f).size() == 1);
        // Slanted too: in a gap, nothing; a phase that is not a number counts as none.
        CHECK(dashes_of(math::vec2(10.0f, 20.0f), math::vec2(11.0f, 21.0f), 4.0f).empty());
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const std::vector<rect> plain = dashes_of(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 20.0f), nan);
        REQUIRE_FALSE(plain.empty());
        CHECK(plain.front() == rect{math::vec2(10.0f, 20.0f), math::vec2(13.0f, 21.0f)});
    }

    TEST_CASE("painter::dashed_line - a slanted line is stroked dash by dash on the line, only where the clip shows") {
        kit_test::kit_test_frame frame;
        const theme_colour colour = token_colour(frame, colour_token::FRAME);
        const auto drawn = [&](const math::vec2 &from, const math::vec2 &to) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().dashed_line(from, to, colour_token::FRAME, 3.0f, 3.0f);
            });
            return window;
        };
        // A diagonal 30, 40 long (50 px): every vertex of its dashes within the stroke's width of the line.
        const ImGuiWindow *window = drawn(math::vec2(100.0f, 100.0f), math::vec2(130.0f, 140.0f));
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        usize vertices = 0;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            if (vertex.col != IM_COL32(colour.r, colour.g, colour.b, colour.a)) {
                continue;
            }
            ++vertices;
            // The distance from the line through the two ends: |40 x - 30 y + c| / 50.
            const f32 distance = std::abs(40.0f * (vertex.pos.x - 100.0f) - 30.0f * (vertex.pos.y - 100.0f)) / 50.0f;
            // ImGui draws a 1 px anti-aliased line as a quad 1.5 px either side of its centre, half a pixel off.
            CHECK(distance <= 2.5f);
            CHECK(vertex.pos.y >= 98.0f);
            CHECK(vertex.pos.y <= 142.0f);
        }
        CHECK(vertices > 0);
        const rect extent = kit_test::vertex_bounds(drawList, colour);
        CHECK(extent.min.y <= 101.0f);
        // Two million pixels long across the window: only the dashes the window's clip shows are written.
        const ImGuiWindow *longWindow = drawn(math::vec2(-1.0e6f, -1.0e6f), math::vec2(1.0e6f, 1.0e6f + 1.0f));
        const usize longVertices = kit_test::count_vertices(kit_test::window_draw_list(longWindow), colour);
        CHECK(longVertices > 0);
        CHECK(longVertices < 2000);
        // Wholly outside the clip: nothing.
        const ImGuiWindow *outside = drawn(math::vec2(-500.0f, -400.0f), math::vec2(-300.0f, -250.0f));
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(outside), colour) == 0);
    }

    TEST_CASE("painter::circle - an outline inside the disc dot() fills, nothing for a diameter under its width") {
        kit_test::kit_test_frame frame;
        const theme_colour ring = token_colour(frame, colour_token::STRONG);
        const theme_colour fill = token_colour(frame, colour_token::PLAY);
        const ImGuiWindow *window = frame.frame([] {
            const painter paint = painter::window();
            paint.dot(math::vec2(100.0f, 100.0f), 14.0f, colour_token::PLAY);
            paint.circle(math::vec2(100.0f, 100.0f), 14.0f, colour_token::STRONG);
            paint.circle(math::vec2(300.0f, 300.0f), 2.0f, colour_token::STRONG, 2.0f);
            paint.circle(math::vec2(300.0f, 300.0f), std::numeric_limits<f32>::infinity(), colour_token::STRONG);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const rect disc = kit_test::vertex_bounds(drawList, fill);
        const rect outline = kit_test::vertex_bounds(drawList, ring);
        // The ring lies on the disc's edge, about the same centre: ImGui draws a 1 px anti-aliased line as a quad
        // 1.5 px either side of its centre line, half a pixel inside the disc's 7 px radius.
        CHECK(kit_test::near(outline, disc, 1.5f));
        CHECK(outline.centre().x == doctest::Approx(disc.centre().x).epsilon(0.01));
        CHECK(outline.centre().y == doctest::Approx(disc.centre().y).epsilon(0.01));
        CHECK(outline.max.x <= 108.0f);
        CHECK(outline.min.x >= 92.0f);
        // The degenerate circles drew nothing near (300, 300).
        CHECK(outline.max.y < 200.0f);
    }

    TEST_CASE("clip_scope - narrows what a painter draws to a rectangle for its lifetime, nothing for an empty one") {
        kit_test::kit_test_frame frame;
        const theme_colour colour = token_colour(frame, colour_token::PLAY);
        rect inside = {};
        rect after = {};
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            const ImDrawList &drawList = *paint.draw_list();
            {
                const clip_scope clip(paint, rect{math::vec2(50.2f, 60.0f), math::vec2(150.0f, 160.6f)});
                inside = rect{
                  math::vec2(drawList.GetClipRectMin().x, drawList.GetClipRectMin().y),
                  math::vec2(drawList.GetClipRectMax().x, drawList.GetClipRectMax().y)
                };
                paint.fill(rect::at(math::vec2(0.0f, 0.0f), math::vec2(400.0f, 400.0f)), colour_token::PLAY);
            }
            after = rect{
              math::vec2(drawList.GetClipRectMin().x, drawList.GetClipRectMin().y),
              math::vec2(drawList.GetClipRectMax().x, drawList.GetClipRectMax().y)
            };
            {
                // Intersected with the clip in force: a rectangle past the window keeps the window's edge.
                const clip_scope wide(paint, rect{math::vec2(-100.0f), math::vec2(5000.0f)});
                CHECK(drawList.GetClipRectMax().x <= after.max.x);
            }
            {
                // A rectangle without area shows nothing.
                const clip_scope empty(paint, rect{math::vec2(10.0f), math::vec2(10.0f, 40.0f)});
                CHECK_FALSE(drawList.GetClipRectMax().x > drawList.GetClipRectMin().x);
            }
        });
        // Snapped to whole pixels while it lives, the window's own clip after it.
        CHECK(inside == rect{math::vec2(50.0f, 60.0f), math::vec2(150.0f, 161.0f)});
        CHECK(after == rect{math::vec2(0.0f, 0.0f), math::vec2(800.0f, 600.0f)});
        // The fill's draw command carries the narrowed clip.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        bool clipped = false;
        for (const ImDrawCmd &command : drawList.CmdBuffer) {
            if (command.ElemCount > 0 && command.ClipRect.x == 50.0f && command.ClipRect.w == 161.0f) {
                clipped = true;
            }
        }
        CHECK(clipped);
        CHECK(kit_test::count_vertices(drawList, colour) == 4);
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4: four-corner gradients and polylines

TEST_SUITE("editor/kit/paint") {
    TEST_CASE("painter::fill_gradient - a snapped quad with its four corners' literal colours, nothing when clear") {
        kit_test::kit_test_frame frame;
        const theme_colour red = {255, 0, 0, 255};
        const theme_colour green = {0, 255, 0, 255};
        const theme_colour blue = {0, 0, 255, 255};
        const theme_colour clear = {0, 0, 0, 0};
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            paint.fill_gradient(rect{math::vec2(10.2f, 20.6f), math::vec2(110.4f, 60.5f)}, red, green, blue, clear);
        });
        const ImDrawList &list = kit_test::window_draw_list(window);
        CHECK(kit_test::vertex_bounds(list, red) == rect{math::vec2(10.0f, 21.0f), math::vec2(10.0f, 21.0f)});
        CHECK(kit_test::vertex_bounds(list, green) == rect{math::vec2(110.0f, 21.0f), math::vec2(110.0f, 21.0f)});
        CHECK(kit_test::vertex_bounds(list, blue) == rect{math::vec2(110.0f, 61.0f), math::vec2(110.0f, 61.0f)});
        const int before = list.VtxBuffer.Size;
        const ImGuiWindow *empty = frame.frame([&] {
            const painter paint = painter::window();
            paint.fill_gradient(rect{math::vec2(10.0f, 20.0f), math::vec2(110.0f, 60.0f)}, clear, clear, clear, clear);
            paint.fill_gradient(rect{}, red, red, red, red);
        });
        CHECK(kit_test::window_draw_list(empty).VtxBuffer.Size <= before - 4);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(empty), red) == 0);
    }

    TEST_CASE("painter::polygon - a filled convex shape with an outline, each left out by a clear colour") {
        kit_test::kit_test_frame frame;
        const std::array<math::vec2, 3> points = {
            math::vec2(60.0f, 10.0f), math::vec2(110.0f, 50.0f), math::vec2(10.0f, 50.0f),
        };
        const auto drawn = [&](colour_token fill, colour_token edge) {
            const ImGuiWindow *window = frame.frame([&] {
                painter::window().polygon(points, fill, edge, 2.0f);
            });
            const ImDrawList &list = kit_test::window_draw_list(window);
            return std::pair(
              kit_test::count_vertices(list, token_colour(frame, colour_token::CONTROL)),
              kit_test::count_vertices(list, token_colour(frame, colour_token::ACCENT))
            );
        };
        const auto both = drawn(colour_token::CONTROL, colour_token::ACCENT);
        CHECK(both.first > 0);
        CHECK(both.second > 0);
        const auto filled = drawn(colour_token::CONTROL, colour_token::CLEAR);
        CHECK(filled.first == both.first);
        CHECK(filled.second == 0);
        const auto outlined = drawn(colour_token::CLEAR, colour_token::ACCENT);
        CHECK(outlined.first == 0);
        CHECK(outlined.second == both.second);
        const ImGuiWindow *none = frame.frame([&] {
            const f32 nan = std::numeric_limits<f32>::quiet_NaN();
            const std::array<math::vec2, 3> broken = {points[0], points[1], math::vec2(nan, 50.0f)};
            const painter paint = painter::window();
            paint.polygon(std::span<const math::vec2>(points.data(), 2), colour_token::ACCENT, colour_token::ACCENT);
            paint.polygon(broken, colour_token::ACCENT, colour_token::ACCENT);
        });
        const theme_colour accent = token_colour(frame, colour_token::ACCENT);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(none), accent) == 0);
    }

    TEST_CASE("painter::polyline - an open anti-aliased line through the points, nothing for fewer than two") {
        kit_test::kit_test_frame frame;
        const std::array<math::vec2, 3> points = {
            math::vec2(10.0f, 50.0f), math::vec2(60.0f, 10.0f), math::vec2(110.0f, 50.0f),
        };
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            paint.polyline(points, colour_token::ACCENT, 2.0f);
        });
        const theme_colour accent = token_colour(frame, colour_token::ACCENT);
        const rect drawn = kit_test::vertex_bounds(kit_test::window_draw_list(window), accent);
        CHECK(drawn.min.x <= 11.0f);
        CHECK(drawn.max.x >= 109.0f);
        CHECK(drawn.min.y <= 11.0f);
        CHECK(drawn.max.y >= 49.0f);
        // Fewer than two points, a point that is not finite, a clear token: nothing.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const std::array<math::vec2, 2> broken = {math::vec2(10.0f, 10.0f), math::vec2(nan, 20.0f)};
        const ImGuiWindow *none = frame.frame([&] {
            const painter paint = painter::window();
            paint.polyline(std::span<const math::vec2>(points.data(), 1), colour_token::ACCENT);
            paint.polyline(broken, colour_token::ACCENT);
            paint.polyline(points, colour_token::CLEAR);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(none), accent) == 0);
        // Steady lines allocate nothing: segment by segment into the draw list, whose buffers keep their memory from
        // a frame that drew as much (the warm-up draws two lines, the checked frame a second one after one).
        (void) frame.frame([&] {
            const painter paint = painter::window();
            paint.polyline(points, colour_token::ACCENT);
            paint.polyline(points, colour_token::ACCENT);
        });
        (void) frame.frame([&] {
            const painter paint = painter::window();
            paint.polyline(points, colour_token::ACCENT);
            CONJURE_CHECK_NO_ALLOCATIONS(paint.polyline(points, colour_token::ACCENT));
        });
    }
}

// The chrome fills' geometry (moved with the theme applier's fill_theme_rect, which only called paint_theme_fill):
// CSS's linear gradient at any angle, the farthest-corner radial gradient, a fill of fewer than two stops drawn flat

namespace {
    [[nodiscard]] theme_colour parsed_colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE(parsed.has_value());
        return *parsed;
    }

    /// <summary>
    /// A theme colour as ImGui packs it in a vertex (straight alpha, sRGB as written).
    /// </summary>
    [[nodiscard]] ImU32 packed(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    /// <summary>
    /// One channel of a packed ImGui colour (0 red, 1 green, 2 blue, 3 alpha).
    /// </summary>
    [[nodiscard]] i32 channel(ImU32 colour, u32 index) noexcept {
        return static_cast<i32>((colour >> (index * 8)) & 0xFFu);
    }

    /// <summary>
    /// True when two packed colours differ by at most one step per channel (rounding of interpolated values).
    /// </summary>
    [[nodiscard]] bool close(ImU32 left, ImU32 right) noexcept {
        for (u32 index = 0; index < 4; ++index) {
            if (std::abs(channel(left, index) - channel(right, index)) > 1) {
                return false;
            }
        }
        return true;
    }

    /// <summary>
    /// The colour of a gradient at a parameter, as CSS defines it: the end colours outside the stops, linear between.
    /// </summary>
    [[nodiscard]] ImU32 expected_at(const std::vector<theme_gradient_stop> &stops, f32 parameter) {
        if (parameter <= stops.front().position) {
            return packed(stops.front().colour);
        }
        for (usize index = 0; index + 1 < stops.size(); ++index) {
            const theme_gradient_stop &from = stops[index];
            const theme_gradient_stop &to = stops[index + 1];
            if (parameter <= to.position) {
                const f32 fraction = (parameter - from.position) / std::max(to.position - from.position, 1.0e-6f);
                return packed(mix_theme_colours(from.colour, to.colour, fraction));
            }
        }
        return packed(stops.back().colour);
    }

    /// <summary>
    /// The vertices a fill wrote into the kit frame's window: [first, last) of its draw list, and what it returned.
    /// </summary>
    struct fill_capture {
        const ImGuiWindow *window = nullptr;
        int first = 0;
        int last = 0;
        u32 written = 0;
    };

    template <typename DrawFunction>
    [[nodiscard]] fill_capture capture_fill(kit_test::kit_test_frame &frame, DrawFunction &&draw) {
        fill_capture capture = {};
        capture.window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            capture.first = drawList.VtxBuffer.Size;
            capture.written = draw(drawList);
            capture.last = drawList.VtxBuffer.Size;
        });
        return capture;
    }

    [[nodiscard]] theme_fill linear_fill(f32 angle, std::vector<theme_gradient_stop> stops) {
        theme_fill fill = {};
        fill.kind = theme_fill_kind::LINEAR;
        fill.angle = angle;
        fill.stops = std::move(stops);
        return fill;
    }

    [[nodiscard]] theme_fill radial_fill(math::vec2 centre, std::vector<theme_gradient_stop> stops) {
        theme_fill fill = {};
        fill.kind = theme_fill_kind::RADIAL;
        fill.centre = centre;
        fill.stops = std::move(stops);
        return fill;
    }
}

TEST_SUITE("editor/kit/paint") {
    TEST_CASE("paint_theme_fill - a flat fill is one rectangle in its colour, an empty rectangle draws nothing") {
        kit_test::kit_test_frame frame;
        theme_fill fill = {};
        fill.colour = parsed_colour("#204060");
        const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
            const u32 empty = paint_theme_fill(drawList, rect{math::vec2(10.0f), math::vec2(10.0f, 50.0f)}, fill);
            CHECK(empty == 0);
            return paint_theme_fill(drawList, rect{math::vec2(10.0f), math::vec2(110.0f, 60.0f)}, fill);
        });
        CHECK(drawn.written == 4);
        const ImDrawList &list = kit_test::window_draw_list(drawn.window);
        for (int index = drawn.first; index < drawn.last; ++index) {
            CHECK(list.VtxBuffer[index].col == packed(fill.colour));
        }
    }

    TEST_CASE("paint_theme_fill - a fill with fewer than two stops is drawn flat") {
        kit_test::kit_test_frame frame;
        theme_fill fill = linear_fill(90.0f, {theme_gradient_stop{parsed_colour("#ff0000"), 0.3f}});
        const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
            return paint_theme_fill(drawList, rect{math::vec2(0.0f), math::vec2(100.0f)}, fill);
        });
        CHECK(drawn.written == 4);
        CHECK(kit_test::window_draw_list(drawn.window).VtxBuffer[drawn.first].col == packed(parsed_colour("#ff0000")));
    }

    TEST_CASE("paint_theme_fill - a linear gradient at 0 degrees runs from the bottom edge to the top edge") {
        kit_test::kit_test_frame frame;
        const std::vector<theme_gradient_stop> stops = {
            theme_gradient_stop{parsed_colour("#ff0000"), 0.0f},
            theme_gradient_stop{parsed_colour("#0000ff"), 1.0f},
        };
        const theme_fill fill = linear_fill(0.0f, stops);
        const math::vec2 min(100.0f, 100.0f);
        const math::vec2 max(300.0f, 200.0f);
        const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
            return paint_theme_fill(drawList, rect{min, max}, fill);
        });
        // One band between the two stops: one quad.
        CHECK(drawn.written == 4);
        const ImDrawList &list = kit_test::window_draw_list(drawn.window);
        for (int index = drawn.first; index < drawn.last; ++index) {
            const ImDrawVert &vertex = list.VtxBuffer[index];
            CAPTURE(vertex.pos.x);
            CAPTURE(vertex.pos.y);
            const f32 parameter = (max.y - vertex.pos.y) / (max.y - min.y);
            CHECK(close(vertex.col, expected_at(stops, parameter)));
            if (vertex.pos.y == max.y) {
                CHECK(vertex.col == packed(stops.front().colour));
            }
            if (vertex.pos.y == min.y) {
                CHECK(vertex.col == packed(stops.back().colour));
            }
        }
    }

    TEST_CASE("paint_theme_fill - a linear gradient at 45 degrees runs from the bottom-left to the top-right corner") {
        kit_test::kit_test_frame frame;
        const std::vector<theme_gradient_stop> stops = {
            theme_gradient_stop{parsed_colour("#ff0000"), 0.0f},
            theme_gradient_stop{parsed_colour("#00ff00"), 0.4f},
            theme_gradient_stop{parsed_colour("#00ff00"), 0.6f},
            theme_gradient_stop{parsed_colour("#0000ff"), 1.0f},
        };
        const theme_fill fill = linear_fill(45.0f, stops);
        const math::vec2 min(0.0f, 0.0f);
        const math::vec2 max(200.0f, 100.0f);
        const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
            return paint_theme_fill(drawList, rect{min, max}, fill);
        });
        // Three bands, each a convex piece of the rectangle: at most six corners each.
        CHECK(drawn.written >= 9);
        CHECK(drawn.written <= 18);
        // The CSS gradient line through the centre, as long as the rectangle's extent along it.
        const f32 radians = 45.0f * std::numbers::pi_v<f32> / 180.0f;
        const math::vec2 direction(std::sin(radians), -std::cos(radians));
        const f32 length = std::abs(200.0f * direction.x) + std::abs(100.0f * direction.y);
        const math::vec2 start = math::vec2(100.0f, 50.0f) - direction * (length * 0.5f);
        bool sawFirst = false;
        bool sawLast = false;
        const ImDrawList &list = kit_test::window_draw_list(drawn.window);
        for (int index = drawn.first; index < drawn.last; ++index) {
            const ImDrawVert &vertex = list.VtxBuffer[index];
            CAPTURE(vertex.pos.x);
            CAPTURE(vertex.pos.y);
            CHECK(vertex.pos.x >= min.x - 0.01f);
            CHECK(vertex.pos.x <= max.x + 0.01f);
            CHECK(vertex.pos.y >= min.y - 0.01f);
            CHECK(vertex.pos.y <= max.y + 0.01f);
            const math::vec2 offset = math::vec2(vertex.pos.x, vertex.pos.y) - start;
            const f32 parameter = (offset.x * direction.x + offset.y * direction.y) / length;
            CHECK(close(vertex.col, expected_at(stops, parameter)));
            if (vertex.pos.x == min.x && vertex.pos.y == max.y) {
                CHECK(vertex.col == packed(stops.front().colour));
                sawFirst = true;
            }
            if (vertex.pos.x == max.x && vertex.pos.y == min.y) {
                CHECK(vertex.col == packed(stops.back().colour));
                sawLast = true;
            }
        }
        CHECK(sawFirst);
        CHECK(sawLast);
    }

    TEST_CASE("paint_theme_fill - a radial gradient is a fan and rings around the centre, clipped to the rectangle") {
        kit_test::kit_test_frame frame;
        const math::vec2 min(40.0f, 20.0f);
        const math::vec2 max(240.0f, 120.0f);
        const theme_colour white = parsed_colour("#ffffff");
        const theme_colour grey = parsed_colour("#808080");
        const theme_colour black = parsed_colour("#000000");

        SUBCASE("two stops: one fan") {
            const theme_fill fill = radial_fill(math::vec2(0.5f, 0.5f), {{white, 0.0f}, {black, 1.0f}});
            const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
                return paint_theme_fill(drawList, rect{min, max}, fill);
            });
            CHECK(drawn.written == 1 + kit::RADIAL_FILL_SEGMENTS);
            const ImDrawList &list = kit_test::window_draw_list(drawn.window);
            const ImDrawVert &centre = list.VtxBuffer[drawn.first];
            CHECK(centre.pos.x == doctest::Approx(140.0f));
            CHECK(centre.pos.y == doctest::Approx(70.0f));
            CHECK(centre.col == packed(white));
            // The ring passes through the farthest corner: (100, 50) from the centre scaled by the square root of 2.
            const ImDrawVert &right = list.VtxBuffer[drawn.first + 1];
            CHECK(right.pos.x == doctest::Approx(140.0f + 100.0f * std::numbers::sqrt2_v<f32>));
            CHECK(right.col == packed(black));
            // Drawn under the rectangle as its clip rectangle.
            const auto clipped_to_rectangle = [&](const ImDrawCmd &command) {
                return command.ClipRect.x == min.x && command.ClipRect.y == min.y && command.ClipRect.z == max.x &&
                  command.ClipRect.w == max.y && command.ElemCount >= kit::RADIAL_FILL_SEGMENTS * 3;
            };
            const bool clipped = std::any_of(list.CmdBuffer.begin(), list.CmdBuffer.end(), clipped_to_rectangle);
            CHECK(clipped);
        }
        SUBCASE("three stops: a fan and a shared ring") {
            const theme_fill fill = radial_fill(math::vec2(0.25f, 0.0f), {{white, 0.0f}, {grey, 0.55f}, {black, 1.0f}});
            const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
                return paint_theme_fill(drawList, rect{min, max}, fill);
            });
            CHECK(drawn.written == 1 + 2 * kit::RADIAL_FILL_SEGMENTS);
            const ImDrawList &list = kit_test::window_draw_list(drawn.window);
            CHECK(list.VtxBuffer[drawn.first].pos.x == doctest::Approx(90.0f));
            CHECK(list.VtxBuffer[drawn.first].pos.y == doctest::Approx(20.0f));
            CHECK(list.VtxBuffer[drawn.first + 1].col == packed(grey));
            CHECK(list.VtxBuffer[drawn.last - 1].col == packed(black));
        }
        SUBCASE("a hard edge and stops inside: the end colours hold beyond the stops") {
            const theme_fill fill = radial_fill(math::vec2(0.5f, 0.5f), {{white, 0.2f}, {grey, 0.5f}, {black, 0.5f}});
            const fill_capture drawn = capture_fill(frame, [&](ImDrawList &drawList) {
                return paint_theme_fill(drawList, rect{min, max}, fill);
            });
            // A white disc to 0.2, a ring to grey at 0.5 sharing the disc's edge, then black from a ring of its own
            // at 0.5 (the hard edge) to the farthest corner.
            CHECK(drawn.written == 1 + kit::RADIAL_FILL_SEGMENTS * 4);
            const ImDrawList &list = kit_test::window_draw_list(drawn.window);
            u32 blacks = 0;
            for (int index = drawn.first; index < drawn.last; ++index) {
                blacks += list.VtxBuffer[index].col == packed(black) ? 1u : 0u;
            }
            CHECK(blacks == 2 * kit::RADIAL_FILL_SEGMENTS);
        }
    }
}

TEST_SUITE("editor/kit/paint") {
    TEST_CASE("cuts_text - a text wider than its rectangle past the edges' rounding, or a rectangle without width") {
        CHECK_FALSE(cuts_text(50.0f, 60.0f));
        CHECK_FALSE(cuts_text(60.0f, 60.0f));
        // A rectangle measured for the text comes out a few ulps narrower: it still fits.
        CHECK_FALSE(cuts_text(60.0f + 1.0f / 32.0f, 60.0f));
        CHECK(cuts_text(60.5f, 60.0f));
        CHECK(cuts_text(1.0f, 0.0f));
        CHECK(cuts_text(0.0f, -1.0f));
        CHECK(cuts_text(1.0f, std::numeric_limits<f32>::quiet_NaN()));
    }
}
