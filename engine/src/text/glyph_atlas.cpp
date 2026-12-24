#include "conjure/text/glyph_atlas.h"

#include "font_family_data.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace conjure::text {

    namespace {

        // One step of a distance field is a spread over this many.
        constexpr f32 GLYPH_ATLAS_FIELD_STEPS = 128.0f;
    }

    glyph_atlas::glyph_atlas(const font_family &family) noexcept :
        mData(family.mode() == font_render_mode::DYNAMIC ? nullptr : family.data()) {}

    bool glyph_atlas::empty() const noexcept {
        return mData == nullptr;
    }

    u32 glyph_atlas::page_size() const noexcept {
        return mData == nullptr ? 0 : mData->atlas.pageSize;
    }

    u32 glyph_atlas::page_count() const noexcept {
        return mData == nullptr ? 0 : static_cast<u32>(mData->atlas.page_count());
    }

    std::span<const u8> glyph_atlas::page_pixels(u16 page) const noexcept {
        if (page >= page_count()) {
            return {};
        }
        const detail::font_atlas_data &atlas = mData->atlas;
        return std::span<const u8>(atlas.pixels).subspan(page * atlas.page_bytes(), atlas.page_bytes());
    }

    glyph_atlas_size glyph_atlas::size_at(f32 sizePx) const noexcept {
        CONJURE_ASSERT(sizePx > 0.0f, "text is drawn at size 0");
        if (mData == nullptr) {
            return {};
        }
        // The payload's decoder holds a baked family to at least one bucket, in ascending order and above 0, and an SDF
        // family to exactly one.
        const detail::font_atlas_data &atlas = mData->atlas;
        const std::vector<u16> &buckets = atlas.bucketsQuarterPx;
        glyph_atlas_size size = {};
        if (mData->head.mode == font_render_mode::SDF) {
            size.bucketQuarterPx = buckets.front();
            size.scale = sizePx * 4.0f / static_cast<f32>(size.bucketQuarterPx);
            size.edgeGain = static_cast<f32>(atlas.spreadPx) * size.scale / GLYPH_ATLAS_FIELD_STEPS;
            size.snapsPen = false;
            return size;
        }

        const i32 asked = static_cast<i32>(std::lround(std::min(sizePx * 4.0f, 65535.0f)));
        const auto above = std::ranges::lower_bound(buckets, asked, {}, [](u16 bucket) { return i32{bucket}; });
        auto chosen = above == buckets.end() ? buckets.end() - 1 : above;
        // A size and its scale round apart from their product: 128 px at a scale of 4/3 is a quarter pixel above the
        // bucket baked for them. The bucket just below then draws the text, unless the one above is as near.
        if (chosen != buckets.begin() && *chosen > asked + 1 && *(chosen - 1) == asked - 1) {
            --chosen;
        }
        size.bucket = static_cast<u16>(chosen - buckets.begin());
        size.bucketQuarterPx = *chosen;
        // The size and the bucket were each rounded to a quarter pixel, by half of one at most, and the ratio
        // multiplies the bucket's part: at a scale of 4/3, text of 32 px is 171 quarters and a bake of 16 px 85, still
        // twice.
        const i32 ratio = std::max((2 * asked + size.bucketQuarterPx) / (2 * size.bucketQuarterPx), 1);
        size.nearest = !atlas.antialias && 2 * std::abs(asked - ratio * size.bucketQuarterPx) <= ratio + 1;
        const i32 distance = std::abs(i32{size.bucketQuarterPx} - asked);
        size.miss = distance > 1 && !size.nearest;
        if (distance == 0) {
            size.phases = static_cast<u8>(detail::font_atlas_phases(
              mData->head.mode,
              atlas.antialias,
              size.bucketQuarterPx,
              mData->head.subpixelBelowPx
            ));
            return size;
        }
        // A pixel font keeps to the grid at every scale, so its whole-number ratios stay sharp.
        size.scale = size.nearest ? static_cast<f32>(ratio) : sizePx * 4.0f / static_cast<f32>(size.bucketQuarterPx);
        size.snapsPen = !atlas.antialias;
        return size;
    }

    std::optional<glyph_placement> glyph_atlas::find(
      const glyph_atlas_size &size,
      u16 glyph,
      u8 phase,
      font_face_style style
    ) const noexcept {
        if (mData == nullptr) {
            return std::nullopt;
        }
        const usize face = static_cast<usize>(style);
        const bool ownFace = face < mData->faces.size() && mData->faces[face].present();
        const glyph_placement *placement = mData->atlas.find({
          .face = ownFace ? static_cast<u8>(face) : u8{0},
          .bucket = size.bucket,
          .phase = phase,
          .glyph = glyph,
        });
        return placement == nullptr ? std::nullopt : std::optional<glyph_placement>(*placement);
    }
}
