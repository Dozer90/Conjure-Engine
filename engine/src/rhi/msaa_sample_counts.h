#pragma once

#include "conjure/rhi/backend.h"

#include "conjure/core/types.h"

// The arithmetic that turns per-use sample-count masks into device_capabilities::msaaSampleCounts. Private to the
// rhi module: the Vulkan backend calls it with its VkPhysicalDeviceLimits, and the rhi tests cover it on every
// platform because the Vulkan backend is not compiled everywhere.

namespace conjure::rhi {

    /// <summary>
    /// The device_capabilities::msaaSampleCounts of a device that reports, per use, the sample counts it supports
    /// as masks whose bit value is the count (Vulkan's VkPhysicalDeviceLimits): the counts all four uses share,
    /// limited to MSAA_SAMPLE_COUNTS_ALL, with 1x always set. The result satisfies is_valid_msaa_sample_counts.
    /// </summary>
    [[nodiscard]] constexpr u32 common_msaa_sample_counts(
      u32 colourTargetCounts,
      u32 depthTargetCounts,
      u32 sampledColourCounts,
      u32 sampledDepthCounts
    ) noexcept {
        const u32 common = colourTargetCounts & depthTargetCounts & sampledColourCounts & sampledDepthCounts;
        return (common & MSAA_SAMPLE_COUNTS_ALL) | 1u;
    }
}
