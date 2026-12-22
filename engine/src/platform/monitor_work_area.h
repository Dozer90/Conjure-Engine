#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"

// How the glfw backend turns the work area the operating system reports into the two fields of monitor_info, kept
// apart from GLFW so that tests/platform/test_monitor_work_area.cpp checks it headless on every OS.

namespace conjure::platform::detail {

    struct monitor_work_area {
        math::ivec2 position = math::ivec2(0);
        math::uvec2 size = math::uvec2(0);
    };

    /// <summary>
    /// The work area from the four values the operating system reports for a monitor. The position is kept as it
    /// is and can be negative: on Windows and macOS the origin of the virtual desktop is the primary monitor's
    /// corner, so a monitor left of or above it lies at negative coordinates (code sweep F279). On X11 and
    /// Wayland the origin is the corner of the whole desktop. A negative width or height becomes 0.
    /// </summary>
    [[nodiscard]] inline monitor_work_area work_area_of(i32 x, i32 y, i32 width, i32 height) noexcept {
        monitor_work_area area = {};
        area.position = math::ivec2(x, y);
        area.size = math::uvec2(width > 0 ? static_cast<u32>(width) : 0u, height > 0 ? static_cast<u32>(height) : 0u);
        return area;
    }
}
