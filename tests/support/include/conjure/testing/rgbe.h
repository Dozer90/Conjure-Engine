#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Radiance fixtures for the renderer and golden scenes. Keep the header and scanline writers separate
// so decoder tests can also supply malformed bytes and mix flat and run-length rows in one file.

namespace conjure::testing {

    using rgbe_pixel = std::array<u8, 4>;

    enum class rgbe_runs : u8 {
        COMPRESS = 0,
        LITERALS_ONLY
    };

    /// <summary>
    /// The RGBE bytes of a non-negative radiance. The largest channel sets the shared exponent.
    /// </summary>
    [[nodiscard]] inline rgbe_pixel to_rgbe(const math::vec3 &pixel) {
        const f32 largest = std::max(pixel.x, std::max(pixel.y, pixel.z));
        if (largest < 1.0e-32f) {
            return {0, 0, 0, 0};
        }
        int exponent = 0;
        static_cast<void>(std::frexp(largest, &exponent));
        const f32 scale = 256.0f / std::ldexp(1.0f, exponent);
        return {
          static_cast<u8>(pixel.x * scale),
          static_cast<u8>(pixel.y * scale),
          static_cast<u8>(pixel.z * scale),
          static_cast<u8>(exponent + 128)
        };
    }

    /// <summary>Standard Radiance header for top-to-bottom rows.</summary>
    [[nodiscard]] inline std::string radiance_header(u32 width, u32 height) {
        return "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X " + std::to_string(width) +
          "\n";
    }

    /// <summary>
    /// A Radiance file with the header text followed by the scanline bytes as given.
    /// </summary>
    [[nodiscard]] inline std::vector<std::byte> radiance_file(
      std::string_view header,
      std::span<const u8> scanlines
    ) {
        std::vector<std::byte> bytes = {};
        for (const char character : header) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        for (const u8 value : scanlines) {
            bytes.push_back(static_cast<std::byte>(value));
        }
        return bytes;
    }

    /// <summary>Append four bytes per pixel in RGBE order without a scanline marker.</summary>
    inline void append_flat_scanline(std::vector<u8> &out, std::span<const rgbe_pixel> pixels) {
        for (const rgbe_pixel &pixel : pixels) {
            out.insert(out.end(), pixel.begin(), pixel.end());
        }
    }

    /// <summary>
    /// The width marker and four channels, each in runs of 3 to 127 equal bytes and literal chunks of
    /// up to 128 bytes. The golden sky uses literal chunks even for repeated colours.
    /// </summary>
    inline void append_run_length_scanline(
      std::vector<u8> &out,
      std::span<const rgbe_pixel> pixels,
      rgbe_runs runs = rgbe_runs::COMPRESS
    ) {
        const usize width = pixels.size();
        out.insert(out.end(), {2, 2, static_cast<u8>(width >> 8u), static_cast<u8>(width & 0xFFu)});
        for (usize channel = 0; channel < 4; ++channel) {
            const auto value = [&](usize x) { return pixels[x][channel]; };
            const auto run_at = [&](usize x) {
                if (runs == rgbe_runs::LITERALS_ONLY) {
                    return usize{1};
                }
                usize length = 1;
                while (x + length < width && length < 127 && value(x + length) == value(x)) {
                    ++length;
                }
                return length;
            };
            usize x = 0;
            while (x < width) {
                const usize run = run_at(x);
                if (run >= 3) {
                    out.push_back(static_cast<u8>(128 + run));
                    out.push_back(value(x));
                    x += run;
                    continue;
                }
                const usize start = x;
                while (x < width && x - start < 128 && run_at(x) < 3) {
                    ++x;
                }
                out.push_back(static_cast<u8>(x - start));
                for (usize index = start; index < x; ++index) {
                    out.push_back(value(index));
                }
            }
        }
    }
}
