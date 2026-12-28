#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <limits>
#include <span>

// One axis of an anchored element's placement (docs/design/19_ui_system.md 11.1): layout solves each axis on its own,
// so the arithmetic is a pure function of the axis's rule, the parent's content span, the pivot, the context's scale
// and the element's measured content. Lengths in a rule are reference units; spans are surface pixels.
//
//   ui::axis_rule bar = {.mode = ui::axis_mode::STRETCH, .insetStart = 24.0f, .insetEnd = 24.0f};
//   const ui::axis_span placed = ui::arrange_axis(bar, {.start = 0.0f, .size = 1280.0f}, 0.5f, 2.0f / 3.0f, 0.0f);
//   // placed.start == 16, placed.size == 1248
//
// The other arrange_axis places items one after another along an axis (11.2): a stack's children, a row of an editor
// widget. Its lengths are all in the unit of the span given.
//
//   const std::array<ui::axis_item, 2> items = {{
//     {.size = ui::axis_size::FIXED, .value = 80.0f}, {.size = ui::axis_size::FILL}
//   }};
//   std::array<ui::axis_span, 2> spans = {};
//   ui::arrange_axis(items, {.gap = 10.0f}, {.start = 0.0f, .size = 300.0f}, spans);   // 0 to 80, 90 to 300

namespace conjure::ui {

    /// <summary>
    /// How an axis is anchored (11.1): at a point of the parent, or stretched between two fractions of it.
    /// </summary>
    enum class axis_mode : u8 {
        POINT,
        STRETCH
    };

    /// <summary>
    /// How a POINT axis or an item of a row is sized: by its measured content (FIT), by a value (FIXED), or, in a row,
    /// by a share of the free space (FILL; an anchored axis has none and takes it as FIT).
    /// </summary>
    enum class axis_size : u8 {
        FIT,
        FIXED,
        FILL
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

    /// <summary>
    /// One item of a row of items (11.2). FIXED and FIT take 'value', clamped to [sizeMin, sizeMax]. FILL takes
    /// 'sizeMin' and, on top of it, its share by 'weight' (above 0) of the free space, up to 'sizeMax'. Lengths are 0
    /// or more; a maximum below the minimum counts as the minimum.
    /// </summary>
    struct axis_item {
        axis_size size = axis_size::FIT;
        f32 value = 0.0f;                                   // FIXED: the size; FIT: the measured content
        f32 weight = 1.0f;                                  // FILL only
        f32 sizeMin = 0.0f;
        f32 sizeMax = std::numeric_limits<f32>::max();
    };

    /// <summary>
    /// What stands around the items of a row: a gap between neighbours and padding before the first and after the last.
    /// </summary>
    struct axis_row {
        f32 gap = 0.0f;
        f32 paddingStart = 0.0f;
        f32 paddingEnd = 0.0f;
    };

    /// <summary>
    /// The least size a row needs: its padding, its gaps and every item, a FILL at its minimum. It is what a FIT row
    /// without a FILL takes.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 measure_axis(std::span<const axis_item> items, const axis_row &row) noexcept;

    /// <summary>
    /// Places the items one after another in 'parent' and writes the span of each to 'placed', which holds at least as
    /// many. The free space, what 'parent' has beyond measure_axis, goes to the FILL items by weight; what one of them
    /// cannot take for its maximum goes to the others. Returns the space left over at the end, or, below 0, how far the
    /// items reach past it: every item then has its least size. Nothing is rounded.
    /// </summary>
    CONJURE_API f32 arrange_axis(
      std::span<const axis_item> items,
      const axis_row &row,
      axis_span parent,
      std::span<axis_span> placed
    ) noexcept;
}
