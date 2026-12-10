#pragma once

#include "conjure/core/types.h"

#include <vector>

// The draw list soft_raster's core reads (docs/design/19_ui_system.md 13.5): triangles with a scissor rectangle, a
// texture and a material per command, in target pixels, with no ImGui type in sight. The game UI's goldens convert
// ui::draw_data into one directly; the kit's goldens reach it through the ImGui adapter (soft_raster::draw(const
// ImDrawData &)), which maps ImGui's DisplayPos and FramebufferScale into target pixels first.
//
// A vertex holds its position in target pixels, its texture coordinate as a fraction of the command's texture (0 to
// 1 across it, as ImGui's are) and a straight-alpha RGBA8 colour packed red in the low byte, alpha in the high byte.
// A command draws indices [firstIndex, firstIndex + indexCount) three by three, each index counted from vertexOffset.
//
//   raster_draw_list list = {};
//   list.vertices = {
//     {0.0f, 0.0f, 0.0f, 0.0f, WHITE}, {8.0f, 0.0f, 1.0f, 0.0f, WHITE}, {0.0f, 8.0f, 0.0f, 1.0f, WHITE}
//   };
//   list.indices = {0, 1, 2};
//   list.commands = {{.clip = {0.0f, 0.0f, 64.0f, 48.0f}, .texture = PAGE_ID, .indexCount = 3,
//     .edgeGain = sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(16.0f, 1.0f, 32.0f), 1.0f),
//     .material = raster_material::SDF}};
//   const raster_stats stats = raster.draw(list);

namespace conjure::testing {

    /// <summary>
    /// How a command colours the pixels it covers (docs/design/19_ui_system.md 13.1 and 13.3: the materials of
    /// ui::draw_command the core draws).
    /// </summary>
    enum class raster_material : u8 {
        SOLID,          // the vertex colour; no texture is read
        TEXTURE,        // the vertex colour times an RGBA8 texture (ImGui's draws and the UI's IMAGE)
        COVERAGE,       // the vertex colour, its alpha times an R8 coverage texture (COVERAGE_TEXT)
        SDF             // the vertex colour, its alpha times the coverage of an R8 signed distance field (SDF_TEXT)
    };

    /// <summary>
    /// One corner of a triangle.
    /// </summary>
    struct raster_vertex {
        f32 x = 0.0f;           // target pixels
        f32 y = 0.0f;
        f32 u = 0.0f;           // a fraction of the texture's width and height
        f32 v = 0.0f;
        u32 colour = 0;         // straight-alpha RGBA8, red in the low byte (pack_raster_colour)
    };

    /// <summary>
    /// A scissor rectangle in target pixels. The core clamps it to the target, then truncates its minimum and rounds
    /// its maximum up to whole pixels, as the renderer's ImGui backend does with its scissor.
    /// </summary>
    struct raster_clip {
        f32 left = 0.0f;
        f32 top = 0.0f;
        f32 right = 0.0f;
        f32 bottom = 0.0f;
    };

    /// <summary>
    /// One draw: a range of the list's indices under one scissor, texture and material.
    /// </summary>
    struct raster_command {
        raster_clip clip = {};
        u64 texture = 0;            // the id of a raster_texture registered with the soft_raster; SOLID reads none
        u32 vertexOffset = 0;       // added to every index of the command
        u32 firstIndex = 0;
        u32 indexCount = 0;         // triangles are taken three by three; a remainder of one or two is ignored
        f32 edgeGain = 0.0f;        // SDF: the coverage ramp's slope per byte of distance (sdf_edge_gain)
        raster_material material = raster_material::TEXTURE;
    };

    /// <summary>
    /// The triangles of one picture, drawn command by command in order.
    /// </summary>
    struct raster_draw_list {
        std::vector<raster_vertex> vertices = {};
        std::vector<u32> indices = {};
        std::vector<raster_command> commands = {};
    };

    /// <summary>
    /// A straight-alpha RGBA8 colour as raster_vertex::colour holds it: red in the low byte, alpha in the high byte.
    /// </summary>
    [[nodiscard]] constexpr u32 pack_raster_colour(u8 red, u8 green, u8 blue, u8 alpha) noexcept {
        return static_cast<u32>(red) | (static_cast<u32>(green) << 8) | (static_cast<u32>(blue) << 16) |
          (static_cast<u32>(alpha) << 24);
    }

    /// <summary>
    /// How many target pixels one pixel of an SDF bake covers (docs/design/19_ui_system.md 13.3): the run's font size
    /// in target pixels after the context's scale, times the composed render transform's scale (the square root of
    /// the absolute determinant of its 2 x 2 linear part), over the bake's em in pixels. Evaluated in f32 in that
    /// order, as the paint step evaluates it.
    /// </summary>
    [[nodiscard]] constexpr f32 sdf_target_pixels_per_bake_pixel(f32 sizePx, f32 scale, f32 bakeEmPx) noexcept {
        return sizePx * scale / bakeEmPx;
    }

    /// <summary>
    /// The SDF coverage slope per byte of distance (docs/design/19_ui_system.md 13.3): spreadPx * pxPerBakePx /
    /// (128 * softness), evaluated in f32 in that order, as the paint step computes it once per effect. A texel stores
    /// the signed distance with 128 on the edge and spreadPx bake pixels in 128 steps; coverage is then
    /// saturate(0.5 + (s - 128) * edgeGain), a linear ramp 'softness' target pixels wide centred on the edge.
    /// </summary>
    [[nodiscard]] constexpr f32 sdf_edge_gain(f32 spreadPx, f32 pxPerBakePx, f32 softness) noexcept {
        return spreadPx * pxPerBakePx / (128.0f * softness);
    }
}
