#pragma once

#include "conjure/platform/window.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"

namespace conjure::platform::glfw {

    /// <summary>
    /// A game can leave its cursor in NORMAL mode while the editor hides it by shape.
    /// </summary>
    [[nodiscard]] constexpr cursor_mode effective_cursor_mode(cursor_mode mode, cursor_shape shape) noexcept {
        return mode == cursor_mode::NORMAL && shape == cursor_shape::NONE ? cursor_mode::HIDDEN : mode;
    }

    /// <summary>
    /// GLFW stores the requested mode before the platform can refuse it. Reapply the previous mode
    /// on failure so the next cursor image uses it and a repeated request cannot appear to succeed.
    /// </summary>
    template <typename Apply>
    [[nodiscard]] core::result<void> change_cursor_mode(
      cursor_mode &current,
      cursor_mode requested,
      cursor_shape shape,
      const Apply &apply
    ) {
        core::result<void> changed = apply(effective_cursor_mode(requested, shape));
        if (changed.has_value()) {
            current = requested;
            return changed;
        }
        // The first error is already owned by changed. Applying a mode clears GLFW's error record.
        const core::result<void> restored = apply(effective_cursor_mode(current, shape));
        if (!restored.has_value()) {
            return core::make_error(
              core::error_code::BACKEND_FAILURE,
              "Cursor mode change failed ({}), and restoring the previous mode failed ({})",
              changed.get_error().message(),
              restored.get_error().message()
            );
        }
        return changed;
    }
}
