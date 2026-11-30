#include "conjure/testing/doctest.h"

#include "conjure/testing/soft_raster.h"

#include "kit/support/kit_test_support.h"

#include "editor/kit/shaded_line.h"

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <limits>

// editor/kit/shaded_line.h (docs/design/04b_editor_widget_kit.md 3.16.12, the Scene view's grid): a line in literal
// colours that change from one end to the other, anti-aliased as ImGui's own lines are, cut by the clip, nothing for a
// line that cannot show. Looked at through the vertices it writes in a headless frame and through soft_raster.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr theme_colour WARM = {200, 100, 50, 255};
    constexpr theme_colour COOL = {50, 100, 200, 255};

    [[nodiscard]] ImU32 packed(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    [[nodiscard]] ImU32 clear(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, 0);
    }

    /// <summary>
    /// The vertices of a draw list from index 'first' on in exactly this packed colour.
    /// </summary>
    [[nodiscard]] usize vertices_from(const ImDrawList &drawList, usize first, ImU32 colour) {
        usize count = 0;
        for (int index = static_cast<int>(first); index < drawList.VtxBuffer.Size; ++index) {
            count += drawList.VtxBuffer[index].col == colour ? 1u : 0u;
        }
        return count;
    }
}

TEST_SUITE("editor/kit/shaded_line") {

    TEST_CASE("paint_shaded_line - each end in its own colour, clear a fringe out on either side when anti-aliased") {
        kit_test::kit_test_frame frame;
        u32 written = 0;
        usize first = 0;
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            first = static_cast<usize>(paint.draw_list()->VtxBuffer.Size);
            written = paint_shaded_line(paint, math::vec2(100.0f, 100.0f), math::vec2(300.0f, 100.0f), WARM, COOL);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // A 1 px line (LINE_WIDTH) with ImGui's 1 px fringe: its centre in colour, a clear vertex a fringe either side,
        // at each end.
        REQUIRE((drawList.Flags & ImDrawListFlags_AntiAliasedLines) != 0);
        CHECK(written == 6);
        CHECK(static_cast<usize>(drawList.VtxBuffer.Size) - first == 6);
        CHECK(vertices_from(drawList, first, packed(WARM)) == 1);
        CHECK(vertices_from(drawList, first, packed(COOL)) == 1);
        CHECK(vertices_from(drawList, first, clear(WARM)) == 2);
        CHECK(vertices_from(drawList, first, clear(COOL)) == 2);
        for (int index = static_cast<int>(first); index < drawList.VtxBuffer.Size; ++index) {
            const ImDrawVert &vertex = drawList.VtxBuffer[index];
            const bool warmEnd = vertex.col == packed(WARM) || vertex.col == clear(WARM);
            CHECK(vertex.pos.x == doctest::Approx(warmEnd ? 100.0f : 300.0f));
            const bool centre = vertex.col == packed(WARM) || vertex.col == packed(COOL);
            CHECK(std::abs(vertex.pos.y - 100.0f) == doctest::Approx(centre ? 0.0f : drawList._FringeScale));
        }
        // Rasterised: the middle of the line is mixed half way between its ends' colours.
        const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
        const core::rgba8 start = raster.pixel(102, 99);
        const core::rgba8 middle = raster.pixel(200, 99);
        const core::rgba8 end = raster.pixel(298, 99);
        CHECK(start.r > middle.r);
        CHECK(middle.r > end.r);
        CHECK(start.b < middle.b);
        CHECK(middle.b < end.b);
    }

    TEST_CASE("paint_shaded_line - wider than the fringe an opaque core, without anti-aliasing a quad") {
        kit_test::kit_test_frame frame;
        usize first = 0;
        u32 written = 0;
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            first = static_cast<usize>(paint.draw_list()->VtxBuffer.Size);
            written = paint_shaded_line(paint, math::vec2(50.0f, 50.0f), math::vec2(50.0f, 150.0f), WARM, WARM, 3.0f);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // Two opaque vertices a side 1 px (half of 3 less the fringe) off the line, the clear ones a fringe further.
        CHECK(written == 8);
        CHECK(vertices_from(drawList, first, packed(WARM)) == 4);
        CHECK(vertices_from(drawList, first, clear(WARM)) == 4);
        const rect extent = kit_test::vertex_bounds_from(drawList, first);
        CHECK(extent.min.x == doctest::Approx(50.0f - 1.0f - drawList._FringeScale));
        CHECK(extent.max.x == doctest::Approx(50.0f + 1.0f + drawList._FringeScale));

        // Without anti-aliasing: one quad the thickness wide in the ends' colours.
        const ImGuiWindow *plain = frame.frame([&] {
            const painter paint = painter::window();
            ImDrawList &list = *paint.draw_list();
            list.Flags &= ~ImDrawListFlags_AntiAliasedLines;
            first = static_cast<usize>(list.VtxBuffer.Size);
            written = paint_shaded_line(paint, math::vec2(50.0f, 50.0f), math::vec2(50.0f, 150.0f), WARM, COOL, 2.0f);
        });
        const ImDrawList &plainList = kit_test::window_draw_list(plain);
        CHECK(written == 4);
        CHECK(vertices_from(plainList, first, packed(WARM)) == 2);
        CHECK(vertices_from(plainList, first, packed(COOL)) == 2);
        const rect quad = kit_test::vertex_bounds_from(plainList, first);
        CHECK(quad.min.x == doctest::Approx(49.0f));
        CHECK(quad.max.x == doctest::Approx(51.0f));
    }

    TEST_CASE("paint_shaded_line - nothing for a line that cannot show, and only where the clip shows") {
        kit_test::kit_test_frame frame;
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const theme_colour none = {200, 100, 50, 0};
        u32 total = 0;
        (void) frame.frame([&] {
            const painter paint = painter::window();
            total += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(10.0f), WARM, COOL);
            total += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(infinity, 10.0f), WARM, COOL);
            total += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(50.0f), none, none);
            total += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(50.0f), WARM, COOL, infinity);
        });
        CHECK(total == 0);
        // A thickness of zero or less is the LINE_WIDTH metric's, as the painter's lines take it.
        u32 metric = 0;
        (void) frame.frame([&] {
            const painter paint = painter::window();
            metric += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(50.0f), WARM, COOL, 0.0f);
            metric += paint_shaded_line(paint, math::vec2(10.0f), math::vec2(50.0f), WARM, COOL, -2.0f);
        });
        CHECK(metric == 12);
        // Clipped away: written, but the rasterised frame shows nothing of it outside the clip.
        (void) frame.frame([&] {
            const painter paint = painter::window();
            const clip_scope clip(paint, rect{math::vec2(0.0f), math::vec2(100.0f)});
            (void) paint_shaded_line(paint, math::vec2(50.0f, 300.0f), math::vec2(250.0f, 300.0f), WARM, WARM, 4.0f);
        });
        const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
        const core::rgba8 outside = raster.pixel(150, 300);
        CHECK_FALSE((outside.r == WARM.r && outside.g == WARM.g && outside.b == WARM.b));
    }
}
