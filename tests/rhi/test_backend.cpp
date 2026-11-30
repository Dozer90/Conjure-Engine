#include "conjure/testing/doctest.h"

#include "conjure/rhi/backend.h"

#include "rhi/msaa_sample_counts.h"

#include "conjure/core/error.h"

#include <array>
#include <string_view>

using namespace conjure;
using namespace conjure::rhi;

TEST_SUITE("rhi/backend") {

    TEST_CASE("graphics_backend - to_string names every backend in lower case and out-of-range values empty") {
        CHECK(to_string(graphics_backend::NULL_DEVICE) == "null");
        CHECK(to_string(graphics_backend::D3D12) == "d3d12");
        CHECK(to_string(graphics_backend::VULKAN) == "vulkan");
        CHECK(to_string(graphics_backend::COUNT).empty());
        CHECK(to_string(static_cast<graphics_backend>(200)).empty());
    }

    TEST_CASE("graphics_backend - parse_graphics_backend accepts any case and surrounding whitespace") {
        CONJURE_REQUIRE_OK(parse_graphics_backend("null"));
        CHECK(parse_graphics_backend("null").value() == graphics_backend::NULL_DEVICE);
        CHECK(parse_graphics_backend("D3D12").value() == graphics_backend::D3D12);
        CHECK(parse_graphics_backend("  Vulkan\n").value() == graphics_backend::VULKAN);
    }

    TEST_CASE("graphics_backend - parse_graphics_backend rejects unknown names") {
        const std::array<std::string_view, 5> rejected = {"", "d3d11", "metal", "null device", "nul"};
        for (const std::string_view name : rejected) {
            CAPTURE(name);
            const core::result<graphics_backend> parsed = parse_graphics_backend(name);
            CONJURE_CHECK_ERROR(parsed, core::error_code::INVALID_ARGUMENT);
            CHECK(parsed.get_error().message().find("unknown graphics backend") != std::string::npos);
        }
    }

    TEST_CASE("graphics_backend - the round trip through to_string and parse is the identity") {
        const std::array<graphics_backend, 3> backends = {
            graphics_backend::NULL_DEVICE,
            graphics_backend::D3D12,
            graphics_backend::VULKAN,
        };
        for (const graphics_backend backend : backends) {
            CAPTURE(to_string(backend));
            const core::result<graphics_backend> parsed = parse_graphics_backend(to_string(backend));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == backend);
        }
    }

    TEST_CASE("graphics_backend - the null device is always compiled and COUNT never is") {
        CHECK(is_backend_compiled(graphics_backend::NULL_DEVICE));
        CHECK_FALSE(is_backend_compiled(graphics_backend::COUNT));
    }

    TEST_CASE("graphics_backend - default_graphics_backend prefers D3D12, then Vulkan, then null") {
        const graphics_backend chosen = default_graphics_backend();
        CHECK(is_backend_compiled(chosen));
        if (is_backend_compiled(graphics_backend::D3D12)) {
            CHECK(chosen == graphics_backend::D3D12);
        } else if (is_backend_compiled(graphics_backend::VULKAN)) {
            CHECK(chosen == graphics_backend::VULKAN);
        } else {
            CHECK(chosen == graphics_backend::NULL_DEVICE);
        }
    }

    TEST_CASE("device_capabilities - defaults describe an unknown 16k adapter without queues or MSAA") {
        const device_capabilities capabilities = {};
        CHECK(capabilities.backend == graphics_backend::NULL_DEVICE);
        CHECK(capabilities.adapterName.empty());
        CHECK(capabilities.maxTextureDimension2d == 16384);
        CHECK(capabilities.dedicatedVideoMemoryBytes == 0);
        CHECK_FALSE(capabilities.computeQueue);
        CHECK_FALSE(capabilities.timerQueries);
        CHECK_FALSE(capabilities.softwareAdapter);
        CHECK(capabilities.msaaSampleCounts == 1);
        CHECK(is_valid_msaa_sample_counts(capabilities.msaaSampleCounts));
    }

    TEST_CASE("device_capabilities - MSAA_SAMPLE_COUNTS_ALL holds exactly 1x, 2x, 4x and 8x") {
        static_assert(MSAA_SAMPLE_COUNTS_ALL == (1u | 2u | 4u | 8u));
        CHECK(MSAA_SAMPLE_COUNTS_ALL == 15u);
        CHECK(MSAA_SAMPLE_COUNT_MAX == 8u);
        CHECK(is_valid_msaa_sample_counts(MSAA_SAMPLE_COUNTS_ALL));

        // The documented loop over the counts visits exactly the bits of MSAA_SAMPLE_COUNTS_ALL.
        u32 visited = 0;
        for (u32 count = 1; count <= MSAA_SAMPLE_COUNT_MAX; count *= 2) {
            visited |= count;
        }
        CHECK(visited == MSAA_SAMPLE_COUNTS_ALL);
    }

    TEST_CASE("device_capabilities - common_msaa_sample_counts keeps the counts every use shares, limited, with 1x") {
        struct limits_case {
            std::string_view name = {};
            u32 colourTarget = 0;
            u32 depthTarget = 0;
            u32 sampledColour = 0;
            u32 sampledDepth = 0;
            u32 expected = 0;
        };
        const std::array<limits_case, 8> cases = {{
            {"lavapipe reports 1 and 4 for every use", 1u | 4u, 1u | 4u, 1u | 4u, 1u | 4u, 1u | 4u},
            {"a desktop driver reports 1 to 64 for every use", 0x7Fu, 0x7Fu, 0x7Fu, 0x7Fu, MSAA_SAMPLE_COUNTS_ALL},
            {"depth targets without 2 and 8", 0x7Fu, 1u | 4u, 0x7Fu, 0x7Fu, 1u | 4u},
            {"sampled colour without 8", 0x7Fu, 0x7Fu, 1u | 2u | 4u, 0x7Fu, 1u | 2u | 4u},
            {"sampled depth with 1 and 2 only", 0x7Fu, 0x7Fu, 0x7Fu, 1u | 2u, 1u | 2u},
            {"colour targets without 4", 1u | 2u | 8u, 0x7Fu, 0x7Fu, 0x7Fu, 1u | 2u | 8u},
            {"no use reports anything", 0u, 0u, 0u, 0u, 1u},
            {"only counts above 8 in common", 0x70u | 4u, 0x70u, 0x70u | 2u, 0x70u, 1u},
        }};
        for (const limits_case &limits : cases) {
            CAPTURE(limits.name);
            const u32 counts = common_msaa_sample_counts(
              limits.colourTarget,
              limits.depthTarget,
              limits.sampledColour,
              limits.sampledDepth
            );
            CHECK(counts == limits.expected);
            CHECK(is_valid_msaa_sample_counts(counts));
        }
    }

    TEST_CASE("device_capabilities - is_valid_msaa_sample_counts needs 1x and accepts only 1x, 2x, 4x and 8x") {
        static_assert(is_valid_msaa_sample_counts(1u | 4u));
        static_assert(!is_valid_msaa_sample_counts(4u));
        for (u32 mask = 0; mask <= MSAA_SAMPLE_COUNTS_ALL; ++mask) {
            CAPTURE(mask);
            CHECK(is_valid_msaa_sample_counts(mask) == ((mask & 1u) != 0));
        }
        const std::array<u32, 6> unknownCounts = {16u, 32u, 64u, 3u << 4, 0x80000000u, 0xFFFFFFF0u};
        for (const u32 unknown : unknownCounts) {
            CAPTURE(unknown);
            CHECK_FALSE(is_valid_msaa_sample_counts(1u | unknown));
            CHECK_FALSE(is_valid_msaa_sample_counts(MSAA_SAMPLE_COUNTS_ALL | unknown));
        }
        CHECK_FALSE(is_valid_msaa_sample_counts(0xFFFFFFFFu));
    }
}
