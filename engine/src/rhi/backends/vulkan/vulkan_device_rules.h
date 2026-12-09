#pragma once

#include "conjure/rhi/rhi_error.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The device-creation rules of the Vulkan backend that need no Vulkan header: which device extensions a device
// enables and which entry points NVRHI records with. Private to the rhi module and header-only, so
// tests/rhi/test_device.cpp covers the rules on every platform although the Vulkan backend is not compiled everywhere;
// device_vulkan.cpp feeds them what the driver reports.

namespace conjure::rhi::vulkan_backend {

    inline constexpr std::string_view SWAPCHAIN_EXTENSION = "VK_KHR_swapchain";
    inline constexpr std::string_view PORTABILITY_SUBSET_EXTENSION = "VK_KHR_portability_subset";
    inline constexpr std::string_view DEBUG_MARKER_EXTENSION = "VK_EXT_debug_marker";

    /// <summary>
    /// The device extensions to enable, in this order, from the names the physical device offers: VK_KHR_swapchain
    /// for a windowed device only (a headless instance has no VK_KHR_surface, and the swapchain extension requires
    /// it), VK_KHR_portability_subset whenever offered (mandatory on MoltenVK), VK_EXT_debug_marker when offered and
    /// the debug layer is on. Fails with rhi_error::DEVICE_CREATION_FAILED when a windowed device lacks
    /// VK_KHR_swapchain.
    /// </summary>
    [[nodiscard]] inline core::result<std::vector<std::string>> select_device_extensions(
      std::span<const std::string_view> available,
      bool windowed,
      bool debugLayer
    ) {
        const auto offered = [available](std::string_view name) {
            return std::find(available.begin(), available.end(), name) != available.end();
        };
        std::vector<std::string> enabled = {};
        if (windowed) {
            if (!offered(SWAPCHAIN_EXTENSION)) {
                return core::make_error(
                  rhi_error::DEVICE_CREATION_FAILED,
                  "the Vulkan device lacks {}",
                  SWAPCHAIN_EXTENSION
                );
            }
            enabled.emplace_back(SWAPCHAIN_EXTENSION);
        }
        if (offered(PORTABILITY_SUBSET_EXTENSION)) {
            enabled.emplace_back(PORTABILITY_SUBSET_EXTENSION);
        }
        if (debugLayer && offered(DEBUG_MARKER_EXTENSION)) {
            enabled.emplace_back(DEBUG_MARKER_EXTENSION);
        }
        return enabled;
    }

    /// <summary>
    /// One device-level entry point by name and whether the dispatcher holds a non-null pointer for it.
    /// </summary>
    struct entry_point_presence {
        std::string_view name = {};
        bool present = false;
    };

    /// <summary>
    /// The name of the first entry point in 'points' that is not present; empty when every one is.
    /// </summary>
    [[nodiscard]] constexpr std::string_view first_missing_entry_point(
      std::span<const entry_point_presence> points
    ) noexcept {
        for (const entry_point_presence &point : points) {
            if (!point.present) {
                return point.name;
            }
        }
        return {};
    }
}
