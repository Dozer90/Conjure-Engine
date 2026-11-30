#include "conjure/testing/doctest.h"

#include "hlsl_shim.h"

#include "renderer/display_encoding.h"
#include "renderer/import/mip_generator.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>

// How the renderer writes display-referred colour (engine/src/renderer/display_encoding.h; code sweep F374 and
// F400 option B): which targets need the shader to encode sRGB, which textures sample as linear values and so
// have an ImGui draw encode them, how a back-buffer clear colour is converted, and the sRGB transfer functions
// of engine/shaders/shared/colour.hlsli, compiled natively through the HLSL shim and compared with the CPU
// reference the texture importer uses.

#ifndef CONJURE_TEST_COLOUR_HLSLI
    #error "CONJURE_TEST_COLOUR_HLSLI must name engine/shaders/shared/colour.hlsli"
#endif

// The shader is written with unsuffixed literals, which are doubles in C++: the narrowing to float is the
// point of the shim, so the conversion warnings are silenced for the include only.
#if defined(_MSC_VER)
    #pragma warning(push)
    #pragma warning(disable : 4244 4305)
#elif defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wconversion"
    #pragma clang diagnostic ignored "-Wdouble-promotion"
    #pragma clang diagnostic ignored "-Wimplicit-float-conversion"
    #pragma clang diagnostic ignored "-Wmissing-prototypes"
#elif defined(__GNUC__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wconversion"
    #pragma GCC diagnostic ignored "-Wdouble-promotion"
    #pragma GCC diagnostic ignored "-Wfloat-conversion"
#endif

// A namespace of its own, so these functions can never collide with another shader file the tests compile.
namespace conjure::testing::hlsl::colour_shader {
#include CONJURE_TEST_COLOUR_HLSLI
}

#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__)
    #pragma GCC diagnostic pop
#endif

using namespace conjure;

namespace {

    using shader_float3 = testing::hlsl::float3;

    /// <summary>
    /// Every format of the enumeration, UNKNOWN included.
    /// </summary>
    [[nodiscard]] std::array<rhi::texture_format, static_cast<usize>(rhi::texture_format::COUNT)> all_formats() {
        std::array<rhi::texture_format, static_cast<usize>(rhi::texture_format::COUNT)> formats = {};
        for (usize index = 0; index < formats.size(); ++index) {
            formats[index] = static_cast<rhi::texture_format>(index);
        }
        return formats;
    }
}

TEST_SUITE("renderer/display_encoding") {

    TEST_CASE("display_encoding - only an RGBA8_UNORM target needs the shader to encode sRGB") {
        for (const rhi::texture_format format : all_formats()) {
            CAPTURE(rhi::to_string(format));
            CHECK(renderer::shader_encodes_srgb(format) == (format == rhi::texture_format::RGBA8_UNORM));
        }
        // The formats a swapchain or a render target may use, spelled out.
        CHECK(renderer::shader_encodes_srgb(rhi::texture_format::RGBA8_UNORM));
        CHECK_FALSE(renderer::shader_encodes_srgb(rhi::texture_format::RGBA8_SRGB));
        CHECK_FALSE(renderer::shader_encodes_srgb(rhi::texture_format::BGRA8_SRGB));
        CHECK_FALSE(renderer::shader_encodes_srgb(rhi::texture_format::RGBA16_FLOAT));
        CHECK_FALSE(renderer::shader_encodes_srgb(rhi::texture_format::R11G11B10_FLOAT));
    }

    TEST_CASE("display_encoding - an ImGui draw encodes only a linear texture on a display-value target") {
        CHECK(renderer::imgui_encodes_texture(rhi::texture_format::RGBA8_UNORM, true));
        CHECK_FALSE(renderer::imgui_encodes_texture(rhi::texture_format::RGBA8_UNORM, false));
        for (const rhi::texture_format format : all_formats()) {
            if (format == rhi::texture_format::RGBA8_UNORM) {
                continue;
            }
            CAPTURE(rhi::to_string(format));
            CHECK_FALSE(renderer::imgui_encodes_texture(format, true));
            CHECK_FALSE(renderer::imgui_encodes_texture(format, false));
        }
    }

    TEST_CASE("display_encoding - sRGB and float textures sample as linear values, UNORM and depth ones do not") {
        // The sampler decodes an *_SRGB texture and a float texture stores linear values (a float render target, an
        // HDR texture asset): both reach ImGui linear and need the encode on a display-value target.
        constexpr std::array<nvrhi::Format, 6> linearTextures = {
          nvrhi::Format::SRGBA8_UNORM,
          nvrhi::Format::SBGRA8_UNORM,
          nvrhi::Format::BC7_UNORM_SRGB,
          nvrhi::Format::RGBA16_FLOAT,
          nvrhi::Format::R11G11B10_FLOAT,
          nvrhi::Format::RGBA32_FLOAT,
        };
        for (const nvrhi::Format format : linearTextures) {
            CAPTURE(nvrhi::getFormatInfo(format).name);
            const bool linear = renderer::texture_samples_linear(format);
            CHECK(linear);
            CHECK(renderer::imgui_encodes_texture(rhi::texture_format::RGBA8_UNORM, linear));
            CHECK_FALSE(renderer::imgui_encodes_texture(rhi::texture_format::RGBA8_SRGB, linear));
        }
        // The font atlas and an RGBA8_UNORM render target hold display values; depth is not colour.
        constexpr std::array<nvrhi::Format, 5> displayTextures = {
          nvrhi::Format::RGBA8_UNORM,
          nvrhi::Format::BGRA8_UNORM,
          nvrhi::Format::R8_UNORM,
          nvrhi::Format::RGBA16_SNORM,
          nvrhi::Format::D32,
        };
        for (const nvrhi::Format format : displayTextures) {
            CAPTURE(nvrhi::getFormatInfo(format).name);
            const bool linear = renderer::texture_samples_linear(format);
            CHECK_FALSE(linear);
            CHECK_FALSE(renderer::imgui_encodes_texture(rhi::texture_format::RGBA8_UNORM, linear));
        }
    }

    TEST_CASE("display_encoding - a clear colour is kept for RGBA8_UNORM and linearised for every other target") {
        const math::vec4 display = math::vec4(0.5f, 0.0f, 1.0f, 0.25f);
        const math::vec4 unorm = renderer::display_clear_value(display, rhi::texture_format::RGBA8_UNORM);
        CHECK(unorm.x == doctest::Approx(0.5f));
        CHECK(unorm.y == doctest::Approx(0.0f));
        CHECK(unorm.z == doctest::Approx(1.0f));
        CHECK(unorm.w == doctest::Approx(0.25f));

        constexpr std::array<rhi::texture_format, 4> linearTargets = {
          rhi::texture_format::RGBA8_SRGB,
          rhi::texture_format::BGRA8_SRGB,
          rhi::texture_format::RGBA16_FLOAT,
          rhi::texture_format::R11G11B10_FLOAT,
        };
        for (const rhi::texture_format format : linearTargets) {
            CAPTURE(rhi::to_string(format));
            const math::vec4 value = renderer::display_clear_value(display, format);
            // sRGB 0.5 is 21.4 % linear light; 0 and 1 are fixed points; alpha is coverage, never encoded.
            CHECK(value.x == doctest::Approx(0.214041f).epsilon(1.0e-4));
            CHECK(value.y == doctest::Approx(0.0f));
            CHECK(value.z == doctest::Approx(1.0f));
            CHECK(value.w == doctest::Approx(0.25f));
        }

        // The low end of the curve is the linear segment: sRGB 0.04 is 0.04 / 12.92.
        const math::vec4 dark = renderer::display_clear_value(math::vec4(0.04f), rhi::texture_format::RGBA8_SRGB);
        CHECK(dark.x == doctest::Approx(0.04f / 12.92f));
        CHECK(dark.w == doctest::Approx(0.04f));
    }

    TEST_CASE("display_encoding - clear channels outside 0 to 1 are clamped and a NaN channel reads 0") {
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const math::vec4 wild = math::vec4(-2.0f, 7.0f, nan, nan);
        for (const rhi::texture_format format : {rhi::texture_format::RGBA8_UNORM, rhi::texture_format::RGBA8_SRGB}) {
            CAPTURE(rhi::to_string(format));
            const math::vec4 value = renderer::display_clear_value(wild, format);
            CHECK(value.x == doctest::Approx(0.0f));
            CHECK(value.y == doctest::Approx(1.0f));
            CHECK(value.z == doctest::Approx(0.0f));
            CHECK(value.w == doctest::Approx(0.0f));
            CHECK_FALSE(std::isnan(value.z));
        }
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const math::vec4 infinite = renderer::display_clear_value(
          math::vec4(infinity, -infinity, 0.5f, infinity),
          rhi::texture_format::RGBA16_FLOAT
        );
        CHECK(infinite.x == doctest::Approx(1.0f));
        CHECK(infinite.y == doctest::Approx(0.0f));
        CHECK(infinite.w == doctest::Approx(1.0f));
    }

    TEST_CASE("display_encoding - the shader's sRGB transfer functions match the CPU reference") {
        // Every 8-bit code value: the encoding a UNORM swapchain stores and the decoding an sRGB view does.
        for (u32 code = 0; code <= 255; ++code) {
            CAPTURE(code);
            const f32 encoded = static_cast<f32>(code) / 255.0f;
            const f32 linear = renderer::detail::srgb_to_linear(encoded);
            const shader_float3 decoded = testing::hlsl::colour_shader::srgb_to_linear(
              shader_float3(encoded, encoded, encoded)
            );
            CHECK(decoded.x == doctest::Approx(linear).epsilon(1.0e-5));
            CHECK(decoded.y == doctest::Approx(linear).epsilon(1.0e-5));
            CHECK(decoded.z == doctest::Approx(linear).epsilon(1.0e-5));

            const shader_float3 reencoded = testing::hlsl::colour_shader::linear_to_srgb(
              shader_float3(linear, linear, linear)
            );
            CHECK(reencoded.x == doctest::Approx(renderer::detail::linear_to_srgb(linear)).epsilon(1.0e-5));
            // The round trip lands on the same 8-bit code, which is what makes the blit and the ImGui
            // re-encode lossless for an RGBA8_SRGB source.
            CHECK(static_cast<u32>(std::lround(reencoded.x * 255.0f)) == code);
        }
    }

    TEST_CASE("display_encoding - the shader's sRGB functions are per channel and keep the curve's ends") {
        const shader_float3 mixed = testing::hlsl::colour_shader::linear_to_srgb(shader_float3(0.0f, 0.001f, 1.0f));
        CHECK(mixed.x == doctest::Approx(0.0f));
        CHECK(mixed.y == doctest::Approx(0.001f * 12.92f));      // the linear segment
        CHECK(mixed.z == doctest::Approx(1.0f));
        const shader_float3 decoded = testing::hlsl::colour_shader::srgb_to_linear(shader_float3(0.0f, 0.02f, 1.0f));
        CHECK(decoded.x == doctest::Approx(0.0f));
        CHECK(decoded.y == doctest::Approx(0.02f / 12.92f));
        CHECK(decoded.z == doctest::Approx(1.0f));
        // Negative input (a blended edge below zero) never reaches pow with a negative base.
        const shader_float3 negative = testing::hlsl::colour_shader::linear_to_srgb(shader_float3(-0.5f, -0.5f, -0.5f));
        CHECK_FALSE(std::isnan(negative.x));
        CHECK(negative.x <= 0.0f);
    }
}
