#pragma once

#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <vector>

// A CPU rasteriser of ImGui's draw data (docs/design/04b_editor_widget_kit.md 3.16.10; phase 0 memo, section 5): the
// visual half of the kit's mockup comparison, which writes deterministic PNG goldens of an editor frame per theme.
//
// It is integer-only after one rounding of each vertex position and texture coordinate to fixed point (8 sub-pixel
// bits), so the same draw data gives the same bytes on every compiler, optimisation level and platform. It follows
// what the renderer's ImGui backend (engine/src/renderer/imgui/imgui_renderer.cpp, for D3D12 and Vulkan) does: the
// scissor is the clip rectangle minus DisplayPos, times FramebufferScale, clamped to the target in floating point,
// then its minimum truncated and its maximum rounded up to whole pixels; positions are mapped the same way; no
// culling, straight alpha blending (source alpha, one minus source alpha), bilinear sampling of RGBA8 textures with
// clamped edges, pixel centres at half-pixel offsets and a top-left fill rule. Draw callbacks are skipped and
// counted; a texture that was not registered samples as opaque magenta and is counted. One viewport only.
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

struct ImDrawData;

namespace conjure::testing {

    /// <summary>
    /// An RGBA8 texture the rasteriser samples, keyed by the ImTextureID its draw commands carry. The pixels are not
    /// copied and must outlive the draws.
    /// </summary>
    struct raster_texture {
        u64 id = 0;
        u32 width = 0;
        u32 height = 0;
        const u8 *rgba = nullptr;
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
        u64 unknownTextures = 0;        // commands whose texture was not registered (sampled as magenta)
        u64 outOfRangeTriangles = 0;    // not drawn: a position or texture coordinate beyond the range, or not finite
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
            /// Rasterises every command list of the draw data over the current pixels, in order.
            /// </summary>
            raster_stats draw(const ImDrawData &drawData);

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
