#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>

// Graphics backends of the rhi module (docs/design/02_renderer.md 4.1).
//
// NULL_DEVICE is always compiled: it is a complete nvrhi::IDevice that stores descriptors, hands
// out valid handles and records what command lists do (null_device_stats.h), so every renderer
// test runs without a GPU. D3D12 and VULKAN exist when CONJURE_RHI_D3D12 / CONJURE_RHI_VULKAN are
// enabled; asking for a backend that is not compiled fails with core::error_code::UNSUPPORTED.

namespace conjure::rhi {

    enum class graphics_backend : u8 {
        NULL_DEVICE = 0,
        D3D12,
        VULKAN,
        COUNT
    };

    /// <summary>
    /// Every MSAA sample count the engine uses, as a mask whose bit value is the sample count: 1x, 2x, 4x and 8x.
    /// </summary>
    inline constexpr u32 MSAA_SAMPLE_COUNTS_ALL = 1u | 2u | 4u | 8u;

    /// <summary>
    /// The highest MSAA sample count the engine uses: the highest bit of MSAA_SAMPLE_COUNTS_ALL. Loops over the
    /// counts run 'count <= MSAA_SAMPLE_COUNT_MAX; count *= 2'.
    /// </summary>
    inline constexpr u32 MSAA_SAMPLE_COUNT_MAX = 8;

    // The counts are every power of two up to the maximum, so the loop above visits exactly the bits of the mask.
    static_assert(MSAA_SAMPLE_COUNTS_ALL == 2u * MSAA_SAMPLE_COUNT_MAX - 1u);

    /// <summary>
    /// True when 'mask' is a valid device_capabilities::msaaSampleCounts: it holds bit 1 (1x is always possible)
    /// and no bit outside MSAA_SAMPLE_COUNTS_ALL.
    /// </summary>
    [[nodiscard]] constexpr bool is_valid_msaa_sample_counts(u32 mask) noexcept {
        return (mask & 1u) != 0 && (mask & ~MSAA_SAMPLE_COUNTS_ALL) == 0;
    }

    /// <summary>
    /// What the created device can do; filled by device::create from the adapter.
    /// </summary>
    struct device_capabilities {
        graphics_backend backend = graphics_backend::NULL_DEVICE;
        std::string adapterName = {};
        u32 maxTextureDimension2d = 16384;
        u64 dedicatedVideoMemoryBytes = 0;
        bool computeQueue = false;
        bool timerQueries = false;
        bool softwareAdapter = false;       // WARP, lavapipe or the null device
        // The MSAA sample counts the device supports, as a mask whose bit value is the count (4 = 4x); bit 1 is
        // always set and no bit outside MSAA_SAMPLE_COUNTS_ALL ever is. D3D12 sets a count when RGBA16_FLOAT
        // and RG16_SNORM support multisampled render target and multisample load, R32_FLOAT (the shader view of
        // depth) supports multisample load, and RGBA16_FLOAT, RG16_SNORM and D32_FLOAT each report at least one
        // quality level at that count. Vulkan sets the counts common to the framebuffer colour and depth limits
        // and the sampled colour and depth image limits. The null device reports device_desc::nullMsaaSampleCounts.
        u32 msaaSampleCounts = 1;
    };

    /// <summary>
    /// The lower-case name of a backend: "null", "d3d12" or "vulkan"; "" for an out-of-range value.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(graphics_backend backend) noexcept;

    /// <summary>
    /// Parses a backend name case-insensitively, ignoring surrounding whitespace ("null", "d3d12",
    /// "vulkan"). Fails with core::error_code::INVALID_ARGUMENT for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<graphics_backend> parse_graphics_backend(std::string_view name) noexcept;

    /// <summary>
    /// True when the backend was compiled into this build. NULL_DEVICE is always true.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_backend_compiled(graphics_backend backend) noexcept;

    /// <summary>
    /// The backend the engine tries first: D3D12 when compiled, otherwise VULKAN when compiled,
    /// otherwise NULL_DEVICE.
    /// </summary>
    [[nodiscard]] CONJURE_API graphics_backend default_graphics_backend() noexcept;
}
