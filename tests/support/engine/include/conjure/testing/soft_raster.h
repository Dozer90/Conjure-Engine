#pragma once

#include "conjure/testing/raster_draw_list.h"

#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <vector>

// A CPU rasteriser of draw lists (docs/design/19_ui_system.md 13.5; docs/design/04b_editor_widget_kit.md 3.16.10;
// phase 0 memo, section 5): the visual half of the kit's mockup comparison, which writes deterministic PNG goldens of
// an editor frame per theme, and of the game UI's CPU goldens.
//
// The core, draw(const raster_draw_list &), builds in every tree and knows no ImGui (raster_draw_list.h). The ImGui
// entry, draw(const ImDrawData &), is a thin adapter over it that exists where ImGui does (a tree with the editor;
// soft_raster_imgui.cpp): it maps each vertex and clip rectangle through DisplayPos and FramebufferScale into target
// pixels in f32, exactly as the core read them before the split, so the kit's goldens keep their bytes.
//
// It is integer-only after one rounding of each vertex position and texture coordinate to fixed point (8 sub-pixel
// bits), so the same draw list gives the same bytes on every compiler, optimisation level and platform. It follows
// what the renderer's ImGui backend (engine/src/renderer/imgui/imgui_renderer.cpp, for D3D12 and Vulkan) does: the
// scissor is the clip rectangle clamped to the target in floating point, then its minimum truncated and its maximum
// rounded up to whole pixels; no culling, straight alpha blending (source alpha, one minus source alpha), bilinear
// sampling with clamped edges, pixel centres at half-pixel offsets and a top-left fill rule. Through the adapter, draw
// callbacks are skipped and counted. A texture that was not registered, or not in the format the material reads, is
// counted and handled as the renderer's ui_pass handles a texture that does not resolve: a TEXTURE command samples
// opaque white (it draws its vertex colour), and a COVERAGE or SDF command is not drawn. That parity holds for a
// texture that is missing; a texture of the wrong format is drawn by ui_pass with whatever it samples, so a correct
// paint never names one. One viewport only.
//
// The materials (raster_draw_list.h): SOLID is the vertex colour; TEXTURE multiplies it by an RGBA8 texel; COVERAGE
// multiplies its alpha by an R8 texel, sampled bilinearly and rounded to a byte as colours are; SDF multiplies its
// alpha by the coverage of docs/design/19_ui_system.md 13.3, saturate(0.5 + (s - 128) * edgeGain), with no
// derivative: the bilinear sum s is kept unrounded with 16 fraction bits, edgeGain is converted to fixed point with
// 16 fraction bits, and the coverage is rounded to the nearest 1/255 once before it multiplies the vertex alpha
// (13.5). An SDF command whose edge gain is not finite, is negative or is 2^20 or more is not drawn, and neither is a
// command whose indices leave the list or name a vertex it does not hold; both count in raster_stats::rejectedCommands.
//
// The fixed-point range is bounded so that no integer step can overflow: a triangle with a position 2^21 pixels or
// more from the target's origin, a texture coordinate of 2^21 texels or more, or a value that is not finite is not
// drawn and is counted (raster_stats::outOfRangeTriangles). Within that range a giant triangle (a zoomed image many
// thousands of pixels across) interpolates with weights whose low bits are dropped until every product fits in 64
// bits. Its texture coordinate then differs from the exact one by less than a thousandth of a texel while the
// coordinates stay within 2^16 texels, and by less than 6/256 of a texel at the edge of the range; every triangle of
// an ordinary frame interpolates exactly.
//
//   soft_raster raster(1600, 867);
//   raster.add_texture({atlasId, atlasWidth, atlasHeight, atlasPixels});
//   raster.clear({0x1d, 0x20, 0x26, 0xff});
//   const raster_stats stats = raster.draw(*ImGui::GetDrawData());
//   CHECK(golden_image::compare("kit_midnight", raster.to_image(), options).passed);
//
// The header does not include ImGui: ImDrawData is forward-declared, and texture ids are ImGui's 64-bit ImTextureID.
// The ImGui entry is declared only where it is defined (CONJURE_TESTING_SOFT_RASTER_IMGUI, set by
// tests/support/engine/CMakeLists.txt where ImGui exists), so a tree without ImGui refuses a call at compile time
// rather than at link time.

#if defined(CONJURE_TESTING_SOFT_RASTER_IMGUI) && CONJURE_TESTING_SOFT_RASTER_IMGUI
struct ImDrawData;
#endif

namespace conjure::testing {

    /// <summary>
    /// The texel layout of a raster_texture.
    /// </summary>
    enum class raster_texture_format : u8 {
        RGBA8,          // four bytes a texel: red, green, blue, alpha (TEXTURE)
        R8              // one byte a texel: coverage (COVERAGE) or signed distance (SDF)
    };

    /// <summary>
    /// A texture the rasteriser samples, keyed by the id its draw commands carry (ImGui's ImTextureID through the
    /// adapter). The pixels, row by row from the top, are not copied and must outlive the draws.
    /// </summary>
    struct raster_texture {
        u64 id = 0;
        u32 width = 0;
        u32 height = 0;
        const u8 *pixels = nullptr;
        raster_texture_format format = raster_texture_format::RGBA8;
    };

    /// <summary>
    /// Counters of one draw().
    /// </summary>
    struct raster_stats {
        u64 commands = 0;
        u64 triangles = 0;
        u64 flatTriangles = 0;          // one colour and one texel: shaded without interpolation
        u64 pixelsShaded = 0;
        u64 callbacksSkipped = 0;
        u64 unknownTextures = 0;        // commands whose texture was not registered or not in the material's format
                                        // (TEXTURE draws white, COVERAGE and SDF are not drawn)
        u64 outOfRangeTriangles = 0;    // not drawn: a position or texture coordinate beyond the range, or not finite
        u64 rejectedCommands = 0;       // not drawn: indices outside the list, or an SDF edge gain out of range
    };

    /// <summary>
    /// A width x height RGBA8 target and the textures draw() samples.
    /// </summary>
    class soft_raster {
        private:
            std::vector<u8> mPixels = {};
            std::vector<raster_texture> mTextures = {};
            u32 mWidth = 0;
            u32 mHeight = 0;

        public:
            /// <summary>
            /// A target of the size, transparent black.
            /// </summary>
            soft_raster(u32 width, u32 height);
            ~soft_raster();

            soft_raster(const soft_raster &) = delete;
            soft_raster &operator=(const soft_raster &) = delete;

            /// <summary>
            /// Takes the pixels, textures and size; the source is left an empty 0 x 0 target with no textures (a
            /// defaulted move would leave its size behind with no pixels to match).
            /// </summary>
            soft_raster(soft_raster &&other) noexcept;

            /// <summary>
            /// Takes the pixels, textures and size; the source is left an empty 0 x 0 target with no textures.
            /// </summary>
            soft_raster &operator=(soft_raster &&other) noexcept;

        public:
            /// <summary>
            /// Registers a texture (a later registration of the same id wins).
            /// </summary>
            void add_texture(const raster_texture &texture);

            /// <summary>
            /// Fills the target with one colour.
            /// </summary>
            void clear(const core::rgba8 &colour) noexcept;

            /// <summary>
            /// Rasterises every command of the list over the current pixels, in order (the core: every tree).
            /// </summary>
            raster_stats draw(const raster_draw_list &list);

            /// <summary>
            /// Rasterises every command list of ImGui's draw data over the current pixels, in order, through the core;
            /// draw callbacks are skipped and counted. Only where ImGui exists (soft_raster_imgui.cpp).
            /// </summary>
#if defined(CONJURE_TESTING_SOFT_RASTER_IMGUI) && CONJURE_TESTING_SOFT_RASTER_IMGUI
            raster_stats draw(const ImDrawData &drawData);
#endif

            /// <summary>
            /// The pixels, row by row from the top, four bytes each (red, green, blue, alpha).
            /// </summary>
            [[nodiscard]] const std::vector<u8> &pixels() const noexcept {
                return mPixels;
            }

            /// <summary>
            /// One pixel; transparent black outside the target.
            /// </summary>
            [[nodiscard]] core::rgba8 pixel(u32 x, u32 y) const noexcept;

            /// <summary>
            /// The target's width in pixels.
            /// </summary>
            [[nodiscard]] u32 width() const noexcept {
                return mWidth;
            }

            /// <summary>
            /// The target's height in pixels.
            /// </summary>
            [[nodiscard]] u32 height() const noexcept {
                return mHeight;
            }

            /// <summary>
            /// The FNV-1a 64-bit hash of the pixels: equal draw data gives an equal hash everywhere.
            /// </summary>
            [[nodiscard]] u64 pixel_hash() const noexcept;

            /// <summary>
            /// The pixels as an image (golden_image compares these).
            /// </summary>
            [[nodiscard]] core::image to_image() const;

            /// <summary>
            /// Writes the pixels as a PNG (core::image::save_png; the encoding is deterministic).
            /// </summary>
            [[nodiscard]] core::result<void> write_png(const std::filesystem::path &path) const;

        private:
            [[nodiscard]] const raster_texture *find_texture(u64 id) const noexcept;
    };
}
