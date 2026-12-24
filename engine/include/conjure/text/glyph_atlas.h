#pragma once

#include "conjure/text/font_document.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <span>

// The pages of a RASTER or SDF family (docs/design/19_ui_system.md 12.1.3, 12.1.7): the glyph images its import baked,
// in the family's cooked payload. Nothing is rasterised while the game runs, so a page never changes: whoever draws
// uploads the pages once per payload and reads placements from here.
//
//   const text::glyph_atlas atlas(family);
//   for (u32 page = 0; page < atlas.page_count(); ++page) { upload(atlas.page_pixels(static_cast<u16>(page))); }
//
//   const text::glyph_atlas_size size = atlas.size_at(21.0f);           // once a run
//   const auto placement = atlas.find(size, glyph, phase);              // each glyph; size.scale scales the image
//
// A RASTER family has buckets, the sizes it was baked at. Text draws from the smallest bucket at or above its size,
// scaled down, and past the largest from that one, scaled up; at a bucket's own size it draws the image unscaled, as a
// DYNAMIC family does. A size a quarter pixel above a bucket draws from that one, since a size and its scale round
// apart from their product. A family baked without antialiasing (a pixel font) is sampled nearest at whole-number
// ratios to its bucket, so its pixels stay sharp at two, three or more times its size. An SDF family has one bake for
// every size and the edge gain that keeps its edges sharp.

namespace conjure::text {

    /// <summary>
    /// How text of one pixel size draws from a baked family's pages.
    /// </summary>
    struct glyph_atlas_size {
        f32 scale = 1.0f;               // target pixels for each pixel of an image, its bearing included
        // SDF: the coverage slope for each step of the field, spreadPx * scale / 128, for a ramp one target pixel wide.
        f32 edgeGain = 0.0f;
        u16 bucket = 0;                 // the bucket's index
        u16 bucketQuarterPx = 0;        // the bucket's size in quarter pixels; for an SDF family the bake's em
        u8 phases = 1;                  // GLYPH_SUBPIXEL_PHASES when the images have a phase for each quarter pixel
        // True when a glyph's pen snaps to the pixel grid: to its phase's quarter pixel, or to a whole pixel with one
        // phase. False when the image is scaled, and so is drawn where the pen is.
        bool snapsPen = true;
        // RASTER: the bucket is more than a quarter pixel from the size asked for, so the text looks soft. Never with
        // 'nearest', which keeps it sharp.
        bool miss = false;
        // True when the pages are sampled nearest, not bilinearly: a RASTER family baked without antialiasing, at a
        // whole-number ratio to its bucket, as near as two sizes rounded to quarter pixels tell. 'scale' is then
        // exactly that whole number.
        bool nearest = false;

        [[nodiscard]] bool operator==(const glyph_atlas_size &) const noexcept = default;
    };

    /// <summary>
    /// The baked pages of a font family. A view that shares the family's payload and keeps it alive; empty for a
    /// DYNAMIC family and for the tofu family. Read-only, so any thread may read it.
    /// </summary>
    class CONJURE_API glyph_atlas {
        private:
            std::shared_ptr<const detail::font_family_data> mData = {};

        public:
            glyph_atlas() = default;
            explicit glyph_atlas(const font_family &family) noexcept;

        public:
            /// <summary>
            /// True when there are no baked glyphs to draw from: the family is DYNAMIC, tofu or none.
            /// </summary>
            [[nodiscard]] bool empty() const noexcept;

            /// <summary>
            /// The width and height of a page in pixels, and how many pages there are; 0 when empty.
            /// </summary>
            [[nodiscard]] u32 page_size() const noexcept;
            [[nodiscard]] u32 page_count() const noexcept;

            /// <summary>
            /// A page's bytes, page_size() squared, rows top first: coverage for RASTER, distance for SDF (128 on the
            /// outline, more inside); empty past page_count().
            /// </summary>
            [[nodiscard]] std::span<const u8> page_pixels(u16 page) const noexcept;

            /// <summary>
            /// How text of 'sizePx' draws; the size counts in quarter pixels for RASTER, as in the DYNAMIC pool.
            /// 'sizePx' is above 0 (asserted). The default value when empty.
            /// </summary>
            [[nodiscard]] glyph_atlas_size size_at(f32 sizePx) const noexcept;

            /// <summary>
            /// Where the image of a glyph lies at a size size_at() gave, for a subpixel phase below its phases: a
            /// rectangle without area for a glyph without ink, and nothing for a glyph the bake does not hold, which
            /// draws as the missing-glyph box. A style the family has no face for finds the regular face's glyphs.
            /// </summary>
            [[nodiscard]] std::optional<glyph_placement> find(
              const glyph_atlas_size &size,
              u16 glyph,
              u8 phase = 0,
              font_face_style style = font_face_style::REGULAR
            ) const noexcept;
    };
}
