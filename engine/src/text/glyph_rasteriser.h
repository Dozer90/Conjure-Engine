#pragma once

#include "conjure/text/font_document.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <memory>
#include <span>

// The text module's internal rasteriser interface (docs/design/19_ui_system.md 12.1.8, 12.1.15). The glyph pool and the
// font importer's bake (glyph_bake.h) call it; its one engine implementation adapts the conjure_freetype component's C
// table. The process installs one rasteriser (register.h installs the component). Each slot of a pool or a bake owns a
// context and its faces. Only one thread uses the slot in a batch. The join orders access before another thread can
// reuse that slot in the next batch or the main thread can destroy its faces between frames.

namespace conjure::text::detail {

    /// <summary>
    /// What to rasterise: a glyph of the face at a pixel size, shifted right by a fraction of a pixel (the subpixel
    /// phase over GLYPH_SUBPIXEL_PHASES), with the family's hinting.
    /// </summary>
    struct glyph_raster_request {
        u16 glyph = 0;
        f32 sizePx = 0.0f;
        f32 offsetX = 0.0f;
        font_hinting hinting = font_hinting::LIGHT;
    };

    /// <summary>
    /// What to bake as a signed distance field: a glyph of the face, unhinted, at an em of 'emPx' pixels, whose 128
    /// steps on either side of the outline stand for 'spreadPx' pixels (MIN_SDF_SPREAD_PX to MAX_SDF_SPREAD_PX).
    /// 'joinContours' makes a field of each contour and joins them: right where contours overlap, and wrong where one
    /// lies in a hole of another.
    /// </summary>
    struct glyph_sdf_request {
        u16 glyph = 0;
        f32 emPx = 0.0f;
        u32 spreadPx = DEFAULT_SDF_SPREAD_PX;
        bool joinContours = false;
    };

    /// <summary>
    /// A rasterised glyph's image, coverage or distances: its size in pixels (0 for a glyph with no ink) and the
    /// bearing of its top left corner from the pen position (x to the right, y up). 'work' estimates what loading and
    /// rendering it takes, a distance of a field counting 1; a glyph with no ink has some too.
    /// </summary>
    struct glyph_image_info {
        u16 width = 0;
        u16 height = 0;
        i16 bearingX = 0;
        i16 bearingY = 0;
        u64 work = 0;
    };

    /// <summary>
    /// A face made from a font program. The caller keeps the program's bytes alive until the face is destroyed.
    /// </summary>
    class glyph_face {
        public:
            glyph_face() = default;
            virtual ~glyph_face();

            glyph_face(const glyph_face &) = delete;
            glyph_face &operator=(const glyph_face &) = delete;
            glyph_face(glyph_face &&) = delete;
            glyph_face &operator=(glyph_face &&) = delete;

        public:
            /// <summary>
            /// The image a glyph needs.
            /// </summary>
            [[nodiscard]] virtual core::result<glyph_image_info> measure(const glyph_raster_request &request) = 0;

            /// <summary>
            /// Renders a glyph's R8 coverage into 'pixels' (width x height bytes as measure() gave them), rows top
            /// first.
            /// </summary>
            [[nodiscard]] virtual core::result<void> render(
              const glyph_raster_request &request,
              std::span<u8> pixels
            ) = 0;

            /// <summary>
            /// The image a glyph's distance field needs: its unhinted coverage image with the spread added on every
            /// side.
            /// </summary>
            [[nodiscard]] virtual core::result<glyph_image_info> measure_sdf(const glyph_sdf_request &request) = 0;

            /// <summary>
            /// Renders a glyph's distance field into 'pixels' as render() does: 128 on the outline, more inside it.
            /// </summary>
            [[nodiscard]] virtual core::result<void> render_sdf(
              const glyph_sdf_request &request,
              std::span<u8> pixels
            ) = 0;
    };

    /// <summary>
    /// One slot's rasteriser state (a FreeType library). It creates the faces cached in that slot.
    /// </summary>
    class glyph_rasteriser_context {
        public:
            glyph_rasteriser_context() = default;
            virtual ~glyph_rasteriser_context();

            glyph_rasteriser_context(const glyph_rasteriser_context &) = delete;
            glyph_rasteriser_context &operator=(const glyph_rasteriser_context &) = delete;
            glyph_rasteriser_context(glyph_rasteriser_context &&) = delete;
            glyph_rasteriser_context &operator=(glyph_rasteriser_context &&) = delete;

        public:
            /// <summary>
            /// A face of a font program (its first face). Destroy every face before its context.
            /// </summary>
            [[nodiscard]] virtual core::result<std::unique_ptr<glyph_face>> create_face(
              std::span<const std::byte> program
            ) = 0;
    };

    /// <summary>
    /// The process's glyph rasteriser creates a context for each pool slot.
    /// </summary>
    class glyph_rasteriser {
        public:
            glyph_rasteriser() = default;
            virtual ~glyph_rasteriser();

            glyph_rasteriser(const glyph_rasteriser &) = delete;
            glyph_rasteriser &operator=(const glyph_rasteriser &) = delete;
            glyph_rasteriser(glyph_rasteriser &&) = delete;
            glyph_rasteriser &operator=(glyph_rasteriser &&) = delete;

        public:
            /// <summary>
            /// Creates a context for a slot. Several threads can call this factory at once for different
            /// slots. A context can change threads after a batch joins.
            /// </summary>
            [[nodiscard]] virtual core::result<std::unique_ptr<glyph_rasteriser_context>> create_context() = 0;
    };

    /// <summary>
    /// Installs the process's rasteriser, replacing any installed before (null removes it). Main thread, between
    /// frames: a glyph pool picks the change up at its next begin_frame().
    /// </summary>
    void install_glyph_rasteriser(std::shared_ptr<glyph_rasteriser> rasteriser) noexcept;

    /// <summary>
    /// The installed rasteriser, or null.
    /// </summary>
    [[nodiscard]] std::shared_ptr<glyph_rasteriser> installed_glyph_rasteriser() noexcept;
}
