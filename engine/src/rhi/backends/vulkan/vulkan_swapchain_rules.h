#pragma once

#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/texture_format.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <span>

// The swapchain rules of the Vulkan backend that need no Vulkan header: which format a surface's offer gives a
// requested format (code sweep F013).
// Private to the rhi module and header-only, like vulkan_device_rules.h, so tests/rhi/test_swapchain.cpp covers the
// rules on every platform although the Vulkan backend is not compiled everywhere; swapchain_vulkan.cpp feeds them
// what the driver reports.

namespace conjure::rhi::vulkan_backend {

    /// <summary>
    /// The format a Vulkan swapchain is created with.
    /// </summary>
    struct surface_format_choice {
        texture_format format = texture_format::UNKNOWN;
        bool substituted = false;   // 'format' is the same-class partner of the request; the caller logs a WARN
    };

    /// <summary>
    /// The same-class partner of a presentable format: the other channel order with the same encoding,
    /// RGBA8_SRGB and BGRA8_SRGB, RGBA8_UNORM and BGRA8_UNORM. A partner holds the same values in another byte
    /// order, so shaders, clears and the sRGB encoding treat both alike; only a CPU read of the raw bytes sees red
    /// and blue swapped. UNKNOWN for every other format.
    /// </summary>
    [[nodiscard]] constexpr texture_format same_class_swapchain_format(texture_format format) noexcept {
        switch (format) {
            case texture_format::RGBA8_SRGB: {
                return texture_format::BGRA8_SRGB;
            }
            case texture_format::BGRA8_SRGB: {
                return texture_format::RGBA8_SRGB;
            }
            case texture_format::RGBA8_UNORM: {
                return texture_format::BGRA8_UNORM;
            }
            case texture_format::BGRA8_UNORM: {
                return texture_format::RGBA8_UNORM;
            }
            default: {
                return texture_format::UNKNOWN;
            }
        }
    }

    /// <summary>
    /// Whether choose_surface_format may stand a same-class partner in for the requested format.
    /// </summary>
    enum class format_substitution : u8 {
        ALLOWED = 0,   // the first creation (initialise): the request may become its partner
        FORBIDDEN      // a resize: the renderer built its pipelines for the format as created, which must not change
    };

    /// <summary>
    /// Chooses the swapchain format for 'wanted' from 'offered', the engine formats the surface offers in the sRGB
    /// non-linear colour space (management decision D4 for code sweep F013): 'wanted' itself when offered, else,
    /// when 'substitution' is ALLOWED, its same-class partner (same_class_swapchain_format) with 'substituted' set.
    /// Fails with rhi_error::INVALID_DESC for RGBA16_FLOAT, which needs the extended sRGB linear colour space of
    /// VK_EXT_swapchain_colorspace that the backend does not enable, and with rhi_error::SWAPCHAIN_CREATION_FAILED
    /// when the surface offers neither format, or does not offer 'wanted' and 'substitution' is FORBIDDEN.
    /// </summary>
    [[nodiscard]] inline core::result<surface_format_choice> choose_surface_format(
      texture_format wanted,
      std::span<const texture_format> offered,
      format_substitution substitution
    ) {
        if (wanted == texture_format::RGBA16_FLOAT) {
            return core::make_error(
              rhi_error::INVALID_DESC,
              "the Vulkan backend cannot present RGBA16_FLOAT: a float swapchain needs the extended sRGB linear "
              "colour space, which it does not enable; request RGBA8_SRGB or RGBA8_UNORM"
            );
        }
        const auto isOffered = [offered](texture_format format) {
            if (format == texture_format::UNKNOWN) {
                return false;
            }
            return std::find(offered.begin(), offered.end(), format) != offered.end();
        };
        if (isOffered(wanted)) {
            return surface_format_choice{.format = wanted, .substituted = false};
        }
        if (substitution == format_substitution::FORBIDDEN) {
            return core::make_error(
              rhi_error::SWAPCHAIN_CREATION_FAILED,
              "the surface no longer offers {} with the sRGB non-linear colour space, the format the swapchain was "
              "created with; a resize never changes the format, so create the swapchain again",
              to_string(wanted)
            );
        }
        const texture_format partner = same_class_swapchain_format(wanted);
        if (isOffered(partner)) {
            return surface_format_choice{.format = partner, .substituted = true};
        }
        if (partner == texture_format::UNKNOWN) {
            return core::make_error(
              rhi_error::SWAPCHAIN_CREATION_FAILED,
              "the surface does not offer {} with the sRGB non-linear colour space",
              to_string(wanted)
            );
        }
        return core::make_error(
          rhi_error::SWAPCHAIN_CREATION_FAILED,
          "the surface offers neither {} nor {} with the sRGB non-linear colour space",
          to_string(wanted),
          to_string(partner)
        );
    }
}
