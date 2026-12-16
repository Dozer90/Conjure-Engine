#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <limits>

// One axis of an anchored element's placement (docs/design/19_ui_system.md 11.1): layout solves each axis on its own,
// so the arithmetic is a pure function of the axis's rule, the parent's content span, the pivot, the context's scale
// and the element's measured content. Lengths in a rule are reference units; spans are surface pixels.
//
//   ui::axis_rule bar = {.mode = ui::axis_mode::STRETCH, .insetStart = 24.0f, .insetEnd = 24.0f};
//   const ui::axis_span placed = ui::arrange_axis(bar, {.start = 0.0f, .size = 1280.0f}, 0.5f, 2.0f / 3.0f, 0.0f);
//   // placed.start == 16, placed.size == 1248

namespace conjure::ui {

    /// <summary>
    /// How an axis is anchored (11.1): at a point of the parent, or stretched between two fractions of it.
    /// </summary>
    enum class axis_mode : u8 {
        POINT,
        STRETCH
    };

    /// <summary>
    /// How a POINT axis is sized: by its measured content (FIT) or by a value (FIXED).
    /// </summary>
    enum class axis_size : u8 {
        FIT,
        FIXED
    };

    /// <summary>
    /// One axis of a placement (11.1). POINT: the pivot sits at 'anchor' (a fraction of the parent) plus 'position';
    /// the size is 'sizeValue' (FIXED) or the measured content (FIT). STRETCH: the element spans 'anchor' to
    /// 'anchorEnd' of the parent less the insets (inward positive). Either way the size is clamped to [sizeMin,
    /// sizeMax] about the pivot; a STRETCH axis whose ends meet has no size and draws nothing.
    /// </summary>
    struct axis_rule {
        axis_mode mode = axis_mode::STRETCH;
        axis_size size = axis_size::FIT;                    // POINT only
        f32 anchor = 0.0f;                                  // POINT: the anchor; STRETCH: the start
        f32 anchorEnd = 1.0f;                               // STRETCH: the end, clamped to the start and 1
        f32 position = 0.0f;                                // POINT only
        f32 insetStart = 0.0f;                              // STRETCH only
        f32 insetEnd = 0.0f;                                // STRETCH only
        f32 sizeValue = 0.0f;                               // POINT FIXED only
        f32 sizeMin = 0.0f;
        f32 sizeMax = std::numeric_limits<f32>::max();
    };

    /// <summary>
    /// A span of one axis in surface pixels: its start and its size.
    /// </summary>
    struct axis_span {
        f32 start = 0.0f;
        f32 size = 0.0f;

        [[nodiscard]] bool operator==(const axis_span &) const noexcept = default;
    };

    /// <summary>
    /// Places one axis of an element in its parent's content span (19 11.1). 'pivot' is the fraction of the element
    /// the anchor point places and the origin of a size clamp; 'scale' is surface pixels per reference unit (11.3);
    /// 'contentSize' is the element's measured content in pixels, read only by a FIT POINT axis. A size is never
    /// negative; insets wider than the parent give 0 before the clamp.
    /// </summary>
    [[nodiscard]] CONJURE_API axis_span arrange_axis(
      const axis_rule &rule,
      axis_span parent,
      f32 pivot,
      f32 scale,
      f32 contentSize
    ) noexcept;
}
