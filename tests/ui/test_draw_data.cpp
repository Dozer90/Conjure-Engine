#include "conjure/testing/doctest.h"

#include "conjure/ui/draw_data.h"

#include <cstddef>
#include <limits>
#include <type_traits>

using namespace conjure;
using namespace conjure::ui;

TEST_SUITE("ui/draw_data") {

    TEST_CASE("draw_vertex - is 24 bytes with uv at 8 and colour at 16") {
        // Extraction copies vertex arrays flat into renderer::ui_vertex, which has the same layout.
        CHECK(sizeof(draw_vertex) == 24);
        CHECK(offsetof(draw_vertex, position) == 0);
        CHECK(offsetof(draw_vertex, uv) == 8);
        CHECK(offsetof(draw_vertex, colour) == 16);
        CHECK(offsetof(draw_vertex, params) == 20);
        CHECK(std::is_trivially_copyable_v<draw_vertex>);
    }

    TEST_CASE("draw_vertex_params - the effect index is low, the occlusion slot + 1 high") {
        CHECK(draw_vertex_params(0) == 0u);
        CHECK(draw_vertex_params(7) == 7u);
        CHECK(draw_vertex_params(0xFFFF) == 0xFFFFu);
        CHECK(draw_vertex_params(3, 2) == 0x0002'0003u);
    }

    TEST_CASE("draw_material - follows the renderer's material order") {
        CHECK(static_cast<u8>(draw_material::SOLID) == 0);
        CHECK(static_cast<u8>(draw_material::IMAGE) == 1);
        CHECK(static_cast<u8>(draw_material::SDF_TEXT) == 2);
        CHECK(static_cast<u8>(draw_material::COVERAGE_TEXT) == 3);
    }

    TEST_CASE("draw_data - clear empties the arrays and keeps their capacity") {
        draw_data data = {};
        data.vertices.resize(40);
        data.indices.resize(60);
        data.commands.resize(5);
        data.effects.resize(2);
        data.viewport = {.x = 1, .y = 2, .width = 30, .height = 40};
        data.target = {.id = 9};
        const usize vertexCapacity = data.vertices.capacity();
        const usize indexCapacity = data.indices.capacity();
        const usize commandCapacity = data.commands.capacity();
        CHECK_FALSE(data.empty());

        data.clear();
        CHECK(data.empty());
        CHECK(data.vertices.empty());
        CHECK(data.indices.empty());
        CHECK(data.commands.empty());
        CHECK(data.effects.empty());
        CHECK(data.vertices.capacity() == vertexCapacity);
        CHECK(data.indices.capacity() == indexCapacity);
        CHECK(data.commands.capacity() == commandCapacity);
        CHECK(data.viewport.width == 0);
        CHECK_FALSE(data.target.is_valid());
    }

    TEST_CASE("draw_command - defaults to a solid command with no texture or page") {
        const draw_command command = {};
        CHECK(command.material == draw_material::SOLID);
        CHECK(command.texture.is_null());
        CHECK(command.glyphs == glyph_page_ref{});
        CHECK(command.glyphs.from == glyph_page_ref::source::FONT_PAGE);
        CHECK(command.indexCount == 0);
        CHECK(command.effect == 0);
    }

    TEST_CASE("pack_display_colour - encodes linear channels to sRGB bytes, red low, alpha linear") {
        CHECK(pack_display_colour(math::vec4(1.0f)) == 0xFFFFFFFFu);
        CHECK(pack_display_colour(math::vec4(0.0f)) == 0x00000000u);
        CHECK(pack_display_colour(math::vec4(1.0f, 0.0f, 0.0f, 1.0f)) == 0xFF0000FFu);
        CHECK(pack_display_colour(math::vec4(0.0f, 0.0f, 1.0f, 0.0f)) == 0x00FF0000u);
        // Linear 0.5 is sRGB 0.7354, byte 188; alpha 0.5 stays 128.
        CHECK(pack_display_colour(math::vec4(0.5f, 0.5f, 0.5f, 0.5f)) == 0x80BCBCBCu);
        // Below the linear segment's knee: 0.002 * 12.92 = 0.0258, byte 7.
        CHECK((pack_display_colour(math::vec4(0.002f, 0.0f, 0.0f, 0.0f)) & 0xFFu) == 7u);
    }

    TEST_CASE("pack_display_colour - clamps out-of-range and NaN channels") {
        CHECK(pack_display_colour(math::vec4(2.0f, -1.0f, 1.5f, 3.0f)) == 0xFFFF00FFu);
        CHECK(pack_display_colour(math::vec4(std::numeric_limits<f32>::quiet_NaN())) == 0x00000000u);
    }
}
