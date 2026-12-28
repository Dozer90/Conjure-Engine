#pragma once

#include "conjure/core/types.h"

// The size clamp that layout_solver.cpp's arrange_axis and the layout pass's measuring share
// (docs/design/19_ui_system.md 11.1).
//
//   const f32 size = clamp_axis_size(content, rule.sizeMin, rule.sizeMax, scale);

namespace conjure::ui::detail {

    /// <summary>
    /// A size in pixels clamped to [sizeMin, sizeMax], which are reference units, and never below 0. The largest f32 is
    /// no maximum; a maximum below the minimum gives the minimum.
    /// </summary>
    [[nodiscard]] f32 clamp_axis_size(f32 size, f32 sizeMin, f32 sizeMax, f32 scale) noexcept;
}
