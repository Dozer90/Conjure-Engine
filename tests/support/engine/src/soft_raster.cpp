#include "conjure/testing/soft_raster.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

// The CPU rasteriser's core (docs/design/19_ui_system.md 13.5; docs/design/04b_editor_widget_kit.md 3.16.10), kept
// from the phase 0 spike and freed of ImGui: soft_raster_imgui.cpp adapts ImGui's draw data to it.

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

        // SDF coverage (docs/design/19_ui_system.md 13.3, 13.5). The bilinear sum of the distance field keeps 16
        // fraction bits (8 for each axis' weight) and the edge gain is converted to 16 fraction bits, so their product
        // has 32. A distance is at most 128 bytes from the edge (2^23 with its fraction) and the gain stays below
        // 2^20 (2^36 in fixed point), so the product stays below 2^59.
        constexpr i32 SDF_FRACTION_BITS = 16;
        constexpr i64 SDF_EDGE = i64{128} << SDF_FRACTION_BITS;
        constexpr f64 SDF_MAX_EDGE_GAIN = 1048576.0;
        constexpr i32 COVERAGE_FRACTION_BITS = 2 * SDF_FRACTION_BITS;
        constexpr i64 COVERAGE_ONE = i64{1} << COVERAGE_FRACTION_BITS;
        constexpr i64 COVERAGE_HALF = COVERAGE_ONE / 2;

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

        // The missing texture of a TEXTURE command: one opaque white texel, the fallback the renderer's ui_pass binds
        // for a texture that does not resolve, so the command draws its vertex colour.
        constexpr std::array<u8, 4> MISSING_TEXEL = {255, 255, 255, 255};

        /// <summary>
        /// Exact rounded division by 255 for 0 to 65535.
        /// </summary>
        [[nodiscard]] u32 divide_255(u32 value) noexcept {
            return ((value + 128u) * 257u) >> 16;
        }

        [[nodiscard]] channels unpack(u32 colour) noexcept {
            return channels{colour & 0xFFu, (colour >> 8) & 0xFFu, (colour >> 16) & 0xFFu, (colour >> 24) & 0xFFu};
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

        /// <summary>
        /// The four texels around a sample point and the point's 8-bit fractions between them: texel centres at
        /// half-texel offsets, edges clamped.
        /// </summary>
        struct bilinear_footprint {
            i64 x0 = 0;
            i64 x1 = 0;
            i64 y0 = 0;
            i64 y1 = 0;
            u32 fractionX = 0;
            u32 fractionY = 0;
        };

        [[nodiscard]] bilinear_footprint footprint(const raster_texture &texture, i64 u, i64 v) noexcept {
            const i64 sampleU = u - PIXEL_CENTRE;
            const i64 sampleV = v - PIXEL_CENTRE;
            const i64 texelX = floor_shift(sampleU);
            const i64 texelY = floor_shift(sampleV);
            const i64 maxX = static_cast<i64>(texture.width) - 1;
            const i64 maxY = static_cast<i64>(texture.height) - 1;
            return bilinear_footprint{
              std::clamp<i64>(texelX, 0, maxX),
              std::clamp<i64>(texelX + 1, 0, maxX),
              std::clamp<i64>(texelY, 0, maxY),
              std::clamp<i64>(texelY + 1, 0, maxY),
              static_cast<u32>(sampleU & (SUBPIXEL_ONE - 1)),
              static_cast<u32>(sampleV & (SUBPIXEL_ONE - 1))
            };
        }

        /// <summary>
        /// The bilinear sum of four texel values, unrounded: the value with 16 fraction bits.
        /// </summary>
        [[nodiscard]] u32 bilinear_sum(
          const bilinear_footprint &at,
          u32 topLeft,
          u32 topRight,
          u32 bottomLeft,
          u32 bottomRight
        ) noexcept {
            const u32 top = topLeft * (256u - at.fractionX) + topRight * at.fractionX;
            const u32 bottom = bottomLeft * (256u - at.fractionX) + bottomRight * at.fractionX;
            return top * (256u - at.fractionY) + bottom * at.fractionY;
        }

        /// <summary>
        /// A bilinear sum rounded to the nearest whole byte, as colours are sampled.
        /// </summary>
        [[nodiscard]] u32 round_sum(u32 sum) noexcept {
            return (sum + 32768u) >> 16;
        }

        [[nodiscard]] channels sample_rgba(const raster_texture &texture, i64 u, i64 v) noexcept {
            const bilinear_footprint at = footprint(texture, u, v);
            const u8 *row0 = texture.pixels + at.y0 * static_cast<i64>(texture.width) * 4;
            const u8 *row1 = texture.pixels + at.y1 * static_cast<i64>(texture.width) * 4;
            std::array<u32, 4> sampled = {};
            for (usize channel = 0; channel < 4; ++channel) {
                const i64 offset = static_cast<i64>(channel);
                sampled[channel] = round_sum(bilinear_sum(
                  at,
                  row0[at.x0 * 4 + offset],
                  row0[at.x1 * 4 + offset],
                  row1[at.x0 * 4 + offset],
                  row1[at.x1 * 4 + offset]
                ));
            }
            return channels{sampled[0], sampled[1], sampled[2], sampled[3]};
        }

        /// <summary>
        /// The unrounded bilinear sum of an R8 texture: the byte value with 16 fraction bits.
        /// </summary>
        [[nodiscard]] u32 sample_r8(const raster_texture &texture, i64 u, i64 v) noexcept {
            const bilinear_footprint at = footprint(texture, u, v);
            const u8 *row0 = texture.pixels + at.y0 * static_cast<i64>(texture.width);
            const u8 *row1 = texture.pixels + at.y1 * static_cast<i64>(texture.width);
            return bilinear_sum(at, row0[at.x0], row0[at.x1], row1[at.x0], row1[at.x1]);
        }

        /// <summary>
        /// The SDF coverage of docs/design/19_ui_system.md 13.3 for an unrounded distance sample (16 fraction bits)
        /// and a fixed-point edge gain (16 fraction bits): saturate(0.5 + (s - 128) * edgeGain), rounded to the
        /// nearest 1/255 once (13.5), as a byte.
        /// </summary>
        [[nodiscard]] u32 sdf_coverage(u32 distanceSum, i64 fixedGain) noexcept {
            const i64 offset = static_cast<i64>(distanceSum) - SDF_EDGE;
            const i64 coverage = std::clamp<i64>(offset * fixedGain + COVERAGE_HALF, 0, COVERAGE_ONE);
            return static_cast<u32>((coverage * 255 + COVERAGE_HALF) >> COVERAGE_FRACTION_BITS);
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

        /// <summary>
        /// What one command draws with: its material, the texture it samples (the white texel when a TEXTURE
        /// command's own is missing) and, for SDF, the edge gain in fixed point.
        /// </summary>
        struct command_shading {
            raster_material material = raster_material::TEXTURE;
            const raster_texture *texture = nullptr;
            i64 fixedGain = 0;
        };

        /// <summary>
        /// The colour a pixel takes before blending: the vertex colour shaded by the command's material at a
        /// fixed-point texture coordinate.
        /// </summary>
        [[nodiscard]] channels shade(const command_shading &shading, const channels &colour, i64 u, i64 v) noexcept {
            switch (shading.material) {
                case raster_material::SOLID:
                    return colour;
                case raster_material::COVERAGE:
                    return channels{
                      colour.r,
                      colour.g,
                      colour.b,
                      divide_255(colour.a * round_sum(sample_r8(*shading.texture, u, v)))
                    };
                case raster_material::SDF:
                    return channels{
                      colour.r,
                      colour.g,
                      colour.b,
                      divide_255(colour.a * sdf_coverage(sample_r8(*shading.texture, u, v), shading.fixedGain))
                    };
                case raster_material::TEXTURE:
                    break;
            }
            return modulate(colour, sample_rgba(*shading.texture, u, v));
        }

        /// <summary>
        /// The texture format a material reads.
        /// </summary>
        [[nodiscard]] raster_texture_format format_of(raster_material material) noexcept {
            return material == raster_material::TEXTURE ? raster_texture_format::RGBA8 : raster_texture_format::R8;
        }

        /// <summary>
        /// True when every index of the command lies in the list and names a vertex the list holds.
        /// </summary>
        [[nodiscard]] bool indices_valid(const raster_draw_list &list, const raster_command &command) noexcept {
            const u64 first = command.firstIndex;
            const u64 count = command.indexCount;
            if (first > list.indices.size() || count > list.indices.size() - first) {
                return false;
            }
            for (u64 index = first; index < first + count; ++index) {
                const u64 vertex = static_cast<u64>(command.vertexOffset) + list.indices[index];
                if (vertex >= list.vertices.size()) {
                    return false;
                }
            }
            return true;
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

    raster_stats soft_raster::draw(const raster_draw_list &list) {
        raster_stats stats = {};
        const raster_texture missingTexture = {0, 1, 1, MISSING_TEXEL.data(), raster_texture_format::RGBA8};
        const i64 width = static_cast<i64>(mWidth);
        const i64 height = static_cast<i64>(mHeight);

        for (const raster_command &command : list.commands) {
            ++stats.commands;
            if (!indices_valid(list, command)) {
                ++stats.rejectedCommands;
                continue;
            }
            command_shading shading = {};
            shading.material = command.material;
            if (command.material == raster_material::SDF) {
                const f64 gain = static_cast<f64>(command.edgeGain);
                // Negated so that a NaN is refused as well.
                if (!(gain >= 0.0 && gain < SDF_MAX_EDGE_GAIN)) {
                    ++stats.rejectedCommands;
                    continue;
                }
                const f64 scale = static_cast<f64>(i64{1} << SDF_FRACTION_BITS);
                shading.fixedGain = static_cast<i64>(std::llround(gain * scale));
            }

            // The scissor exactly as imgui_renderer.cpp computes it for D3D12 and Vulkan: clamped to the target in
            // floating point, then the minimum truncated and the maximum rounded up, so a fractional clip edge keeps
            // the pixel it cuts through. The negated tests also refuse a NaN.
            const f32 clipLeft = std::max(command.clip.left, 0.0f);
            const f32 clipTop = std::max(command.clip.top, 0.0f);
            const f32 clipRight = std::min(command.clip.right, static_cast<f32>(mWidth));
            const f32 clipBottom = std::min(command.clip.bottom, static_cast<f32>(mHeight));
            if (!(clipRight > clipLeft) || !(clipBottom > clipTop)) {
                continue;
            }
            // The target's size in f32 can round up past it (from 2^24 pixels), so the maximum is clamped again.
            const i64 clipMinX = static_cast<i64>(clipLeft);
            const i64 clipMinY = static_cast<i64>(clipTop);
            const i64 clipMaxX = std::min(static_cast<i64>(std::ceil(clipRight)), width);
            const i64 clipMaxY = std::min(static_cast<i64>(std::ceil(clipBottom)), height);

            if (command.material != raster_material::SOLID) {
                const raster_texture *texture = find_texture(command.texture);
                const bool usable = texture != nullptr && texture->pixels != nullptr && texture->width != 0 &&
                  texture->height != 0 && texture->format == format_of(command.material);
                if (!usable) {
                    ++stats.unknownTextures;
                    // The GPU rule (ui_pass): a glyph page that is missing or not ready is not drawn, since its white
                    // fallback would read as the inside of every glyph; an image draws white.
                    if (command.material != raster_material::TEXTURE) {
                        continue;
                    }
                    texture = &missingTexture;
                }
                shading.texture = texture;
            }
            // SOLID reads no texture; its coordinates are still mapped through one texel, which keeps the range check
            // of every material the same.
            const raster_texture &mapped = shading.texture != nullptr ? *shading.texture : missingTexture;
            const f32 textureWidth = static_cast<f32>(mapped.width);
            const f32 textureHeight = static_cast<f32>(mapped.height);

            const u32 *indices = list.indices.data() + command.firstIndex;
            const raster_vertex *vertices = list.vertices.data() + command.vertexOffset;
            for (u32 element = 0; element + 2 < command.indexCount; element += 3) {
                std::array<fixed_vertex, 3> corners = {};
                bool inRange = true;
                for (u32 corner = 0; corner < 3 && inRange; ++corner) {
                    const raster_vertex &source = vertices[indices[element + corner]];
                    const std::optional<i64> x = to_fixed(source.x, MAX_FIXED_POSITION);
                    const std::optional<i64> y = to_fixed(source.y, MAX_FIXED_POSITION);
                    const std::optional<i64> u = to_fixed(source.u * textureWidth, MAX_FIXED_TEXEL);
                    const std::optional<i64> v = to_fixed(source.v * textureHeight, MAX_FIXED_TEXEL);
                    inRange = x.has_value() && y.has_value() && u.has_value() && v.has_value();
                    if (inRange) {
                        corners[corner] = fixed_vertex{*x, *y, *u, *v, source.colour};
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
                    flatSource = shade(shading, colour0, v0.u, v0.v);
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
                                const pixel_weights reduced = reduce_weights(weight0, weight1, weight2, weightShift);
                                channels vertexColour = colour0;
                                if (!flatColour) {
                                    vertexColour.r = interpolate_channel(reduced, colour0.r, colour1.r, colour2.r);
                                    vertexColour.g = interpolate_channel(reduced, colour0.g, colour1.g, colour2.g);
                                    vertexColour.b = interpolate_channel(reduced, colour0.b, colour1.b, colour2.b);
                                    vertexColour.a = interpolate_channel(reduced, colour0.a, colour1.a, colour2.a);
                                }
                                i64 u = v0.u;
                                i64 v = v0.v;
                                if (!flatTexel) {
                                    u = interpolate_coordinate(reduced, v0.u, v1.u, v2.u);
                                    v = interpolate_coordinate(reduced, v0.v, v1.v, v2.v);
                                }
                                blend(pixel, shade(shading, vertexColour, u, v));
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
        return stats;
    }
}
