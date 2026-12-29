#include "renderer/import/mip_generator.h"

#include "conjure/core/math.h"

#include <algorithm>
#include <array>
#include <cmath>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    /// <summary>
    /// Decoded value of every sRGB byte, built once.
    /// </summary>
    [[nodiscard]] const std::array<f32, 256> &srgb_decode_table() noexcept {
        static const std::array<f32, 256> table = []() {
            std::array<f32, 256> values = {};
            for (usize index = 0; index < values.size(); ++index) {
                values[index] = detail::srgb_to_linear(static_cast<f32>(index) / 255.0f);
            }
            return values;
        }();
        return table;
    }

    [[nodiscard]] u8 to_byte(f32 value) noexcept {
        return static_cast<u8>(std::lround(math::saturate(value) * 255.0f));
    }

    [[nodiscard]] bool has_transparency(std::span<const std::byte> pixels) noexcept {
        for (usize alpha = 3; alpha < pixels.size(); alpha += 4) {
            if (pixels[alpha] != std::byte{255}) {
                return true;
            }
        }
        return false;
    }

    struct footprint {
        std::array<u32, 3> weights = {};
        u32 count = 0;
    };

    // The first source texel is always 2 * index. For a width of 2N + 1, each output covers
    // 2 + 1/N texels starting index/N into that first texel. Keep the overlaps in units of 1/N.
    [[nodiscard]] footprint coverage(u32 size, u32 index) noexcept {
        if (size == 1) {
            return {{1, 0, 0}, 1};
        }
        if (size % 2 == 0) {
            return {{1, 1, 0}, 2};
        }
        const u32 half = size / 2;
        return {{half - index, half, index + 1}, 3};
    }

    [[nodiscard]] texture_mip downsample_translucent(const texture_mip &source) {
        texture_mip result = {};
        result.width = std::max<u32>(1, source.width / 2);
        result.height = std::max<u32>(1, source.height / 2);
        result.pixels.resize(static_cast<usize>(result.width) * result.height * 4);
        const auto &decode = srgb_decode_table();
        for (u32 y = 0; y < result.height; ++y) {
            const footprint rows = coverage(source.height, y);
            for (u32 x = 0; x < result.width; ++x) {
                const footprint columns = coverage(source.width, x);
                std::array<f32, 3> colour = {};
                std::array<f32, 3> hidden = {};
                u64 area = 0;
                u64 alpha = 0;
                for (u32 dy = 0; dy < rows.count; ++dy) {
                    const usize row = static_cast<usize>(2 * y + dy) * source.width;
                    for (u32 dx = 0; dx < columns.count; ++dx) {
                        const std::byte *pixel = source.pixels.data() + (row + 2 * x + dx) * 4;
                        const u64 weight = static_cast<u64>(rows.weights[dy]) * columns.weights[dx];
                        const u64 visible = weight * static_cast<u8>(pixel[3]);
                        area += weight;
                        alpha += visible;
                        for (usize channel = 0; channel < 3; ++channel) {
                            const f32 linear = decode[static_cast<u8>(pixel[channel])];
                            colour[channel] += linear * static_cast<f32>(visible);
                            hidden[channel] += linear * static_cast<f32>(weight);
                        }
                    }
                }
                // Store straight colour again. A fully transparent box keeps its average hidden
                // colour, which has no influence on a visible texel at the next level.
                std::byte *out = result.pixels.data() + (static_cast<usize>(y) * result.width + x) * 4;
                for (usize channel = 0; channel < 3; ++channel) {
                    const f32 average = alpha == 0 ? hidden[channel] / static_cast<f32>(area)
                                                   : colour[channel] / static_cast<f32>(alpha);
                    out[channel] = static_cast<std::byte>(to_byte(detail::linear_to_srgb(average)));
                }
                out[3] = static_cast<std::byte>((alpha + area / 2) / area);
            }
        }
        return result;
    }
}

f32 conjure::renderer::detail::srgb_to_linear(f32 encoded) noexcept {
    const f32 value = math::saturate(encoded);
    if (value <= 0.04045f) {
        return value / 12.92f;
    }
    return std::pow((value + 0.055f) / 1.055f, 2.4f);
}

f32 conjure::renderer::detail::linear_to_srgb(f32 linear) noexcept {
    const f32 value = math::saturate(linear);
    if (value <= 0.0031308f) {
        return value * 12.92f;
    }
    return 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

texture_mip conjure::renderer::detail::downsample_rgba8(const texture_mip &source, bool srgb) {
    texture_mip result = {};
    result.width = std::max<u32>(1, source.width / 2);
    result.height = std::max<u32>(1, source.height / 2);
    result.pixels.resize(static_cast<usize>(result.width) * result.height * 4);

    const std::array<f32, 256> &decode = srgb_decode_table();
    const auto sourcePixel = [&source](u32 x, u32 y) -> const std::byte * {
        const u32 clampedX = std::min(x, source.width - 1);
        const u32 clampedY = std::min(y, source.height - 1);
        return source.pixels.data() + (static_cast<usize>(clampedY) * source.width + clampedX) * 4;
    };

    for (u32 y = 0; y < result.height; ++y) {
        for (u32 x = 0; x < result.width; ++x) {
            std::array<f32, 4> sum = {0.0f, 0.0f, 0.0f, 0.0f};
            for (u32 dy = 0; dy < 2; ++dy) {
                for (u32 dx = 0; dx < 2; ++dx) {
                    const std::byte *texel = sourcePixel(x * 2 + dx, y * 2 + dy);
                    for (usize channel = 0; channel < 3; ++channel) {
                        const u8 encoded = static_cast<u8>(texel[channel]);
                        sum[channel] += srgb ? decode[encoded] : static_cast<f32>(encoded) / 255.0f;
                    }
                    sum[3] += static_cast<f32>(static_cast<u8>(texel[3])) / 255.0f;
                }
            }
            std::byte *destination = result.pixels.data() + (static_cast<usize>(y) * result.width + x) * 4;
            for (usize channel = 0; channel < 3; ++channel) {
                const f32 average = sum[channel] * 0.25f;
                destination[channel] = static_cast<std::byte>(to_byte(srgb ? linear_to_srgb(average) : average));
            }
            destination[3] = static_cast<std::byte>(to_byte(sum[3] * 0.25f));
        }
    }
    return result;
}

std::vector<texture_mip> conjure::renderer::detail::generate_rgba8_mips(
  u32 width,
  u32 height,
  std::span<const std::byte> pixels,
  bool srgb
) {
    std::vector<texture_mip> chain = {};
    texture_mip base = {};
    base.width = width;
    base.height = height;
    base.pixels.assign(pixels.begin(), pixels.end());
    chain.push_back(std::move(base));
    // Decide once for the chain. Even if a later level rounds to opaque, it still needs its odd edges.
    const bool translucent = srgb && has_transparency(pixels);
    while (chain.back().width > 1 || chain.back().height > 1) {
        chain.push_back(translucent ? downsample_translucent(chain.back()) : downsample_rgba8(chain.back(), srgb));
    }
    return chain;
}
