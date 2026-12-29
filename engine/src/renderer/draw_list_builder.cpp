#include "renderer/draw_list_builder.h"

#include "conjure/core/assert.h"
#include "conjure/core/radix_sort.h"

#include <algorithm>
#include <bit>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr u64 MASK_22 = (u64{1} << 22) - 1;
    constexpr u64 MASK_24 = (u64{1} << 24) - 1;

    /// <summary>
    /// Blended draws come after every opaque / masked draw in the merged list.
    /// </summary>
    [[nodiscard]] constexpr u64 variant_prefix(draw_variant variant) noexcept {
        return static_cast<u64>(variant) << 57;
    }

    [[nodiscard]] bool reverse_winding(const draw_item &item) noexcept {
        return item.mirrored && !item.doubleSided;
    }

    // The depths a blended key tells apart: the powers of two its five exponent bits name, 2^-10 to 2^21.
    constexpr f32 NEAREST_BLEND_DEPTH = 1.0f / 1024.0f;
    constexpr f32 FURTHEST_BLEND_DEPTH = 4194303.0f;

    /// <summary>
    /// The depth as 24 bits that order as it does: the exponent of the float (5 bits) and the first 19 bits of its
    /// mantissa. The bits of a positive float already order like its value.
    /// </summary>
    [[nodiscard]] constexpr u64 ordered_depth(f32 viewDepth) noexcept {
        // A NaN compares false and so counts as the nearest, like a depth of 0 or behind the camera.
        const f32 depth = viewDepth > NEAREST_BLEND_DEPTH ? std::min(viewDepth, FURTHEST_BLEND_DEPTH)
          : NEAREST_BLEND_DEPTH;
        return (std::bit_cast<u32>(depth) - std::bit_cast<u32>(NEAREST_BLEND_DEPTH)) >> 4;
    }

    static_assert(ordered_depth(0.0f) == 0, "the nearest depth is the smallest");
    static_assert(ordered_depth(FURTHEST_BLEND_DEPTH) == MASK_24, "the furthest depth fills the 24 bits");
}

draw_list_builder::draw_list_builder() {}

draw_list_builder::~draw_list_builder() {}

u64 draw_list_builder::opaque_key(
  draw_variant variant,
  u32 materialIndex,
  u32 meshIndex,
  u32 submesh,
  f32 depthBucket
) noexcept {
    const u64 depth = static_cast<u64>(math::clamp(depthBucket, 0.0f, 255.0f));
    return variant_prefix(variant) | ((static_cast<u64>(materialIndex) & MASK_22) << 34) |
      ((static_cast<u64>(meshIndex) & MASK_22) << 12) | ((static_cast<u64>(submesh) & 0xF) << 8) | depth;
}

u64 draw_list_builder::blend_key(u8 layer, f32 viewDepth, u32 entityId) noexcept {
    // Far first: invert the depth so the largest distance sorts lowest.
    const u64 inverseDepth = MASK_24 - ordered_depth(viewDepth);
    return variant_prefix(draw_variant::BLENDED) | (static_cast<u64>(layer) << 48) | (inverseDepth << 24) |
      (static_cast<u64>(entityId) & MASK_24);
}

void draw_list_builder::clear() noexcept {
    mItems.clear();
    mWideSubmeshes = false;
    mSorted.clear();
    mBatches.clear();
}

void draw_list_builder::add(const draw_item &item, f32 viewDepth, f32 farPlane, u32 entityId) {
    CONJURE_ASSERT(
      item.materialIndex <= MAX_DRAW_KEY_INDEX && item.meshIndex <= MAX_DRAW_KEY_INDEX,
      "draw_list_builder: material / mesh index beyond the 22-bit key fields"
    );
    CONJURE_ASSERT(item.submesh < MAX_DRAW_KEY_SUBMESH, "draw_list_builder: submesh index beyond the mesh limit");
    draw_item record = item;
    if (item.variant == draw_variant::BLENDED) {
        record.sortKey = blend_key(item.layer, viewDepth, entityId);
    } else {
        if (item.submesh >= 16) {
            mWideSubmeshes = true;
        }
        const f32 bucket = farPlane > 0.0f ? math::saturate(viewDepth / farPlane) * 255.0f : 0.0f;
        record.sortKey = opaque_key(item.variant, item.materialIndex, item.meshIndex, item.submesh, bucket);
        if (reverse_winding(item)) {
            record.sortKey |= u64{1} << 56;
        }
    }
    mItems.push_back(record);
}

void draw_list_builder::build() {
    mSorted.clear();
    mBatches.clear();
    const usize count = mItems.size();
    if (count == 0) {
        return;
    }
    mKeys.resize(count);
    mOrder.resize(count);
    mScratchKeys.resize(count);
    mScratchValues.resize(count);
    for (usize index = 0; index < count; ++index) {
        mKeys[index] = mItems[index].sortKey;
        mOrder[index] = static_cast<u32>(index);
    }
    core::radix_sort_u64(mKeys, mOrder, mScratchKeys, mScratchValues);
    if (mWideSubmeshes) {
        // The first sort put each part's low four bits and depth in order. Replace those twelve
        // bits with the high twelve of the part index. A stable sort keeps the low bits and depth
        // ordered within each group. Blended keys are already complete and keep their input ties.
        constexpr u64 LOW_BITS = (u64{1} << 12) - 1;
        for (usize index = 0; index < count; ++index) {
            const draw_item &item = mItems[mOrder[index]];
            if (item.variant != draw_variant::BLENDED) {
                mKeys[index] = (item.sortKey & ~LOW_BITS) | static_cast<u64>(item.submesh >> 4);
            }
        }
        core::radix_sort_u64(mKeys, mOrder, mScratchKeys, mScratchValues);
    }

    mSorted.reserve(count);
    for (usize index = 0; index < count; ++index) {
        mSorted.push_back(mItems[mOrder[index]]);
        mSorted.back().sortKey = mKeys[index];
    }

    for (usize index = 0; index < count; ++index) {
        const draw_item &item = mSorted[index];
        const bool mergeable = item.variant != draw_variant::BLENDED && !mBatches.empty() &&
          mBatches.back().variant == item.variant && mBatches.back().doubleSided == item.doubleSided &&
          mBatches.back().mirrored == reverse_winding(item) &&
          mBatches.back().meshIndex == item.meshIndex && mBatches.back().materialIndex == item.materialIndex &&
          mBatches.back().submesh == item.submesh;
        if (mergeable) {
            ++mBatches.back().instanceCount;
            continue;
        }
        draw_batch batch = {};
        batch.variant = item.variant;
        batch.doubleSided = item.doubleSided;
        batch.mirrored = reverse_winding(item);
        batch.meshIndex = item.meshIndex;
        batch.materialIndex = item.materialIndex;
        batch.submesh = item.submesh;
        batch.firstItem = static_cast<u32>(index);
        batch.instanceCount = 1;
        mBatches.push_back(batch);
    }
}
