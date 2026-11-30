#include "conjure/testing/soft_raster.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

// The CPU rasteriser of ImDrawData (docs/design/04b_editor_widget_kit.md 3.16.10), kept from the phase 0 spike.

namespace conjure::testing {

    namespace {
        constexpr i32 SUBPIXEL_BITS = 8;
        constexpr i64 SUBPIXEL_ONE = i64{1} << SUBPIXEL_BITS;
        constexpr i64 PIXEL_CENTRE = SUBPIXEL_ONE / 2;

        // The largest magnitudes, in fixed point, of a position (2^21 pixels) and of a texture coordinate (2^21
        // texels). Position differences then stay within 2^30 and an edge function, a difference of two of their
        // products, within 2^61 (a pixel centre one pixel beyond a vertex adds far less than the headroom left).
        constexpr i64 MAX_FIXED_POSITION = i64{1} << 29;
        constexpr i64 MAX_FIXED_TEXEL = i64{1} << 29;

        // Interpolation adds three products of a weight (at most the doubled area) and a value (a texture
        // coordinate or a colour channel), plus a rounding term. Each product kept below 2^61 keeps the sum below
        // 2^63.
        constexpr i32 MAX_PRODUCT_BITS = 61;
        constexpr i64 MAX_CHANNEL = 255;

        struct fixed_vertex {
            i64 x = 0;
            i64 y = 0;
            i64 u = 0;      // texels, SUBPIXEL_BITS fraction bits
            i64 v = 0;
            u32 colour = 0;
        };

        struct channels {
            u32 r = 0;
            u32 g = 0;
            u32 b = 0;
            u32 a = 0;
        };

        // The missing texture: one opaque magenta texel.
        constexpr std::array<u8, 4> MISSING_TEXEL = {255, 0, 255, 255};

        /// <summary>
        /// Exact rounded division by 255 for 0 to 65535.
        /// </summary>
        [[nodiscard]] u32 divide_255(u32 value) noexcept {
            return ((value + 128u) * 257u) >> 16;
        }

        [[nodiscard]] channels unpack(u32 colour) noexcept {
            return channels{
              (colour >> IM_COL32_R_SHIFT) & 0xFFu,
              (colour >> IM_COL32_G_SHIFT) & 0xFFu,
              (colour >> IM_COL32_B_SHIFT) & 0xFFu,
              (colour >> IM_COL32_A_SHIFT) & 0xFFu
            };
        }

        /// <summary>
        /// The value in fixed point, or nothing when it is not finite or its magnitude is not below 'limit'.
        /// </summary>
        [[nodiscard]] std::optional<i64> to_fixed(f32 value, i64 limit) noexcept {
            const f64 scaled = static_cast<f64>(value) * static_cast<f64>(SUBPIXEL_ONE);
            // Negated so that a NaN, which compares false with everything, is refused as well.
            if (!(std::abs(scaled) < static_cast<f64>(limit))) {
                return std::nullopt;
            }
            return static_cast<i64>(std::llround(scaled));
        }

        [[nodiscard]] i32 significant_bits(i64 nonNegative) noexcept {
            return static_cast<i32>(std::bit_width(static_cast<u64>(nonNegative)));
        }

        [[nodiscard]] i64 floor_shift(i64 value) noexcept {
            // An arithmetic shift floors negative values too.
            return value >> SUBPIXEL_BITS;
        }

        [[nodiscard]] i64 edge(const fixed_vertex &from, const fixed_vertex &to, i64 x, i64 y) noexcept {
            return (to.x - from.x) * (y - from.y) - (to.y - from.y) * (x - from.x);
        }

        [[nodiscard]] bool is_top_left(const fixed_vertex &from, const fixed_vertex &to) noexcept {
            return (from.y == to.y && to.x > from.x) || (to.y < from.y);
        }

        [[nodiscard]] channels sample_bilinear(const raster_texture &texture, i64 u, i64 v) noexcept {
            const i64 sampleU = u - PIXEL_CENTRE;
            const i64 sampleV = v - PIXEL_CENTRE;
            const i64 texelX = floor_shift(sampleU);
            const i64 texelY = floor_shift(sampleV);
            const u32 fractionX = static_cast<u32>(sampleU & (SUBPIXEL_ONE - 1));
            const u32 fractionY = static_cast<u32>(sampleV & (SUBPIXEL_ONE - 1));
            const i64 maxX = static_cast<i64>(texture.width) - 1;
            const i64 maxY = static_cast<i64>(texture.height) - 1;
            const i64 x0 = std::clamp<i64>(texelX, 0, maxX);
            const i64 x1 = std::clamp<i64>(texelX + 1, 0, maxX);
            const i64 y0 = std::clamp<i64>(texelY, 0, maxY);
            const i64 y1 = std::clamp<i64>(texelY + 1, 0, maxY);
            const u8 *row0 = texture.rgba + y0 * static_cast<i64>(texture.width) * 4;
            const u8 *row1 = texture.rgba + y1 * static_cast<i64>(texture.width) * 4;
            std::array<u32, 4> sampled = {};
            for (usize channel = 0; channel < 4; ++channel) {
                const u32 topLeft = row0[x0 * 4 + static_cast<i64>(channel)];
                const u32 topRight = row0[x1 * 4 + static_cast<i64>(channel)];
                const u32 bottomLeft = row1[x0 * 4 + static_cast<i64>(channel)];
                const u32 bottomRight = row1[x1 * 4 + static_cast<i64>(channel)];
                const u32 top = topLeft * (256u - fractionX) + topRight * fractionX;
                const u32 bottom = bottomLeft * (256u - fractionX) + bottomRight * fractionX;
                sampled[channel] = (top * (256u - fractionY) + bottom * fractionY + 32768u) >> 16;
            }
            return channels{sampled[0], sampled[1], sampled[2], sampled[3]};
        }

        void blend(u8 *pixel, const channels &source) noexcept {
            if (source.a == 0) {
                return;
            }
            const u32 inverse = 255u - source.a;
            pixel[0] = static_cast<u8>(divide_255(source.r * source.a + pixel[0] * inverse));
            pixel[1] = static_cast<u8>(divide_255(source.g * source.a + pixel[1] * inverse));
            pixel[2] = static_cast<u8>(divide_255(source.b * source.a + pixel[2] * inverse));
            pixel[3] = static_cast<u8>(source.a + divide_255(pixel[3] * inverse));
        }

        /// <summary>
        /// The barycentric weights of one pixel inside a triangle, shifted right for a giant triangle, and their sum.
        /// Inside, every weight is at least 0 and the three add up to the doubled area, so the sum stays positive.
        /// </summary>
        struct pixel_weights {
            i64 weight0 = 0;
            i64 weight1 = 0;
            i64 weight2 = 0;
            i64 total = 0;
        };

        [[nodiscard]] pixel_weights reduce_weights(i64 weight0, i64 weight1, i64 weight2, i32 shift) noexcept {
            pixel_weights reduced = {weight0 >> shift, weight1 >> shift, weight2 >> shift, 0};
            reduced.total = reduced.weight0 + reduced.weight1 + reduced.weight2;
            return reduced;
        }

        /// <summary>
        /// A colour channel across the triangle, rounded to the nearest value.
        /// </summary>
        [[nodiscard]] u32 interpolate_channel(const pixel_weights &weights, u32 first, u32 second, u32 third) noexcept {
            const i64 sum = weights.weight0 * first + weights.weight1 * second + weights.weight2 * third;
            return static_cast<u32>((sum + weights.total / 2) / weights.total);
        }

        /// <summary>
        /// A fixed-point texture coordinate across the triangle, truncated toward zero.
        /// </summary>
        [[nodiscard]] i64 interpolate_coordinate(
          const pixel_weights &weights,
          i64 first,
          i64 second,
          i64 third
        ) noexcept {
            return (weights.weight0 * first + weights.weight1 * second + weights.weight2 * third) / weights.total;
        }

        [[nodiscard]] i64 pixel_floor(i64 fixedValue) noexcept {
            return floor_shift(fixedValue - PIXEL_CENTRE);
        }

        [[nodiscard]] channels modulate(const channels &colour, const channels &texel) noexcept {
            return channels{
              divide_255(colour.r * texel.r),
              divide_255(colour.g * texel.g),
              divide_255(colour.b * texel.b),
              divide_255(colour.a * texel.a)
            };
        }
    }

    soft_raster::soft_raster(u32 width, u32 height) :
        mPixels(static_cast<usize>(width) * static_cast<usize>(height) * 4u, 0),
        mWidth(width),
        mHeight(height) {}

    soft_raster::~soft_raster() = default;

    soft_raster::soft_raster(soft_raster &&other) noexcept :
        mPixels(std::exchange(other.mPixels, {})),
        mTextures(std::exchange(other.mTextures, {})),
        mWidth(std::exchange(other.mWidth, 0u)),
        mHeight(std::exchange(other.mHeight, 0u)) {}

    soft_raster &soft_raster::operator=(soft_raster &&other) noexcept {
        if (this == &other) {
            return *this;
        }
        mPixels = std::exchange(other.mPixels, {});
        mTextures = std::exchange(other.mTextures, {});
        mWidth = std::exchange(other.mWidth, 0u);
        mHeight = std::exchange(other.mHeight, 0u);
        return *this;
    }

    void soft_raster::add_texture(const raster_texture &texture) {
        for (raster_texture &existing : mTextures) {
            if (existing.id == texture.id) {
                existing = texture;
                return;
            }
        }
        mTextures.push_back(texture);
    }

    void soft_raster::clear(const core::rgba8 &colour) noexcept {
        for (usize index = 0; index < mPixels.size(); index += 4) {
            mPixels[index + 0] = colour.r;
            mPixels[index + 1] = colour.g;
            mPixels[index + 2] = colour.b;
            mPixels[index + 3] = colour.a;
        }
    }

    core::rgba8 soft_raster::pixel(u32 x, u32 y) const noexcept {
        if (x >= mWidth || y >= mHeight) {
            return core::rgba8{0, 0, 0, 0};
        }
        const usize index = (static_cast<usize>(y) * mWidth + x) * 4u;
        return core::rgba8{mPixels[index], mPixels[index + 1], mPixels[index + 2], mPixels[index + 3]};
    }

    u64 soft_raster::pixel_hash() const noexcept {
        u64 hash = 14695981039346656037ull;
        for (const u8 byte : mPixels) {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    core::image soft_raster::to_image() const {
        core::image result(mWidth, mHeight);
        if (!result.is_empty()) {
            std::memcpy(result.pixels().data(), mPixels.data(), mPixels.size());
        }
        return result;
    }

    core::result<void> soft_raster::write_png(const std::filesystem::path &path) const {
        return to_image().save_png(path);
    }

    const raster_texture *soft_raster::find_texture(u64 id) const noexcept {
        for (const raster_texture &texture : mTextures) {
            if (texture.id == id) {
                return &texture;
            }
        }
        return nullptr;
    }

    raster_stats soft_raster::draw(const ImDrawData &drawData) {
        raster_stats stats = {};
        const raster_texture missingTexture = {0, 1, 1, MISSING_TEXEL.data()};
        const i64 width = static_cast<i64>(mWidth);
        const i64 height = static_cast<i64>(mHeight);
        const ImVec2 offset = drawData.DisplayPos;
        const ImVec2 scale = drawData.FramebufferScale;

        for (i32 listIndex = 0; listIndex < drawData.CmdListsCount; ++listIndex) {
            const ImDrawList &list = *drawData.CmdLists[listIndex];
            for (const ImDrawCmd &command : list.CmdBuffer) {
                ++stats.commands;
                if (command.UserCallback != nullptr) {
                    ++stats.callbacksSkipped;
                    continue;
                }

                // The scissor exactly as imgui_renderer.cpp computes it for D3D12 and Vulkan: offset, scaled and
                // clamped to the target in floating point, then the minimum truncated and the maximum rounded up, so a
                // fractional clip edge keeps the pixel it cuts through. The negated tests also refuse a NaN.
                const f32 clipLeft = std::max((command.ClipRect.x - offset.x) * scale.x, 0.0f);
                const f32 clipTop = std::max((command.ClipRect.y - offset.y) * scale.y, 0.0f);
                const f32 clipRight = std::min((command.ClipRect.z - offset.x) * scale.x, static_cast<f32>(mWidth));
                const f32 clipBottom = std::min((command.ClipRect.w - offset.y) * scale.y, static_cast<f32>(mHeight));
                if (!(clipRight > clipLeft) || !(clipBottom > clipTop)) {
                    continue;
                }
                // The target's size in f32 can round up past it (from 2^24 pixels), so the maximum is clamped again.
                const i64 clipMinX = static_cast<i64>(clipLeft);
                const i64 clipMinY = static_cast<i64>(clipTop);
                const i64 clipMaxX = std::min(static_cast<i64>(std::ceil(clipRight)), width);
                const i64 clipMaxY = std::min(static_cast<i64>(std::ceil(clipBottom)), height);

                const raster_texture *texture = find_texture(static_cast<u64>(command.GetTexID()));
                if (texture == nullptr || texture->rgba == nullptr || texture->width == 0 || texture->height == 0) {
                    ++stats.unknownTextures;
                    texture = &missingTexture;
                }
                const f32 textureWidth = static_cast<f32>(texture->width);
                const f32 textureHeight = static_cast<f32>(texture->height);

                const ImDrawIdx *indices = list.IdxBuffer.Data + command.IdxOffset;
                const ImDrawVert *vertices = list.VtxBuffer.Data + command.VtxOffset;
                for (u32 element = 0; element + 2 < command.ElemCount; element += 3) {
                    std::array<fixed_vertex, 3> corners = {};
                    bool inRange = true;
                    for (u32 corner = 0; corner < 3 && inRange; ++corner) {
                        const ImDrawVert &source = vertices[indices[element + corner]];
                        const std::optional<i64> x = to_fixed((source.pos.x - offset.x) * scale.x, MAX_FIXED_POSITION);
                        const std::optional<i64> y = to_fixed((source.pos.y - offset.y) * scale.y, MAX_FIXED_POSITION);
                        const std::optional<i64> u = to_fixed(source.uv.x * textureWidth, MAX_FIXED_TEXEL);
                        const std::optional<i64> v = to_fixed(source.uv.y * textureHeight, MAX_FIXED_TEXEL);
                        inRange = x.has_value() && y.has_value() && u.has_value() && v.has_value();
                        if (inRange) {
                            corners[corner] = fixed_vertex{*x, *y, *u, *v, source.col};
                        }
                    }
                    if (!inRange) {
                        ++stats.outOfRangeTriangles;
                        continue;
                    }
                    i64 area = edge(corners[0], corners[1], corners[2].x, corners[2].y);
                    if (area == 0) {
                        continue;
                    }
                    if (area < 0) {
                        std::swap(corners[1], corners[2]);
                        area = -area;
                    }
                    ++stats.triangles;
                    const fixed_vertex &v0 = corners[0];
                    const fixed_vertex &v1 = corners[1];
                    const fixed_vertex &v2 = corners[2];

                    // The pixels whose centres can fall inside, clipped to the scissor.
                    const i64 startX = std::max(clipMinX, pixel_floor(std::min({v0.x, v1.x, v2.x})));
                    const i64 endX = std::min(clipMaxX - 1, pixel_floor(std::max({v0.x, v1.x, v2.x})) + 1);
                    const i64 startY = std::max(clipMinY, pixel_floor(std::min({v0.y, v1.y, v2.y})));
                    const i64 endY = std::min(clipMaxY - 1, pixel_floor(std::max({v0.y, v1.y, v2.y})) + 1);
                    if (endX < startX || endY < startY) {
                        continue;
                    }

                    // A weight is at most the doubled area. For a giant triangle (a zoomed image) its product with a
                    // texture coordinate could pass 64 bits, so the weights drop their low bits first. Shifting by k
                    // moves the coordinate by less than 3 * 2^k / area times the coordinates' spread, which k's
                    // choice keeps below 3 * 2^(2b - 59) steps for coordinates below 2^b steps. For the triangles
                    // of an ordinary frame the shift is 0 and the interpolation is exact.
                    const i64 largestValue = std::max({
                      MAX_CHANNEL,
                      std::abs(v0.u),
                      std::abs(v1.u),
                      std::abs(v2.u),
                      std::abs(v0.v),
                      std::abs(v1.v),
                      std::abs(v2.v)
                    });
                    const i32 weightShift = std::max(
                      0,
                      significant_bits(area) + significant_bits(largestValue) - MAX_PRODUCT_BITS
                    );

                    // Top-left rule: a centre exactly on an edge belongs to the triangle only for its top and left
                    // edges, so neighbouring triangles never shade a pixel twice.
                    const i64 bias0 = is_top_left(v1, v2) ? 0 : -1;
                    const i64 bias1 = is_top_left(v2, v0) ? 0 : -1;
                    const i64 bias2 = is_top_left(v0, v1) ? 0 : -1;

                    const bool flatColour = v0.colour == v1.colour && v1.colour == v2.colour;
                    const bool flatTexel = v0.u == v1.u && v1.u == v2.u && v0.v == v1.v && v1.v == v2.v;
                    const bool flat = flatColour && flatTexel;
                    if (flat) {
                        ++stats.flatTriangles;
                    }
                    const channels colour0 = unpack(v0.colour);
                    const channels colour1 = unpack(v1.colour);
                    const channels colour2 = unpack(v2.colour);
                    channels flatSource = {};
                    if (flat) {
                        flatSource = modulate(colour0, sample_bilinear(*texture, v0.u, v0.v));
                    }

                    const i64 firstCentreX = startX * SUBPIXEL_ONE + PIXEL_CENTRE;
                    const i64 firstCentreY = startY * SUBPIXEL_ONE + PIXEL_CENTRE;
                    i64 rowWeight0 = edge(v1, v2, firstCentreX, firstCentreY);
                    i64 rowWeight1 = edge(v2, v0, firstCentreX, firstCentreY);
                    i64 rowWeight2 = edge(v0, v1, firstCentreX, firstCentreY);
                    const i64 stepX0 = -(v2.y - v1.y) * SUBPIXEL_ONE;
                    const i64 stepX1 = -(v0.y - v2.y) * SUBPIXEL_ONE;
                    const i64 stepX2 = -(v1.y - v0.y) * SUBPIXEL_ONE;
                    const i64 stepY0 = (v2.x - v1.x) * SUBPIXEL_ONE;
                    const i64 stepY1 = (v0.x - v2.x) * SUBPIXEL_ONE;
                    const i64 stepY2 = (v1.x - v0.x) * SUBPIXEL_ONE;

                    for (i64 y = startY; y <= endY; ++y) {
                        i64 weight0 = rowWeight0;
                        i64 weight1 = rowWeight1;
                        i64 weight2 = rowWeight2;
                        u8 *pixel = mPixels.data() + (static_cast<usize>(y) * mWidth + static_cast<usize>(startX)) * 4u;
                        for (i64 x = startX; x <= endX; ++x, pixel += 4) {
                            const bool inside = (weight0 + bias0) >= 0 && (weight1 + bias1) >= 0 &&
                              (weight2 + bias2) >= 0;
                            if (inside) {
                                ++stats.pixelsShaded;
                                if (flat) {
                                    blend(pixel, flatSource);
                                } else {
                                    const pixel_weights reduced =
                                      reduce_weights(weight0, weight1, weight2, weightShift);
                                    channels vertexColour = colour0;
                                    if (!flatColour) {
                                        vertexColour.r = interpolate_channel(reduced, colour0.r, colour1.r, colour2.r);
                                        vertexColour.g = interpolate_channel(reduced, colour0.g, colour1.g, colour2.g);
                                        vertexColour.b = interpolate_channel(reduced, colour0.b, colour1.b, colour2.b);
                                        vertexColour.a = interpolate_channel(reduced, colour0.a, colour1.a, colour2.a);
                                    }
                                    channels texel = {255, 255, 255, 255};
                                    if (flatTexel) {
                                        texel = sample_bilinear(*texture, v0.u, v0.v);
                                    } else {
                                        const i64 u = interpolate_coordinate(reduced, v0.u, v1.u, v2.u);
                                        const i64 v = interpolate_coordinate(reduced, v0.v, v1.v, v2.v);
                                        texel = sample_bilinear(*texture, u, v);
                                    }
                                    blend(pixel, modulate(vertexColour, texel));
                                }
                            }
                            weight0 += stepX0;
                            weight1 += stepX1;
                            weight2 += stepX2;
                        }
                        rowWeight0 += stepY0;
                        rowWeight1 += stepY1;
                        rowWeight2 += stepY2;
                    }
                }
            }
        }
        return stats;
    }
}
