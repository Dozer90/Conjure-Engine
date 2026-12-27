#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "renderer/import/ibl_baker.h"
#include "renderer/import/jpeg_xl_codec.h"

#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_payload.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// environment_asset.h (docs/design/02_renderer.md R13, 3.6, R34): cubemap storage, equirect
// decoding and sampling, the deterministic CPU bake (SH9 + GGX prefilter), the .cenv blob, the
// importer and the loader. The .hdr files are written in-test (flat and run-length RGBE, no binary assets), the
// JPEG XL equirects through the renderer's encoder.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

// The renderer's private JPEG XL codec writes the equirect fixtures, and its private baker shows the bake's float
// sums; conjure::testing has a detail namespace of its own.
namespace codec = conjure::renderer::detail;
namespace ibl = conjure::renderer::detail;

namespace {

    using rgbe_pixel = std::array<u8, 4>;

    // The bias of a Radiance exponent byte plus the mantissa's 8 fraction bits: radiance = mantissa x 2^(e - 136).
    constexpr int RGBE_EXPONENT_BIAS = 128 + 8;

    // Radiance's float2rgbe. tests/golden/golden_test_support.cpp has the same encoder as rgbe() and a literal-only
    // run-length writer in sky_hdr(): a fix to one belongs in the other until they share a test-support header.

    /// <summary>
    /// The RGBE bytes of a radiance: the largest channel sets the shared exponent, black is all zero.
    /// </summary>
    [[nodiscard]] rgbe_pixel to_rgbe(const math::vec3 &pixel) {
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

    /// <summary>
    /// The radiance an RGBE pixel stands for, exact in a float.
    /// </summary>
    [[nodiscard]] math::vec3 from_rgbe(const rgbe_pixel &pixel) {
        if (pixel[3] == 0) {
            return math::vec3(0.0f);
        }
        const f32 scale = std::ldexp(1.0f, static_cast<int>(pixel[3]) - RGBE_EXPONENT_BIAS);
        return math::vec3(
          static_cast<f32>(pixel[0]) * scale,
          static_cast<f32>(pixel[1]) * scale,
          static_cast<f32>(pixel[2]) * scale
        );
    }

    /// <summary>
    /// The RGB floats a decoder must give for these pixels, in order.
    /// </summary>
    [[nodiscard]] std::vector<f32> expected_rgb(std::span<const rgbe_pixel> pixels) {
        std::vector<f32> rgb = {};
        for (const rgbe_pixel &pixel : pixels) {
            const math::vec3 radiance = from_rgbe(pixel);
            rgb.insert(rgb.end(), {radiance.x, radiance.y, radiance.z});
        }
        return rgb;
    }

    [[nodiscard]] std::string radiance_header(u32 width, u32 height) {
        return "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X " + std::to_string(width) +
          "\n";
    }

    /// <summary>
    /// A Radiance file: the header text, then the scanline bytes as given.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> radiance_file(std::string_view header, std::span<const u8> scanlines) {
        std::vector<std::byte> bytes = {};
        for (const char character : header) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        for (const u8 value : scanlines) {
            bytes.push_back(static_cast<std::byte>(value));
        }
        return bytes;
    }

    void append_flat_scanline(std::vector<u8> &out, std::span<const rgbe_pixel> pixels) {
        for (const rgbe_pixel &pixel : pixels) {
            out.insert(out.end(), pixel.begin(), pixel.end());
        }
    }

    /// <summary>
    /// One scanline in new-style run-length form: the marker 2, 2 and the width, then each channel as runs of 3 to
    /// 127 equal bytes and literal chunks of up to 128 other bytes.
    /// </summary>
    void append_run_length_scanline(std::vector<u8> &out, std::span<const rgbe_pixel> pixels) {
        const usize width = pixels.size();
        out.insert(out.end(), {2, 2, static_cast<u8>(width >> 8u), static_cast<u8>(width & 0xFFu)});
        for (usize channel = 0; channel < 4; ++channel) {
            const auto value = [&](usize x) { return pixels[x][channel]; };
            const auto run_at = [&](usize x) {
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

    /// <summary>
    /// Pixels whose every row and column differ: mantissas 128 + x and 128 + y, so a row decoded from the wrong
    /// bytes, or not at all, shows.
    /// </summary>
    [[nodiscard]] std::vector<rgbe_pixel> distinct_pixels(u32 width, u32 height) {
        std::vector<rgbe_pixel> pixels = {};
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                pixels.push_back({static_cast<u8>(128 + x), static_cast<u8>(128 + y), 200, 130});
            }
        }
        return pixels;
    }

    /// <summary>
    /// A Radiance .hdr with flat (non run-length) RGBE scanlines; width below 8 keeps every reader on the
    /// flat path. Row 0 is the top (zenith).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> encode_hdr(u32 width, u32 height, std::span<const math::vec3> rgb) {
        std::vector<u8> scanlines = {};
        for (const math::vec3 &pixel : rgb) {
            const rgbe_pixel encoded = to_rgbe(pixel);
            scanlines.insert(scanlines.end(), encoded.begin(), encoded.end());
        }
        return radiance_file(radiance_header(width, height), scanlines);
    }

    [[nodiscard]] std::vector<std::byte> two_row_hdr() {
        std::vector<math::vec3> rgb = {};
        rgb.insert(rgb.end(), 4, math::vec3(0.0f, 0.0f, 2.0f));   // top row: blue
        rgb.insert(rgb.end(), 4, math::vec3(2.0f, 0.0f, 0.0f));   // bottom row: red
        return encode_hdr(4, 2, rgb);
    }

    /// <summary>
    /// The pixels of two_row_hdr() as a float JPEG XL tagged linear sRGB: 2.0 and 0.0 are exact in RGBE, so
    /// both files decode to the same floats.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> two_row_jpeg_xl() {
        std::vector<f32> rgb = {};
        for (u32 index = 0; index < 4; ++index) {
            rgb.insert(rgb.end(), {0.0f, 0.0f, 2.0f});
        }
        for (u32 index = 0; index < 4; ++index) {
            rgb.insert(rgb.end(), {2.0f, 0.0f, 0.0f});
        }
        std::vector<std::byte> samples(rgb.size() * sizeof(f32));
        std::memcpy(samples.data(), rgb.data(), samples.size());
        codec::jpeg_xl_encode_desc desc = {};
        desc.width = 4;
        desc.height = 2;
        desc.channelCount = 3;
        desc.sampleType = codec::jpeg_xl_sample_type::FLOAT32;
        desc.colourEncoding = codec::jpeg_xl_colour_encoding::LINEAR_SRGB;
        desc.frames.push_back(samples);
        core::result<std::vector<std::byte>> encoded = codec::encode_jpeg_xl(desc, nullptr);
        CONJURE_REQUIRE_OK(encoded);
        return std::move(encoded).value();
    }

    [[nodiscard]] environment_bake_options small_options() {
        environment_bake_options options = {};
        options.skySize = 8;
        options.prefilteredSize = 8;
        options.sampleCount = 8;
        return options;
    }

    /// <summary>
    /// Imports 'bytes' as assets://sky/'name' with small_options() through 'importer'.
    /// </summary>
    [[nodiscard]] core::result<assets::import_output> cook_environment(
      const environment_importer &importer,
      std::string_view name,
      std::span<const std::byte> bytes
    ) {
        core::vfs::memory_file_system fileSystem = {};
        assets::sub_asset_table subAssets = {};
        const core::json::document settings = small_options().to_document();
        assets::import_context context(
          fileSystem,
          std::string("assets://sky/") + std::string(name),
          std::string("assets/sky/") + std::string(name),
          bytes,
          settings.root(),
          "windows",
          renderer_support::test_asset_id(15),
          subAssets,
          {}
        );
        return importer.import(context);
    }

    [[nodiscard]] std::vector<std::byte> bytes_of(std::string_view text) {
        std::vector<std::byte> bytes = {};
        for (const char character : text) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        return bytes;
    }

    // A .cenv cubemap header: size (u32), mip count (u32), texel count (u64).
    constexpr usize CUBEMAP_HEADER_SIZE = 16;

    /// <summary>
    /// Offset of the sky cubemap header in a .cenv blob: magic, version, the name, then nine SH vec3s.
    /// </summary>
    [[nodiscard]] usize sky_header_offset(const environment_asset &environment) noexcept {
        return 4 + 4 + 4 + environment.name().size() + 9 * sizeof(math::vec3);
    }
}

TEST_SUITE("renderer/environment_asset") {

    TEST_CASE("environment_asset - a sky preview reads one bounded mip face and rejects a broken header") {
        class sky_file final : public core::vfs::file {
            public:
                std::vector<std::byte> bytes = {};
                usize read = 0;

                core::result<usize> read_at(u64 offset, std::span<std::byte> out) override {
                    const usize start = static_cast<usize>(std::min<u64>(offset, bytes.size()));
                    const usize count = std::min(out.size(), bytes.size() - start);
                    std::copy_n(bytes.data() + start, count, out.data());
                    read += count;
                    return count;
                }

                u64 size() const noexcept override {
                    return bytes.size();
                }
        };
        sky_file file = {};
        file.bytes = environment_asset::uniform(math::vec3(3, 1, 0), 64).write_blob();
        constexpr usize OFFSET = 37;
        file.bytes.insert(file.bytes.begin(), OFFSET, std::byte{0});
        const auto preview = environment_asset::read_preview(file, OFFSET, 7);
        CONJURE_REQUIRE_OK(preview);
        CHECK(preview.value().width() == 8);
        CHECK(preview.value().height() == 8);
        const auto pixel = preview.value().pixel(3, 3);
        CHECK(pixel.r > pixel.g);
        CHECK(pixel.g > 0);
        CHECK(pixel.b == 0);
        CHECK(pixel.a == 255);
        CHECK(file.read <= 64 + 8 * 8 * 8);
        CHECK_FALSE(environment_asset::read_preview(file, OFFSET, 0).has_value());
        CHECK_FALSE(environment_asset::read_preview(file, std::numeric_limits<u64>::max(), 7).has_value());
        CHECK_FALSE(environment_asset::read_preview(file, 0, 7).has_value());
        file.bytes.resize(file.bytes.size() / 4);
        CHECK_FALSE(environment_asset::read_preview(file, OFFSET, 7).has_value());
        file.bytes[OFFSET + 8] = std::byte{0xff};
        file.bytes[OFFSET + 9] = std::byte{0xff};
        CHECK_FALSE(environment_asset::read_preview(file, OFFSET, 7).has_value());
    }

    TEST_CASE("cubemap_data - offsets, lengths and texel reads follow the mip-major face-major layout") {
        cubemap_data cubemap = {};
        cubemap.size = 4;
        cubemap.mipCount = 3;
        CHECK(cubemap.mip_size(0) == 4);
        CHECK(cubemap.mip_size(1) == 2);
        CHECK(cubemap.mip_size(2) == 1);
        CHECK(cubemap.mip_size(9) == 1);
        CHECK(cubemap.face_length(0) == 64);
        CHECK(cubemap.face_length(1) == 16);
        CHECK(cubemap.face_offset(0, 0) == 0);
        CHECK(cubemap.face_offset(0, 1) == 64);
        CHECK(cubemap.face_offset(1, 0) == 64 * 6);
        CHECK(cubemap.face_offset(1, 3) == 64 * 6 + 16 * 3);
        CHECK(cubemap.face_offset(2, 0) == 64 * 6 + 16 * 6);
        CHECK_FALSE(cubemap.is_consistent());
        cubemap.texels.assign((64 + 16 + 4) * 6, pack_half(0.0f));
        CHECK(cubemap.is_consistent());
        const usize index = cubemap.face_offset(1, 2) + (1 * 2 + 1) * 4;
        cubemap.texels[index] = pack_half(0.25f);
        cubemap.texels[index + 1] = pack_half(0.5f);
        cubemap.texels[index + 2] = pack_half(1.0f);
        CONJURE_CHECK_APPROX(cubemap.texel(1, 2, 1, 1), math::vec3(0.25f, 0.5f, 1.0f));
        CONJURE_CHECK_APPROX(cubemap.texel(0, 0, 0, 0), math::vec3(0.0f));
        CONJURE_CHECK_APPROX(cubemap.texel(5, 5, 5, 5), math::vec3(0.0f));   // out of range reads black
        cubemap_data empty = {};
        CHECK(empty.is_consistent());
        empty.texels.push_back(0);
        CHECK_FALSE(empty.is_consistent());
    }

    TEST_CASE("cubemap_texel_direction - face centres map to the axis directions") {
        CONJURE_CHECK_APPROX(cubemap_texel_direction(0, 2, 2, 5), math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(cubemap_texel_direction(1, 2, 2, 5), math::vec3(-1.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(cubemap_texel_direction(2, 2, 2, 5), math::vec3(0.0f, 1.0f, 0.0f));
        CONJURE_CHECK_APPROX(cubemap_texel_direction(3, 2, 2, 5), math::vec3(0.0f, -1.0f, 0.0f));
        CONJURE_CHECK_APPROX(cubemap_texel_direction(4, 2, 2, 5), math::vec3(0.0f, 0.0f, 1.0f));
        CONJURE_CHECK_APPROX(cubemap_texel_direction(5, 2, 2, 5), math::vec3(0.0f, 0.0f, -1.0f));
        // Every texel direction is unit length and lies on its face.
        for (u32 face = 0; face < CUBEMAP_FACE_COUNT; ++face) {
            for (u32 y = 0; y < 4; ++y) {
                for (u32 x = 0; x < 4; ++x) {
                    const math::vec3 direction = cubemap_texel_direction(face, x, y, 4);
                    CHECK(glm::length(direction) == doctest::Approx(1.0f));
                    const f32 major = face < 2 ? direction.x : (face < 4 ? direction.y : direction.z);
                    CHECK((face % 2 == 0 ? major : -major) > 0.0f);
                }
            }
        }
    }

    TEST_CASE("equirect_image - decode_hdr reads flat RGBE scanlines and sample looks up by direction") {
        const std::vector<std::byte> encoded = two_row_hdr();
        core::result<equirect_image> decoded = equirect_image::decode_hdr(encoded);
        CONJURE_REQUIRE_OK(decoded);
        const equirect_image &image = decoded.value();
        CHECK(image.width == 4);
        CHECK(image.height == 2);
        CHECK(image.is_valid());
        CHECK(image.rgb.size() == 24);
        CHECK(image.rgb[2] == doctest::Approx(2.0f).epsilon(0.01));
        CHECK(image.rgb[12] == doctest::Approx(2.0f).epsilon(0.01));
        // Up samples the top row, down the bottom row, the horizon a blend of both.
        CONJURE_CHECK_APPROX(image.sample(math::vec3(0.0f, 1.0f, 0.0f)), math::vec3(0.0f, 0.0f, 2.0f));
        CONJURE_CHECK_APPROX(image.sample(math::vec3(0.0f, -1.0f, 0.0f)), math::vec3(2.0f, 0.0f, 0.0f));
        const math::vec3 horizon = image.sample(math::vec3(1.0f, 0.0f, 0.0f));
        CHECK(horizon.x == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(horizon.z == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(horizon.y == doctest::Approx(0.0f));

        CONJURE_CHECK_ERROR(equirect_image::decode_hdr({}), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(equirect_image::decode_hdr(bytes_of("#?RADIANCE garbage")), renderer_error::DECODE_FAILED);
        CONJURE_CHECK_ERROR(equirect_image::decode_hdr(bytes_of("not an hdr at all")), renderer_error::DECODE_FAILED);

        const equirect_image constant = equirect_image::constant(3, 2, math::vec3(0.5f, 0.25f, 0.125f));
        CHECK(constant.is_valid());
        CONJURE_CHECK_APPROX(constant.sample(math::vec3(0.3f, -0.7f, 0.2f)), math::vec3(0.5f, 0.25f, 0.125f));
        equirect_image invalid = {};
        CHECK_FALSE(invalid.is_valid());
        invalid.width = 2;
        invalid.height = 1;
        CHECK_FALSE(invalid.is_valid());
    }

    TEST_CASE("bake_environment - a constant image bakes to constant cubemaps and pi times the radiance") {
        const equirect_image source = equirect_image::constant(16, 8, math::vec3(0.5f, 0.25f, 1.0f));
        core::result<environment_asset> baked = bake_environment(source, small_options(), nullptr);
        CONJURE_REQUIRE_OK(baked);
        const environment_asset &environment = baked.value();
        CHECK(environment.sky().size == 8);
        CHECK(environment.sky().mipCount == 4);
        CHECK(environment.sky().is_consistent());
        CHECK(environment.prefiltered().size == 8);
        CHECK(environment.prefiltered().mipCount == 4);
        CHECK(environment.prefiltered().is_consistent());
        CHECK(
          environment.gpu_byte_size() == (environment.sky().texels.size() + environment.prefiltered().texels.size()) * 2
        );
        for (u32 mip = 0; mip < 4; ++mip) {
            for (u32 face = 0; face < CUBEMAP_FACE_COUNT; ++face) {
                CAPTURE(mip);
                CAPTURE(face);
                const math::vec3 sky = environment.sky().texel(mip, face, 0, 0);
                CHECK(sky.x == doctest::Approx(0.5f).epsilon(0.01));
                CHECK(sky.y == doctest::Approx(0.25f).epsilon(0.01));
                CHECK(sky.z == doctest::Approx(1.0f).epsilon(0.01));
                const math::vec3 specular = environment.prefiltered().texel(mip, face, 0, 0);
                CHECK(specular.x == doctest::Approx(0.5f).epsilon(0.03));
                CHECK(specular.z == doctest::Approx(1.0f).epsilon(0.03));
            }
        }
        // The SH irradiance of a uniform environment is pi * L in every direction.
        const std::array<math::vec3, 4> directions = {
          math::vec3(0.0f, 1.0f, 0.0f),
          math::vec3(1.0f, 0.0f, 0.0f),
          math::vec3(0.0f, 0.0f, -1.0f),
          glm::normalize(math::vec3(1.0f, 1.0f, 1.0f)),
        };
        for (const math::vec3 &direction : directions) {
            const math::vec3 irradiance = evaluate_sh9_irradiance(environment.irradiance(), direction);
            CHECK(irradiance.x == doctest::Approx(math::PI * 0.5f).epsilon(0.05));
            CHECK(irradiance.y == doctest::Approx(math::PI * 0.25f).epsilon(0.05));
            CHECK(irradiance.z == doctest::Approx(math::PI * 1.0f).epsilon(0.05));
        }
        CHECK(environment.name().empty());
    }

    TEST_CASE("bake_environment - a two-tone sky keeps blue above and red below in every product") {
        core::result<equirect_image> decoded = equirect_image::decode_hdr(two_row_hdr());
        CONJURE_REQUIRE_OK(decoded);
        core::result<environment_asset> baked = bake_environment(decoded.value(), small_options(), nullptr);
        CONJURE_REQUIRE_OK(baked);
        const environment_asset &environment = baked.value();
        // +Y face is blue, -Y face is red, at every mip.
        for (u32 mip = 0; mip < environment.sky().mipCount; ++mip) {
            const math::vec3 up = environment.sky().texel(mip, 2, 0, 0);
            const math::vec3 down = environment.sky().texel(mip, 3, 0, 0);
            CHECK(up.z > up.x);
            CHECK(down.x > down.z);
        }
        const math::vec3 upSpecular = environment.prefiltered().texel(0, 2, 2, 2);
        const math::vec3 downSpecular = environment.prefiltered().texel(0, 3, 2, 2);
        CHECK(upSpecular.z > upSpecular.x);
        CHECK(downSpecular.x > downSpecular.z);
        const math::vec3 upIrradiance = evaluate_sh9_irradiance(environment.irradiance(), math::vec3(0.0f, 1.0f, 0.0f));
        const math::vec3 downIrradiance = evaluate_sh9_irradiance(
          environment.irradiance(),
          math::vec3(0.0f, -1.0f, 0.0f)
        );
        CHECK(upIrradiance.z > upIrradiance.x);
        CHECK(downIrradiance.x > downIrradiance.z);
        CHECK(upIrradiance.y == doctest::Approx(0.0f).epsilon(1.0e-3));
        // Irradiance is never negative.
        for (f32 angle = 0.0f; angle < math::TWO_PI; angle += 0.3f) {
            const math::vec3 irradiance = evaluate_sh9_irradiance(
              environment.irradiance(),
              math::vec3(std::cos(angle), std::sin(angle), 0.0f)
            );
            CHECK(irradiance.x >= 0.0f);
            CHECK(irradiance.z >= 0.0f);
        }
    }

    TEST_CASE("bake_environment - the bake is deterministic and bit-identical with and without jobs") {
        core::result<equirect_image> decoded = equirect_image::decode_hdr(two_row_hdr());
        CONJURE_REQUIRE_OK(decoded);
        core::result<environment_asset> first = bake_environment(decoded.value(), small_options(), nullptr);
        core::result<environment_asset> second = bake_environment(decoded.value(), small_options(), nullptr);
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(second);
        CHECK(first.value() == second.value());
        CHECK(first.value().write_blob() == second.value().write_blob());

        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        core::result<environment_asset> parallel = bake_environment(decoded.value(), small_options(), &jobs);
        jobs.stop();
        CONJURE_REQUIRE_OK(parallel);
        CHECK(parallel.value() == first.value());
        CHECK(parallel.value().write_blob() == first.value().write_blob());
    }

    TEST_CASE("bake_environment - invalid images and options fail with INVALID_ARGUMENT") {
        const equirect_image source = equirect_image::constant(8, 4, math::vec3(1.0f));
        CONJURE_CHECK_ERROR(
          bake_environment(equirect_image(), small_options(), nullptr),
          core::error_code::INVALID_ARGUMENT
        );
        environment_bake_options options = small_options();
        options.skySize = 12;
        CONJURE_CHECK_ERROR(bake_environment(source, options, nullptr), core::error_code::INVALID_ARGUMENT);
        options = small_options();
        options.skySize = 4;
        CONJURE_CHECK_ERROR(bake_environment(source, options, nullptr), core::error_code::INVALID_ARGUMENT);
        options = small_options();
        options.prefilteredSize = 16;
        CONJURE_CHECK_ERROR(bake_environment(source, options, nullptr), core::error_code::INVALID_ARGUMENT);
        options = small_options();
        options.sampleCount = 0;
        CONJURE_CHECK_ERROR(bake_environment(source, options, nullptr), core::error_code::INVALID_ARGUMENT);
        options = small_options();
        options.prefilteredSize = 6;
        CONJURE_CHECK_ERROR(bake_environment(source, options, nullptr), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("environment_bake_options - JSON round-trips, defaults apply and wrong types fail") {
        const environment_bake_options defaults = {};
        CHECK(defaults.skySize == 512);
        CHECK(defaults.prefilteredSize == 128);
        CHECK(defaults.sampleCount == 128);
        environment_bake_options options = small_options();
        const core::json::document document = options.to_document();
        CHECK(document.root()["skySize"].as_i64() == 8);
        CHECK(document.root()["prefilteredSize"].as_i64() == 8);
        CHECK(document.root()["sampleCount"].as_i64() == 8);
        core::result<environment_bake_options> restored = environment_bake_options::from_json(document.root());
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == options);
        core::result<environment_bake_options> partial = environment_bake_options::from_json(
          core::json::object({{"sampleCount", 16}}).root()
        );
        CONJURE_REQUIRE_OK(partial);
        CHECK(partial.value().sampleCount == 16);
        CHECK(partial.value().skySize == 512);
        core::result<environment_bake_options> absent = environment_bake_options::from_json(core::json::value());
        CONJURE_REQUIRE_OK(absent);
        CHECK(absent.value() == defaults);
        CONJURE_CHECK_ERROR(
          environment_bake_options::from_json(core::json::object({{"skySize", "big"}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          environment_bake_options::from_json(core::json::object({{"sampleCount", -4}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        const core::result<core::json::document> array = core::json::document::parse("[8]");
        CONJURE_REQUIRE_OK(array);
        CONJURE_CHECK_ERROR(
          environment_bake_options::from_json(array.value().root()),
          core::error_code::INVALID_ARGUMENT
        );
    }

    TEST_CASE("environment_asset - uniform builds the grey fallback with matching SH band 0") {
        const environment_asset grey = environment_asset::uniform(math::vec3(0.5f), 4);
        CHECK(grey.sky().size == 4);
        CHECK(grey.sky().mipCount >= 1);
        CHECK(grey.sky().is_consistent());
        CHECK(grey.prefiltered().is_consistent());
        CONJURE_CHECK_APPROX(grey.sky().texel(0, 3, 1, 1), math::vec3(0.5f));
        CONJURE_CHECK_APPROX(grey.prefiltered().texel(0, 0, 0, 0), math::vec3(0.5f));
        const math::vec3 irradiance = evaluate_sh9_irradiance(grey.irradiance(), math::vec3(0.0f, 0.0f, 1.0f));
        CHECK(irradiance.x == doctest::Approx(math::PI * 0.5f).epsilon(1.0e-3));
        for (usize coefficient = 1; coefficient < 9; ++coefficient) {
            CONJURE_CHECK_APPROX(grey.irradiance()[coefficient], math::vec3(0.0f));
        }
        CHECK(environment_asset::uniform(math::vec3(0.25f), 1).sky().size == 1);
    }

    TEST_CASE("environment_asset - write_blob and parse_blob round-trip and corrupt blobs fail with INVALID_ASSET") {
        core::result<equirect_image> decoded = equirect_image::decode_hdr(two_row_hdr());
        CONJURE_REQUIRE_OK(decoded);
        core::result<environment_asset> baked = bake_environment(decoded.value(), small_options(), nullptr);
        CONJURE_REQUIRE_OK(baked);
        baked.value().set_name("sky");
        const std::vector<std::byte> blob = baked.value().write_blob();
        CHECK(blob == baked.value().write_blob());
        core::result<environment_asset> parsed = environment_asset::parse_blob(blob);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == baked.value());
        CHECK(parsed.value().name() == "sky");
        CHECK(parsed.value().sky().mipCount == 4);
        CHECK_FALSE(parsed.value() == environment_asset());

        CONJURE_CHECK_ERROR(environment_asset::parse_blob({}), renderer_error::INVALID_ASSET);
        std::vector<std::byte> badMagic = blob;
        badMagic.at(0) = std::byte{'x'};
        CONJURE_CHECK_ERROR(environment_asset::parse_blob(badMagic), renderer_error::INVALID_ASSET);
        std::vector<std::byte> badVersion = blob;
        badVersion.at(4) = std::byte{2};
        CONJURE_CHECK_ERROR(environment_asset::parse_blob(badVersion), renderer_error::INVALID_ASSET);
        for (const usize length : {usize{4}, usize{10}, usize{60}, blob.size() / 2, blob.size() - 1}) {
            CAPTURE(length);
            CONJURE_CHECK_ERROR(
              environment_asset::parse_blob(std::span<const std::byte>(blob).subspan(0, length)),
              renderer_error::INVALID_ASSET
            );
        }
        std::vector<std::byte> trailing = blob;
        trailing.push_back(std::byte{0});
        CONJURE_CHECK_ERROR(environment_asset::parse_blob(trailing), renderer_error::INVALID_ASSET);
        // A corrupted name length or sky cubemap header (size, mip count, texel count) must be refused,
        // not allocated; corrupted name, SH or texel bytes may parse but never change the layout.
        const usize skyHeader = sky_header_offset(baked.value());
        for (usize offset = 8; offset < skyHeader + CUBEMAP_HEADER_SIZE + 1 && offset < blob.size(); ++offset) {
            CAPTURE(offset);
            std::vector<std::byte> huge = blob;
            huge[offset] = std::byte{0xFF};
            const core::result<environment_asset> result = environment_asset::parse_blob(huge);
            const bool nameLength = offset < 12;
            const bool skyHeaderField = offset >= skyHeader && offset < skyHeader + CUBEMAP_HEADER_SIZE;
            if (nameLength || skyHeaderField) {
                CHECK_FALSE(result.has_value());
            }
            if (!result.has_value()) {
                CHECK(result.get_error().is(renderer_error::INVALID_ASSET));
                continue;
            }
            CHECK(result.value().gpu_byte_size() == baked.value().gpu_byte_size());
            CHECK(result.value().sky().is_consistent());
            CHECK(result.value().prefiltered().is_consistent());
        }
    }

    TEST_CASE("environment_asset - parse_blob rejects a cubemap mip count above the size's chain") {
        const environment_asset grey = environment_asset::uniform(math::vec3(0.5f), 4);
        REQUIRE(grey.sky().mipCount == 3);
        const std::vector<std::byte> blob = grey.write_blob();
        CONJURE_REQUIRE_OK(environment_asset::parse_blob(blob));

        // A size-4 cubemap has the chain 4, 2, 1; a fourth (repeated 1x1) level used to be accepted
        // because the mip size clamps at 1.
        cubemap_data overlong = grey.sky();
        overlong.mipCount = 4;
        overlong.texels.resize(overlong.texels.size() + overlong.face_length(3) * CUBEMAP_FACE_COUNT, pack_half(0.5f));
        REQUIRE(overlong.is_consistent());
        const environment_asset tampered(overlong, grey.prefiltered(), grey.irradiance(), "uniform");
        CONJURE_CHECK_ERROR(environment_asset::parse_blob(tampered.write_blob()), renderer_error::INVALID_ASSET);
        // Non-power-of-two sizes keep their full chain.
        const environment_asset odd = environment_asset::uniform(math::vec3(0.5f), 5);
        core::result<environment_asset> parsed = environment_asset::parse_blob(odd.write_blob());
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == odd);
    }

    TEST_CASE("regression - an HDRI texel above the half range bakes to finite halves") {
        // A constant sky with a small sun of 1e6 at the image centre (+Z): RGBA16F tops out at 65504,
        // and the sun used to pack to +inf, which bloom's Karis weight turns into NaN.
        equirect_image source = equirect_image::constant(32, 16, math::vec3(1.0f));
        for (u32 y = 6; y < 10; ++y) {
            for (u32 x = 14; x < 18; ++x) {
                const usize index = (static_cast<usize>(y) * source.width + x) * 3;
                source.rgb[index] = 1.0e6f;
                source.rgb[index + 1] = 1.0e6f;
                source.rgb[index + 2] = 1.0e6f;
            }
        }
        core::result<environment_asset> baked = bake_environment(source, small_options(), nullptr);
        CONJURE_REQUIRE_OK(baked);
        const auto finite = [](const cubemap_data &cubemap) {
            return std::ranges::none_of(cubemap.texels, [](u16 half) { return (half & 0x7C00u) == 0x7C00u; });
        };
        CHECK(finite(baked.value().sky()));
        CHECK(finite(baked.value().prefiltered()));
        f32 brightest = 0.0f;
        for (const u16 half : baked.value().sky().texels) {
            brightest = std::max(brightest, unpack_half(half));
        }
        CHECK(brightest == 65504.0f);
        // Ordinary radiance is untouched.
        CHECK(baked.value().sky().texel(0, 2, 0, 0).x == doctest::Approx(1.0f).epsilon(0.01));
    }

    TEST_CASE("bake_environment - NaN, infinite, negative and overflowing radiance filled in by hand bakes finite") {
        // An infinite texel times a bilinear weight of 0 is NaN, which the SH9 projection would spread into every
        // coefficient, and the largest float overflows the mip chain's 4-texel sums. sample() reads NaN and
        // negative values as 0 and anything above MAX_ENVIRONMENT_RADIANCE as that; a bright 1e9 stays 1e9.
        const f32 infinity = std::numeric_limits<f32>::infinity();
        equirect_image dirty = equirect_image::constant(32, 16, math::vec3(1.0f));
        equirect_image clean = dirty;
        const std::array<std::array<f32, 2>, 6> texels = {{
          {infinity, MAX_ENVIRONMENT_RADIANCE}, {std::numeric_limits<f32>::quiet_NaN(), 0.0f}, {-3.0f, 0.0f},
          {-infinity, 0.0f}, {std::numeric_limits<f32>::max(), MAX_ENVIRONMENT_RADIANCE}, {1.0e9f, 1.0e9f}
        }};
        for (usize index = 0; index < texels.size(); ++index) {
            const usize offset = (static_cast<usize>(7) * dirty.width + 13 + index) * 3;
            dirty.rgb[offset] = texels[index][0];
            clean.rgb[offset] = texels[index][1];
        }
        core::result<environment_asset> dirtyBaked = bake_environment(dirty, small_options(), nullptr);
        core::result<environment_asset> cleanBaked = bake_environment(clean, small_options(), nullptr);
        CONJURE_REQUIRE_OK(dirtyBaked);
        CONJURE_REQUIRE_OK(cleanBaked);
        for (const math::vec3 &coefficient : dirtyBaked.value().irradiance()) {
            CHECK(std::isfinite(coefficient.x));
            CHECK(std::isfinite(coefficient.y));
            CHECK(std::isfinite(coefficient.z));
        }
        const math::vec3 up = evaluate_sh9_irradiance(dirtyBaked.value().irradiance(), math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(std::isfinite(up.x));
        CHECK(dirtyBaked.value() == cleanBaked.value());
        const math::vec3 towardTexels = dirty.sample(math::vec3(0.0f, 0.0f, 1.0f));
        CHECK(std::isfinite(towardTexels.x));
        CHECK(towardTexels.x <= MAX_ENVIRONMENT_RADIANCE);
    }

    TEST_CASE("regression - bake_environment integrates a sun brighter than the half range unclipped") {
        // A sun of 1e5 on a sky of 1, and the same sky a thousand times darker (a sun of 100, inside the half
        // range). The bake is linear, so the bright sky's SH9 and rough prefiltered mip are the dark one's times
        // 1000: clipping the sun at 65504 before integrating would take a third of its light. Only the stored
        // cubemap texels are clamped.
        constexpr f32 SCALE = 1000.0f;
        equirect_image bright = equirect_image::constant(64, 32, math::vec3(1.0f));
        for (u32 y = 6; y < 10; ++y) {
            for (u32 x = 30; x < 34; ++x) {
                const usize index = (static_cast<usize>(y) * bright.width + x) * 3;
                bright.rgb[index] = 1.0e5f;
                bright.rgb[index + 1] = 1.0e5f;
                bright.rgb[index + 2] = 1.0e5f;
            }
        }
        equirect_image dark = bright;
        for (f32 &value : dark.rgb) {
            value /= SCALE;
        }
        environment_bake_options options = {};
        options.skySize = 32;
        options.prefilteredSize = 16;
        options.sampleCount = 32;
        core::result<environment_asset> brightBaked = bake_environment(bright, options, nullptr);
        core::result<environment_asset> darkBaked = bake_environment(dark, options, nullptr);
        CONJURE_REQUIRE_OK(brightBaked);
        CONJURE_REQUIRE_OK(darkBaked);

        for (usize coefficient = 0; coefficient < brightBaked.value().irradiance().size(); ++coefficient) {
            CAPTURE(coefficient);
            const math::vec3 &actual = brightBaked.value().irradiance()[coefficient];
            const math::vec3 expected = darkBaked.value().irradiance()[coefficient] * SCALE;
            CHECK(actual.x == doctest::Approx(expected.x).epsilon(0.001));
            CHECK(actual.y == doctest::Approx(expected.y).epsilon(0.001));
            CHECK(actual.z == doctest::Approx(expected.z).epsilon(0.001));
        }
        // The sun dominates: band 0 is far above the sky's own share (4 pi x 0.282 = 3.5).
        CHECK(brightBaked.value().irradiance()[0].x > 1000.0f);

        const cubemap_data &brightPrefiltered = brightBaked.value().prefiltered();
        const cubemap_data &darkPrefiltered = darkBaked.value().prefiltered();
        const u32 roughest = brightPrefiltered.mipCount - 1;
        const u32 edge = brightPrefiltered.mip_size(roughest);
        for (u32 face = 0; face < CUBEMAP_FACE_COUNT; ++face) {
            for (u32 y = 0; y < edge; ++y) {
                for (u32 x = 0; x < edge; ++x) {
                    CAPTURE(face);
                    const f32 actual = brightPrefiltered.texel(roughest, face, x, y).x;
                    const f32 expected = darkPrefiltered.texel(roughest, face, x, y).x * SCALE;
                    REQUIRE(actual < 65504.0f);
                    CHECK(actual == doctest::Approx(expected).epsilon(0.003));
                }
            }
        }
    }

    TEST_CASE("bake_environment - radiance at MAX_ENVIRONMENT_RADIANCE keeps every sum of the bake finite") {
        // The bound is what the largest sums of the bake can take: the mip chain's four texels, the SH9
        // projection and the prefilter's 4096 samples (the most environment_bake_options allows).
        CHECK(MAX_ENVIRONMENT_RADIANCE > 1.0e33f);
        const equirect_image brightest = equirect_image::constant(16, 8, math::vec3(MAX_ENVIRONMENT_RADIANCE));
        ibl::cubemap_f32 sky = ibl::equirect_to_cubemap(brightest, 8, ibl::environment_mip_count(8), nullptr);
        ibl::build_mip_chain(sky, nullptr);
        const ibl::cubemap_f32 prefiltered = ibl::prefilter_ggx(sky, 2, 2, 4096, nullptr);
        const auto all_finite = [](const ibl::cubemap_f32 &cubemap) {
            return std::ranges::all_of(cubemap.texels, [](const math::vec3 &texel) {
                return std::isfinite(texel.x) && std::isfinite(texel.y) && std::isfinite(texel.z);
            });
        };
        CHECK(all_finite(sky));
        CHECK(all_finite(prefiltered));
        CHECK(prefiltered.at(1, 0, 0, 0).x == doctest::Approx(MAX_ENVIRONMENT_RADIANCE).epsilon(0.001));

        core::result<environment_asset> baked = bake_environment(brightest, small_options(), nullptr);
        CONJURE_REQUIRE_OK(baked);
        CHECK(baked.value().irradiance()[0].x ==
          doctest::Approx(MAX_ENVIRONMENT_RADIANCE * 4.0f * math::PI * 0.282095f).epsilon(0.001));
        const math::vec3 up = evaluate_sh9_irradiance(baked.value().irradiance(), math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(std::isfinite(up.x));

        // A sky at the largest float would overflow four texels' sum; it bakes as the bound does.
        const equirect_image beyond =
          equirect_image::constant(16, 8, math::vec3(std::numeric_limits<f32>::max()));
        core::result<environment_asset> beyondBaked = bake_environment(beyond, small_options(), nullptr);
        CONJURE_REQUIRE_OK(beyondBaked);
        CHECK(std::isfinite(beyondBaked.value().irradiance()[0].x));
        CHECK(beyondBaked.value() == baked.value());
        // 3: the sanitised samples change such a source's bake; 4: the engine's own Radiance reader.
        CHECK(ENVIRONMENT_IMPORTER_VERSION == 4);
    }

    TEST_CASE("environment_importer - decodes and bakes the .hdr with the settings, inline or on jobs") {
        const environment_importer importer(nullptr);
        CHECK(importer.id() == ENVIRONMENT_IMPORTER_ID);
        CHECK(importer.version() == ENVIRONMENT_IMPORTER_VERSION);
        REQUIRE(importer.extensions().size() == 1);
        CHECK(importer.extensions()[0] == ".hdr");
        CHECK(importer.default_settings().root()["skySize"].as_i64() == 512);

        core::vfs::memory_file_system fileSystem = {};
        assets::sub_asset_table subAssets = {};
        const std::vector<std::byte> hdr = two_row_hdr();
        const core::json::document settings = small_options().to_document();
        assets::import_context context(
          fileSystem,
          "assets://sky/dawn.hdr",
          "assets/sky/dawn.hdr",
          hdr,
          settings.root(),
          "windows",
          renderer_support::test_asset_id(12),
          subAssets,
          {}
        );
        core::result<assets::import_output> imported = importer.import(context);
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported.value().assets.size() == 1);
        const assets::imported_asset &primary = imported.value().assets[0];
        CHECK(primary.subPath.empty());
        CHECK(primary.type == assets::asset_type_traits<environment_asset>::id());
        CHECK(primary.displayName == "dawn");
        CHECK(primary.dependencies.empty());
        core::result<environment_asset> cooked = environment_asset::parse_blob(primary.payload);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked.value().sky().size == 8);
        CHECK(cooked.value().name() == "dawn");

        // The same import on a job system is bit-identical (the importer output is a cache key).
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        const environment_importer parallelImporter(&jobs);
        assets::import_context parallelContext(
          fileSystem,
          "assets://sky/dawn.hdr",
          "assets/sky/dawn.hdr",
          hdr,
          settings.root(),
          "windows",
          renderer_support::test_asset_id(12),
          subAssets,
          {}
        );
        core::result<assets::import_output> parallel = parallelImporter.import(parallelContext);
        jobs.stop();
        CONJURE_REQUIRE_OK(parallel);
        REQUIRE(parallel.value().assets.size() == 1);
        CHECK(parallel.value().assets[0].payload == primary.payload);

        const std::vector<std::byte> garbage = bytes_of("not radiance");
        assets::import_context badContext(
          fileSystem,
          "assets://a.hdr",
          "assets/a.hdr",
          garbage,
          settings.root(),
          "windows",
          renderer_support::test_asset_id(13),
          subAssets,
          {}
        );
        CONJURE_CHECK_ERROR(importer.import(badContext), assets::assets_error::IMPORT_FAILED);
        const core::json::document badSettings = core::json::object({{"skySize", 12}});
        assets::import_context badSettingsContext(
          fileSystem,
          "assets://a.hdr",
          "assets/a.hdr",
          hdr,
          badSettings.root(),
          "windows",
          renderer_support::test_asset_id(14),
          subAssets,
          {}
        );
        CONJURE_CHECK_ERROR(importer.import(badSettingsContext), assets::assets_error::IMPORT_FAILED);
    }

    TEST_CASE("environment_importer - bakes a float JPEG XL equirect exactly like the same .hdr") {
        // .jxl belongs to the texture importer; an HDR JPEG XL reaches this one through its .meta, and the
        // importer reads it by its signature.
        const std::vector<std::byte> hdr = two_row_hdr();
        const std::vector<std::byte> jxl = two_row_jpeg_xl();
        core::result<equirect_image> fromHdr = equirect_image::decode_hdr(hdr);
        core::result<equirect_image> fromJxl = equirect_image::decode_hdr(jxl);
        CONJURE_REQUIRE_OK(fromHdr);
        CONJURE_REQUIRE_OK(fromJxl);
        CHECK(fromJxl.value().width == fromHdr.value().width);
        CHECK(fromJxl.value().height == fromHdr.value().height);
        CHECK(fromJxl.value().rgb == fromHdr.value().rgb);

        const environment_importer importer(nullptr);
        core::result<assets::import_output> cookedHdr = cook_environment(importer, "dawn.hdr", hdr);
        core::result<assets::import_output> cookedJxl = cook_environment(importer, "dawn.jxl", jxl);
        CONJURE_REQUIRE_OK(cookedHdr);
        CONJURE_REQUIRE_OK(cookedJxl);
        REQUIRE(cookedJxl.value().assets.size() == 1);
        CHECK(cookedJxl.value().assets[0].displayName == "dawn");
        CHECK(cookedJxl.value().assets[0].payload == cookedHdr.value().assets[0].payload);

        // Decoded and baked on jobs, the bytes are the same.
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        const environment_importer parallelImporter(&jobs);
        core::result<assets::import_output> parallel = cook_environment(parallelImporter, "dawn.jxl", jxl);
        jobs.stop();
        CONJURE_REQUIRE_OK(parallel);
        CHECK(parallel.value().assets[0].payload == cookedHdr.value().assets[0].payload);

        // A truncated JPEG XL fails the import.
        const std::span<const std::byte> truncated = std::span<const std::byte>(jxl).first(jxl.size() / 2);
        CONJURE_CHECK_ERROR(cook_environment(importer, "cut.jxl", truncated), assets::assets_error::IMPORT_FAILED);
    }

    TEST_CASE("regression - code sweep W5-ENV-BAKE-NONDETERMINISM a flat .hdr decodes every row at any width") {
        // stb_image built by GCC 15 at -O2 decoded only the first row of a flat file, narrow (below 8 pixels) or wide
        // (flat scanlines at a run-length width); the other rows were whatever memory the allocator handed out.
        const std::array<std::array<u32, 2>, 6> sizes = {{{1, 5}, {4, 2}, {7, 4}, {8, 3}, {16, 4}, {9, 1}}};
        for (const std::array<u32, 2> &size : sizes) {
            CAPTURE(size[0]);
            CAPTURE(size[1]);
            const std::vector<rgbe_pixel> pixels = distinct_pixels(size[0], size[1]);
            std::vector<u8> scanlines = {};
            append_flat_scanline(scanlines, pixels);
            core::result<equirect_image> decoded =
              equirect_image::decode_hdr(radiance_file(radiance_header(size[0], size[1]), scanlines));
            CONJURE_REQUIRE_OK(decoded);
            CHECK(decoded.value().width == size[0]);
            CHECK(decoded.value().height == size[1]);
            CHECK(decoded.value().rgb == expected_rgb(pixels));
        }
    }

    TEST_CASE("regression - code sweep W5-ENV-BAKE-NONDETERMINISM a .hdr cooked twice is its pixels' bake both times") {
        // Two cooks of one flat .hdr in one process differed once a JPEG XL decode had moved the heap: the rows
        // stb_image left unwritten held whatever an earlier allocation had left there. The pixels are this case's own,
        // so no earlier decode can have left them behind; every cook must be the bake of exactly these pixels.
        constexpr u32 WIDTH = 6;
        constexpr u32 HEIGHT = 3;
        std::vector<rgbe_pixel> rgbe = {};
        for (u32 y = 0; y < HEIGHT; ++y) {
            for (u32 x = 0; x < WIDTH; ++x) {
                rgbe.push_back({
                  static_cast<u8>(150 + 7 * x),
                  static_cast<u8>(140 + 11 * y),
                  static_cast<u8>(128 + x + y),
                  static_cast<u8>(129 + y)
                });
            }
        }
        std::vector<u8> scanlines = {};
        append_flat_scanline(scanlines, rgbe);
        const std::vector<std::byte> hdr = radiance_file(radiance_header(WIDTH, HEIGHT), scanlines);
        equirect_image pixels = {};
        pixels.width = WIDTH;
        pixels.height = HEIGHT;
        pixels.rgb = expected_rgb(rgbe);
        core::result<environment_asset> expected = bake_environment(pixels, small_options(), nullptr);
        CONJURE_REQUIRE_OK(expected);
        expected.value().set_name("noon");
        const std::vector<std::byte> expectedBlob = expected.value().write_blob();

        const environment_importer importer(nullptr);
        core::result<assets::import_output> first = cook_environment(importer, "noon.hdr", hdr);
        CONJURE_REQUIRE_OK(equirect_image::decode_hdr(two_row_jpeg_xl()));
        core::result<assets::import_output> second = cook_environment(importer, "noon.hdr", hdr);
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        const environment_importer parallelImporter(&jobs);
        core::result<assets::import_output> parallel = cook_environment(parallelImporter, "noon.hdr", hdr);
        jobs.stop();
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(second);
        CONJURE_REQUIRE_OK(parallel);
        REQUIRE(first.value().assets.size() == 1);
        REQUIRE(second.value().assets.size() == 1);
        REQUIRE(parallel.value().assets.size() == 1);
        CHECK(second.value().assets[0].payload == first.value().assets[0].payload);
        CHECK(first.value().assets[0].payload == expectedBlob);
        CHECK(parallel.value().assets[0].payload == expectedBlob);
    }

    TEST_CASE("equirect_image - decode_hdr reads run-length scanlines and mixes them with flat ones per scanline") {
        // Row 0 is one value per channel (runs), row 1 all different (literal chunks), row 2 a run then literals.
        constexpr u32 WIDTH = 16;
        std::vector<rgbe_pixel> pixels(WIDTH * 3, rgbe_pixel{200, 150, 130, 129});
        for (u32 x = 0; x < WIDTH; ++x) {
            pixels[WIDTH + x] = {static_cast<u8>(128 + x), static_cast<u8>(255 - x), static_cast<u8>(140 + x), 131};
            if (x >= 5) {
                pixels[2 * WIDTH + x] = {static_cast<u8>(160 + x), 128, static_cast<u8>(200 - x), 127};
            }
        }
        const std::span<const rgbe_pixel> all = pixels;
        std::vector<u8> runLength = {};
        std::vector<u8> mixed = {};
        for (u32 y = 0; y < 3; ++y) {
            const std::span<const rgbe_pixel> row = all.subspan(y * WIDTH, WIDTH);
            append_run_length_scanline(runLength, row);
            if (y == 1) {
                append_flat_scanline(mixed, row);
            } else {
                append_run_length_scanline(mixed, row);
            }
        }
        // The encoder used both chunk kinds: one run for row 0's red channel, one literal chunk for row 1's.
        REQUIRE(runLength.at(4) == 128 + WIDTH);
        REQUIRE(runLength.at(16) == WIDTH);

        const std::vector<f32> expected = expected_rgb(pixels);
        const std::array<std::vector<u8>, 2> files = {runLength, mixed};
        for (usize file = 0; file < files.size(); ++file) {
            CAPTURE(file);
            core::result<equirect_image> decoded =
              equirect_image::decode_hdr(radiance_file(radiance_header(WIDTH, 3), files[file]));
            CONJURE_REQUIRE_OK(decoded);
            CHECK(decoded.value().width == WIDTH);
            CHECK(decoded.value().height == 3);
            CHECK(decoded.value().rgb == expected);
        }
    }

    TEST_CASE("equirect_image - decode_hdr reads #?RGBE, skips other header lines and ignores bytes after the image") {
        // Black (exponent 0, whatever the mantissas), the darkest RGBE value (a denormal), a bright one and the
        // brightest, all exact in a float; decode_hdr then holds the brightest to MAX_ENVIRONMENT_RADIANCE.
        const std::vector<rgbe_pixel> pixels = {
          rgbe_pixel{0, 0, 0, 0},
          rgbe_pixel{1, 2, 3, 1},
          rgbe_pixel{9, 99, 7, 0},
          rgbe_pixel{255, 254, 253, 236},
          rgbe_pixel{255, 255, 255, 255},
          rgbe_pixel{128, 128, 128, 129},
        };
        std::vector<u8> scanlines = {};
        append_flat_scanline(scanlines, pixels);
        scanlines.insert(scanlines.end(), {0xDE, 0xAD, 0xBE, 0xEF, 0x0A});
        const std::string header =
          "#?RGBE\n# made by hand\nEXPOSURE=2.0\nFORMAT=32-bit_rle_rgbe\nGAMMA=1.0\n\n-Y 2 +X 3\n";
        core::result<equirect_image> decoded = equirect_image::decode_hdr(radiance_file(header, scanlines));
        CONJURE_REQUIRE_OK(decoded);
        std::vector<f32> expected = expected_rgb(pixels);
        for (f32 &value : expected) {
            value = std::min(value, MAX_ENVIRONMENT_RADIANCE);
        }
        REQUIRE(decoded.value().rgb.size() == 18);
        CHECK(decoded.value().rgb == expected);
        CHECK(decoded.value().rgb[3] == std::ldexp(1.0f, -135));
        CHECK(decoded.value().rgb[6] == 0.0f);
        CHECK(decoded.value().rgb[9] == std::ldexp(255.0f, 100));
        CHECK(decoded.value().rgb[12] == MAX_ENVIRONMENT_RADIANCE);
        CHECK(decoded.value().rgb[15] == 1.0f);

        // The numbers of the resolution line are read as stb_image's strtol reads them: white space and one '+'
        // before the digits, after the space that ends "-Y " and "+X ". Spaces after the height and any text after
        // the width are accepted too.
        const std::array<std::string_view, 4> resolutionLines = {
          "-Y  2   +X  3 x\n",
          "-Y \v2 +X \f\r 3\n",
          "-Y +2 +X +3\n",
          "-Y \t +2 +X 003\n",
        };
        for (const std::string_view resolution : resolutionLines) {
            CAPTURE(resolution);
            const std::string spacedHeader = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + std::string(resolution);
            core::result<equirect_image> spaced = equirect_image::decode_hdr(radiance_file(spacedHeader, scanlines));
            CONJURE_REQUIRE_OK(spaced);
            CHECK(spaced.value().width == 3);
            CHECK(spaced.value().height == 2);
            CHECK(spaced.value().rgb == decoded.value().rgb);
        }
    }

    TEST_CASE("equirect_image - decode_hdr refuses a malformed Radiance header and an image above the size limit") {
        const std::vector<u8> pixel = {200, 200, 200, 130};
        // As in stb_image, "-Y " and "+X " end in a space and only spaces may separate the height from "+X ".
        const std::array<std::string_view, 12> malformed = {
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y\t1 +X 1\n",
          "#?RADIANCE\n\n-Y 1 +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n",
          "#?RADIANCE\n\nFORMAT=32-bit_rle_rgbe\n-Y 1 +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+Y 1 +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 -X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 0 +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 0\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1\t+X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n",
        };
        for (const std::string_view header : malformed) {
            CAPTURE(header);
            CONJURE_CHECK_ERROR(
              equirect_image::decode_hdr(radiance_file(header, pixel)),
              renderer_error::DECODE_FAILED
            );
        }
        // The size limit is checked on the header alone, before the pixels are read or allocated.
        const u32 limit = texture_asset::MAX_DIMENSION;
        const std::array<std::array<u32, 2>, 3> oversized = {{{limit + 1, 1}, {1, limit + 1}, {0xFFFFFFFFu, 2}}};
        for (const std::array<u32, 2> &size : oversized) {
            CAPTURE(size[0]);
            CAPTURE(size[1]);
            CONJURE_CHECK_ERROR(
              equirect_image::decode_hdr(radiance_file(radiance_header(size[0], size[1]), pixel)),
              core::error_code::INVALID_ARGUMENT
            );
        }
        // A number too large for 32 bits is a size above the limit too, not a malformed line.
        const std::array<std::string_view, 2> overflowing = {
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 99999999999 +X 1\n",
          "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 18446744073709551617\n",
        };
        for (const std::string_view header : overflowing) {
            CAPTURE(header);
            CONJURE_CHECK_ERROR(
              equirect_image::decode_hdr(radiance_file(header, pixel)),
              core::error_code::INVALID_ARGUMENT
            );
        }
        // At the limit the header is fine, and data far too short for it is refused as truncated.
        CONJURE_CHECK_ERROR(
          equirect_image::decode_hdr(radiance_file(radiance_header(limit, limit), pixel)),
          renderer_error::DECODE_FAILED
        );
    }

    TEST_CASE("equirect_image - decode_hdr refuses truncated and corrupt Radiance scanlines") {
        constexpr u32 WIDTH = 8;
        const std::vector<rgbe_pixel> pixels = distinct_pixels(WIDTH, 2);
        std::vector<u8> flat = {};
        append_flat_scanline(flat, pixels);
        std::vector<u8> runLength = {};
        append_run_length_scanline(runLength, std::span<const rgbe_pixel>(pixels).first(WIDTH));
        append_run_length_scanline(runLength, std::span<const rgbe_pixel>(pixels).last(WIDTH));
        const std::string header = radiance_header(WIDTH, 2);
        CONJURE_REQUIRE_OK(equirect_image::decode_hdr(radiance_file(header, flat)));
        CONJURE_REQUIRE_OK(equirect_image::decode_hdr(radiance_file(header, runLength)));

        // Every proper prefix of the scanline data ends early.
        for (const std::vector<u8> *scanlines : {&flat, &runLength}) {
            for (usize length = 0; length < scanlines->size(); ++length) {
                CAPTURE(scanlines == &flat);
                CAPTURE(length);
                CONJURE_CHECK_ERROR(
                  equirect_image::decode_hdr(radiance_file(header, std::span<const u8>(*scanlines).first(length))),
                  renderer_error::DECODE_FAILED
                );
            }
        }

        // A marker naming another width, a chunk of 0, a run and a literal chunk longer than the pixels left.
        const std::array<std::vector<u8>, 4> corrupt = {{
          {2, 2, 0, WIDTH - 1, 136, 1, 136, 1, 136, 1, 136, 1},
          {2, 2, 0, WIDTH, 0, 1, 136, 1, 136, 1, 136, 1, 136, 1},
          {2, 2, 0, WIDTH, 137, 1, 136, 1, 136, 1, 136, 1},
          {2, 2, 0, WIDTH, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9, 136, 1, 136, 1, 136, 1},
        }};
        for (usize index = 0; index < corrupt.size(); ++index) {
            CAPTURE(index);
            std::vector<u8> scanlines = corrupt[index];
            scanlines.insert(scanlines.end(), runLength.begin(), runLength.end());
            CONJURE_CHECK_ERROR(
              equirect_image::decode_hdr(radiance_file(header, scanlines)),
              renderer_error::DECODE_FAILED
            );
        }
    }

    // A texture case beside the reader's cases, since this file holds the Radiance writers; it belongs in
    // test_texture_asset.cpp once the writers live in a shared test-support header.
    TEST_CASE("texture_asset - decode reduces a Radiance file the way stb_image reduces HDR, whatever its name") {
        // texture_asset::decode reaches the reader by the file's signature, whatever its name, and ignores the colour
        // space as it does for every format but JPEG XL. stb_image's reduction: each channel to the power 1/2.2,
        // times 255, plus 0.5, clamped; alpha opaque. 0.5 gives 186.58 there.
        const std::vector<rgbe_pixel> pixels = {
          rgbe_pixel{128, 64, 0, 129},
          rgbe_pixel{128, 0, 0, 131},
          rgbe_pixel{0, 0, 0, 0},
          rgbe_pixel{128, 128, 128, 129},
        };
        std::vector<u8> scanlines = {};
        append_flat_scanline(scanlines, pixels);
        const std::vector<std::byte> file = radiance_file(radiance_header(2, 2), scanlines);
        const std::array<u8, 16> expected = {255, 186, 0, 255, 255, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255};
        const std::array<texture_colour_space, 2> colourSpaces = {
          texture_colour_space::SRGB,
          texture_colour_space::LINEAR,
        };
        for (const texture_colour_space colourSpace : colourSpaces) {
            CAPTURE(static_cast<int>(colourSpace));
            core::result<texture_asset> decoded = texture_asset::decode(file, colourSpace, false);
            CONJURE_REQUIRE_OK(decoded);
            CHECK(decoded.value().width() == 2);
            CHECK(decoded.value().height() == 2);
            REQUIRE(decoded.value().mips().size() == 1);
            const std::vector<std::byte> &mip = decoded.value().mips()[0].pixels;
            REQUIRE(mip.size() == expected.size());
            for (usize index = 0; index < expected.size(); ++index) {
                CAPTURE(index);
                CHECK(static_cast<u8>(mip[index]) == expected[index]);
            }
        }
        // Its failures are the reader's, named for decode_rgba8, the decoder behind texture_asset::decode.
        const core::result<texture_asset> truncated = texture_asset::decode(
          std::span<const std::byte>(file).first(file.size() - 1),
          texture_colour_space::SRGB,
          false
        );
        CONJURE_CHECK_ERROR(truncated, renderer_error::DECODE_FAILED);
        CHECK(truncated.get_error().message().starts_with("decode_rgba8: Radiance .hdr:"));
    }

    TEST_CASE("environment_loader - loads a blob and falls back to the uniform grey environment") {
        const environment_loader loader = {};
        CHECK(loader.type() == assets::asset_type_traits<environment_asset>::id());
        const environment_asset source = environment_asset::uniform(math::vec3(0.75f, 0.5f, 0.25f), 4);
        const std::vector<std::byte> blob = source.write_blob();
        assets::load_context context = {};
        context.id = renderer_support::test_asset_id(15);
        context.type = loader.type();
        core::result<assets::asset_payload> loaded = loader.load_cpu(context, blob);
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE(assets::payload_as<environment_asset>(loaded.value()) != nullptr);
        CHECK(*assets::payload_as<environment_asset>(loaded.value()) == source);
        core::result<assets::asset_payload> finalised = loader.finalise(
          assets::finalise_context{},
          std::move(loaded).value()
        );
        CONJURE_REQUIRE_OK(finalised);
        CHECK(*assets::payload_as<environment_asset>(finalised.value()) == source);
        CONJURE_CHECK_ERROR(
          loader.load_cpu(context, std::span<const std::byte>(blob).subspan(0, 7)),
          renderer_error::INVALID_ASSET
        );
        core::result<assets::asset_payload> fallback = loader.create_fallback();
        CONJURE_REQUIRE_OK(fallback);
        const environment_asset *grey = assets::payload_as<environment_asset>(fallback.value());
        REQUIRE(grey != nullptr);
        CHECK(grey->sky().is_consistent());
        const math::vec3 texel = grey->sky().texel(0, 0, 0, 0);
        CHECK(texel.x == doctest::Approx(FALLBACK_ENVIRONMENT_RADIANCE).epsilon(0.01));
        CHECK(*grey == environment_asset::uniform(math::vec3(FALLBACK_ENVIRONMENT_RADIANCE)));
        CHECK(texel.x == doctest::Approx(texel.y));
        CHECK(texel.x == doctest::Approx(texel.z));
        CHECK(ENVIRONMENT_ASSET_TYPE_NAME == "conjure.renderer.environment");
    }
}
