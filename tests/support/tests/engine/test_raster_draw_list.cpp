#include "conjure/testing/doctest.h"

#include "conjure/testing/raster_draw_list.h"

#include "conjure/core/types.h"

// raster_draw_list.h (docs/design/19_ui_system.md 13.5): the ImGui-free draw list of soft_raster's core, its colour
// packing and the SDF coverage inputs of 13.3 as the paint step computes them. What the core draws from a list is
// test_soft_raster.cpp's.

using namespace conjure;
using namespace conjure::testing;

TEST_SUITE("testing/raster_draw_list") {
    TEST_CASE("raster_draw_list - an empty list and default records") {
        const raster_draw_list list = {};
        CHECK(list.vertices.empty());
        CHECK(list.indices.empty());
        CHECK(list.commands.empty());
        const raster_command command = {};
        CHECK(command.material == raster_material::TEXTURE);
        CHECK(command.texture == 0);
        CHECK(command.vertexOffset == 0);
        CHECK(command.firstIndex == 0);
        CHECK(command.indexCount == 0);
        CHECK(command.edgeGain == 0.0f);
        CHECK(command.clip.right == 0.0f);
        const raster_vertex vertex = {};
        CHECK(vertex.colour == 0);
    }

    TEST_CASE("pack_raster_colour - red in the low byte, alpha in the high byte") {
        static_assert(pack_raster_colour(0x11, 0x22, 0x33, 0x44) == 0x44332211u);
        CHECK(pack_raster_colour(255, 0, 0, 0) == 0x000000FFu);
        CHECK(pack_raster_colour(0, 0, 0, 255) == 0xFF000000u);
        CHECK(pack_raster_colour(255, 255, 255, 255) == 0xFFFFFFFFu);
    }

    TEST_CASE("sdf_edge_gain - spread times target pixels per bake pixel over 128 softness") {
        // 13.3: a 6 px spread drawn at 2 target pixels per bake pixel ramps 6 * 2 / 128 per byte at softness 1.
        CHECK(sdf_edge_gain(6.0f, 2.0f, 1.0f) == 0.09375f);
        CHECK(sdf_edge_gain(6.0f, 2.0f, 4.0f) == 0.0234375f);
        CHECK(sdf_edge_gain(32.0f, 4.0f, 1.0f) == 1.0f);
        static_assert(sdf_edge_gain(8.0f, 2.0f, 1.0f) == 0.125f);
    }

    TEST_CASE("sdf_target_pixels_per_bake_pixel - font size times transform scale over the bake's em") {
        CHECK(sdf_target_pixels_per_bake_pixel(32.0f, 1.0f, 32.0f) == 1.0f);
        CHECK(sdf_target_pixels_per_bake_pixel(48.0f, 1.5f, 36.0f) == 2.0f);
        CHECK(sdf_target_pixels_per_bake_pixel(12.0f, 1.0f, 48.0f) == 0.25f);
        static_assert(sdf_target_pixels_per_bake_pixel(64.0f, 2.0f, 32.0f) == 4.0f);
    }
}
