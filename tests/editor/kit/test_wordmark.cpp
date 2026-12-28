#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"

#include "kit/support/kit_test_support.h"

#include "editor/kit/wordmark.h"

#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <vector>

// editor/kit/wordmark.h (#469): the wordmark's drawings at the sizes the start screen shows them, the flame's gradient,
// the cutting of its mesh and the letters' colour in every theme.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr theme_colour WHITE = {0xff, 0xff, 0xff, 0xff};
    constexpr theme_colour INNER = {0x1a, 0x4e, 0x8e, 0xff};
    constexpr theme_colour OUTER = {0x57, 0x9d, 0xba, 0xff};

    /// <summary>
    /// The area an icon's shapes cover in its viewBox's units, its holes left out: the area of the mesh the registry
    /// draws at 'pixelSize', each triangle by the mean coverage of its corners. Signed: half a pixel of fringe turns
    /// thin triangles of the fill over, and what they cover is covered already.
    /// </summary>
    [[nodiscard]] f32 drawn_area(kit_test::kit_test_frame &frame, std::string_view name, f32 pixelSize) {
        f32 area = 0.0f;
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            const int first = drawList.IdxBuffer.Size;
            const token_set &tokens = frame.kit().tokens();
            (void) frame.kit().icons().draw(drawList, name, math::vec2(0.0f, 0.0f), pixelSize, WHITE, tokens);
            for (int index = first; index + 2 < drawList.IdxBuffer.Size; index += 3) {
                const ImDrawVert &a = drawList.VtxBuffer[drawList.IdxBuffer[index]];
                const ImDrawVert &b = drawList.VtxBuffer[drawList.IdxBuffer[index + 1]];
                const ImDrawVert &c = drawList.VtxBuffer[drawList.IdxBuffer[index + 2]];
                const f32 twice = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
                const u32 alpha = ((a.col >> IM_COL32_A_SHIFT) & 0xFFu) + ((b.col >> IM_COL32_A_SHIFT) & 0xFFu) +
                  ((c.col >> IM_COL32_A_SHIFT) & 0xFFu);
                area += twice * 0.5f * static_cast<f32>(alpha) / (3.0f * 255.0f);
            }
        });
        const icon_definition *icon = frame.kit().icons().find(name);
        REQUIRE(icon != nullptr);
        const f32 unit = pixelSize / std::max(icon->viewBox.width(), icon->viewBox.height());
        return area / (unit * unit);
    }

    /// <summary>
    /// Twice the area of a mesh, and its longest edge.
    /// </summary>
    struct mesh_measure {
        f32 twiceArea = 0.0f;
        f32 longest = 0.0f;
    };

    [[nodiscard]] mesh_measure measure_mesh(const covered_mesh &mesh) {
        mesh_measure result = {};
        for (usize start = 0; start + 2 < mesh.triangles.size(); start += 3) {
            const math::vec2 a = mesh.points[mesh.triangles[start]];
            const math::vec2 b = mesh.points[mesh.triangles[start + 1]];
            const math::vec2 c = mesh.points[mesh.triangles[start + 2]];
            // Signed: a triangle turned over by the cutting would take its area away.
            result.twiceArea += (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            for (const math::vec2 &edge : {b - a, c - b, a - c}) {
                result.longest = std::max(result.longest, std::hypot(edge.x, edge.y));
            }
        }
        return result;
    }
}

TEST_SUITE("editor/kit/wordmark") {

    TEST_CASE("wordmark - #469 its drawings hold every shape and hole at 100, 150 and 200 %, none refused") {
        testing::log_capture log;
        kit_test::kit_test_frame frame(math::vec2(1100.0f, 1100.0f));
        // The areas of the shapes in docs/assets/brand/conjure-wordmark-on-dark.svg in its own units, from its paths:
        // the crescent, the seven letters (the holes of o and e left out) and the sparkle; the flame without its hole.
        // A filled hole or a missing shape is off by more than the half per cent allowed. The flame has one per cent at
        // 512 pixels: flattening its curves to straight lines takes 0.54 % there by itself, measured, and 0.64 % with
        // the soft edge, while its hole filled would add 2.5 %.
        constexpr f32 LETTERS_AREA = 337.4f + 10391.2f + 10164.7f + 9548.0f + 5829.4f + 9557.0f + 5131.7f + 10220.1f +
          2316.9f;
        constexpr f32 FLAME_AREA = 13123.7f;
        for (const f32 size : {512.0f, 768.0f, 1024.0f}) {
            CAPTURE(size);
            CHECK(drawn_area(frame, "brand.wordmark", size) == doctest::Approx(LETTERS_AREA).epsilon(0.005));
            const f64 flameShare = size == 512.0f ? 0.01 : 0.005;
            CHECK(drawn_area(frame, "brand.flame", size) == doctest::Approx(FLAME_AREA).epsilon(flameShare));
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("flame_colour - #469 the wordmark's gradient, its inner colour at the centre and its outer at the rim") {
        const math::vec2 centre(553.433f, 170.051f);
        CHECK(flame_colour(centre) == INNER);
        // The second axis of the gradient's transform reaches its rim: the inner colour up to 0.219 of the way, the
        // outer one at the end and past it.
        const math::vec2 axis(98.362f, 1.615f);
        CHECK(flame_colour(centre + axis * 0.2f) == INNER);
        CHECK(flame_colour(centre + axis) == OUTER);
        CHECK(flame_colour(centre + axis * 1.5f) == OUTER);
        // Upwards the first axis is the longer one, so the same distance is less far along.
        const math::vec2 up(2.084f, -126.889f);
        CHECK(flame_colour(centre + up) == OUTER);
        const theme_colour half = flame_colour(centre - axis * (0.219f + 0.781f * 0.5f));
        CHECK(std::abs(static_cast<i32>(half.r) - 0x39) <= 1);
        CHECK(std::abs(static_cast<i32>(half.g) - 0x76) <= 1);
        CHECK(std::abs(static_cast<i32>(half.b) - 0xa4) <= 1);
        CHECK(half.a == 0xff);
    }

    TEST_CASE("split_long_edges - every edge ends short, the surface stays and neighbours share their new points") {
        // A square of two triangles and one that needs only two of its edges cut.
        covered_mesh mesh = {};
        mesh.points = {
          math::vec2(0.0f, 0.0f), math::vec2(40.0f, 0.0f), math::vec2(40.0f, 40.0f), math::vec2(0.0f, 40.0f),
          math::vec2(44.0f, 80.0f),
        };
        mesh.coverage = {255, 255, 255, 255, 0};
        mesh.triangles = {0, 1, 2, 0, 2, 3, 3, 2, 4};
        const mesh_measure before = measure_mesh(mesh);
        split_long_edges(mesh, 9.0f);
        const mesh_measure after = measure_mesh(mesh);
        CHECK(after.longest <= 9.0f);
        CHECK(after.twiceArea == doctest::Approx(before.twiceArea).epsilon(0.0001));
        CHECK(mesh.coverage.size() == mesh.points.size());
        // No two points lie in one place: the triangles on both sides of an edge use the same middle.
        for (usize first = 0; first < mesh.points.size(); ++first) {
            for (usize second = first + 1; second < mesh.points.size(); ++second) {
                CHECK_FALSE(mesh.points[first] == mesh.points[second]);
            }
        }
        // The coverage is mixed as the points are: half way to the clear corner it is half.
        const auto middle = std::find(mesh.points.begin(), mesh.points.end(), math::vec2(22.0f, 60.0f));
        REQUIRE(middle != mesh.points.end());
        CHECK(mesh.coverage[static_cast<usize>(middle - mesh.points.begin())] == 128);

        // Short edges and a length that says nothing leave a mesh as it is.
        covered_mesh plain = {};
        plain.points = {math::vec2(0.0f, 0.0f), math::vec2(4.0f, 0.0f), math::vec2(0.0f, 4.0f)};
        plain.coverage = {255, 255, 255};
        plain.triangles = {0, 1, 2};
        split_long_edges(plain, 9.0f);
        CHECK(plain.points.size() == 3);
        split_long_edges(plain, 0.0f);
        CHECK(plain.points.size() == 3);
    }

    TEST_CASE("wordmark_size - its shape at any width, no wider than an icon can be, in steps below that") {
        CHECK(wordmark_size(512.0f) == math::vec2(512.0f, 174.0f));
        CHECK(wordmark_size(1024.0f) == math::vec2(1024.0f, 348.0f));
        CHECK(wordmark_size(4000.0f) == math::vec2(1024.0f, 348.0f));
        CHECK(wordmark_size(519.0f) == wordmark_size(512.0f));
        CHECK(wordmark_size(0.0f) == math::vec2(0.0f, 0.0f));
        CHECK(wordmark_size(-20.0f) == math::vec2(0.0f, 0.0f));
    }

    TEST_CASE("wordmark - #469 it fills its box, the flame in the gradient's colours, the letters in the ink") {
        kit_test::kit_test_frame frame;
        wordmark mark = {};
        usize first = 0;
        u32 written = 0;
        const ImGuiWindow *window = frame.frame([&] {
            const painter paint = painter::window();
            first = static_cast<usize>(paint.draw_list()->VtxBuffer.Size);
            written = mark.draw(paint, math::vec2(100.0f, 50.0f), 512.0f);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(static_cast<usize>(drawList.VtxBuffer.Size) - first == written);
        // From the top of the flame (y 0) to the foot of the j (y 348), within a pixel's fringe.
        const rect extent = kit_test::vertex_bounds_from(drawList, first);
        CHECK(extent.min.y == doctest::Approx(50.0f).epsilon(0.05));
        CHECK(extent.max.y == doctest::Approx(224.0f).epsilon(0.02));
        CHECK(extent.min.x >= 99.0f);
        CHECK(extent.max.x <= 613.0f);
        CHECK(kit_test::count_vertices(drawList, wordmark_ink(frame.kit().tokens())) > 0);
        // The crescent is the file's own blue. The flame's tip has the gradient's outer colour, and its foot, beside
        // the sparkle, comes within a few steps of the inner one.
        CHECK(kit_test::count_vertices(drawList, INNER) > 0);
        CHECK(kit_test::count_vertices(drawList, OUTER) > 0);
        usize dark = 0;
        for (int index = static_cast<int>(first); index < drawList.VtxBuffer.Size; ++index) {
            const u32 red = (drawList.VtxBuffer[index].col >> IM_COL32_R_SHIFT) & 0xFFu;
            dark += red > INNER.r && red <= INNER.r + 6u ? 1u : 0u;
        }
        CHECK(dark > 0);

        // No room, nothing drawn.
        (void) frame.frame([&] {
            CHECK(mark.draw(painter::window(), math::vec2(100.0f, 50.0f), 4.0f) == 0);
        });
    }

    TEST_CASE("wordmark - a frame at the same size allocates nothing, and another size is cut anew") {
        kit_test::kit_test_frame frame;
        const auto drawn = [&frame](wordmark &mark, f32 width) {
            std::vector<ImDrawVert> vertices = {};
            (void) frame.frame([&] {
                const painter paint = painter::window();
                const int first = paint.draw_list()->VtxBuffer.Size;
                (void) mark.draw(paint, math::vec2(20.0f, 10.0f), width);
                const ImVector<ImDrawVert> &all = paint.draw_list()->VtxBuffer;
                vertices.assign(all.begin() + first, all.end());
            });
            return vertices;
        };
        const auto same = [](const std::vector<ImDrawVert> &left, const std::vector<ImDrawVert> &right) {
            return std::equal(left.begin(), left.end(), right.begin(), right.end(), [](const auto &a, const auto &b) {
                return a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.uv.x == b.uv.x && a.uv.y == b.uv.y &&
                  a.col == b.col;
            });
        };
        wordmark kept = {};
        const std::vector<ImDrawVert> wide = drawn(kept, 512.0f);
        REQUIRE_FALSE(wide.empty());
        CHECK(same(drawn(kept, 512.0f), wide));
        // The start screen draws it in every frame.
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame([&] {
            (void) kept.draw(painter::window(), math::vec2(20.0f, 10.0f), 512.0f);
        }));
        // A narrower window, and back.
        wordmark fresh = {};
        const std::vector<ImDrawVert> narrow = drawn(fresh, 256.0f);
        CHECK_FALSE(same(narrow, wide));
        CHECK(same(drawn(kept, 256.0f), narrow));
        CHECK(same(drawn(kept, 512.0f), wide));
    }

    TEST_CASE("wordmark_ink - #469 white on a dark theme, the strong text where white does not show") {
        kit_test::kit_test_frame frame;
        CHECK(wordmark_ink(frame.kit().tokens()) == WHITE);
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const theme_colour ink = wordmark_ink(tokens);
            const theme_colour panel = tokens.colour(colour_token::PANEL);
            // The letters are 60 px tall: large text, which reads from 3 to 1.
            CHECK(theme_contrast_ratio(ink, panel) >= 3.0);
        }
        // A user's own theme can be light. None of the built-in ones is.
        theme light = kit_test::builtin("Midnight");
        light.colours.panel = {0xf3, 0xf5, 0xf8, 0xff};
        light.colours.strong = {0x12, 0x16, 0x1d, 0xff};
        frame.kit().apply_theme(light);
        CHECK(wordmark_ink(frame.kit().tokens()) == light.colours.strong);
    }
}
