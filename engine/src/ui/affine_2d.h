#pragma once

#include "ui/model/program.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>

// The render transform (docs/design/19_ui_system.md 11.1, 13.1, 14.2) as arithmetic: where paint moves an element from
// its laid-out rectangle, and the way back that a pointer takes. Layout never reads it.
//
//   const affine_2d own = element_transform(node.transform, node.pivot, element.rect, scale);
//   const affine_2d composed = parent.after(own);                // the element's own first, then its ancestors'
//   const math::rect drawn = composed.bounds(element.rect);
//   const std::optional<affine_2d> back = composed.inverse();    // none: the element is flat and cannot be seen
//   if (back && element.rect.contains(back->apply(pointer))) { ... }

namespace conjure::ui::detail {

    /// <summary>
    /// A two-dimensional affine map: what a step along x and along y becomes, and where the point (0, 0) goes. The
    /// default changes nothing, to the last bit.
    /// </summary>
    struct affine_2d {
        math::vec2 stepX = {1.0f, 0.0f};
        math::vec2 stepY = {0.0f, 1.0f};
        math::vec2 origin = {0.0f, 0.0f};

        [[nodiscard]] math::vec2 apply(math::vec2 point) const noexcept {
            return stepX * point.x + stepY * point.y + origin;
        }

        /// <summary>
        /// The axis-aligned bounds of the mapped rectangle; no area for a rectangle without one.
        /// </summary>
        [[nodiscard]] math::rect bounds(const math::rect &rect) const noexcept;

        /// <summary>
        /// The map that applies 'first', then this one.
        /// </summary>
        [[nodiscard]] affine_2d after(const affine_2d &first) const noexcept;

        /// <summary>
        /// The way back; none for a map that leaves no area (a scale of 0) or whose numbers overflow.
        /// </summary>
        [[nodiscard]] std::optional<affine_2d> inverse() const noexcept;

        /// <summary>
        /// True when upright rectangles stay upright: any scale, any quarter turn.
        /// </summary>
        [[nodiscard]] bool keeps_rectangles() const noexcept;

        /// <summary>
        /// True for a translation with a whole scale on each axis: once its origin is a whole pixel, whole pixels land
        /// on whole pixels (11.1's snapping rule).
        /// </summary>
        [[nodiscard]] bool keeps_pixels() const noexcept;

        /// <summary>
        /// How many times larger lengths come out: the square root of what an area grows by, where one direction is
        /// stretched more than another.
        /// </summary>
        [[nodiscard]] f32 magnification() const noexcept;

        /// <summary>
        /// This map with its steps on whole numbers where all of them are a rounding error away: a turn and its
        /// opposite composed are a plain move again. The origin stays.
        /// </summary>
        [[nodiscard]] affine_2d with_whole_steps() const noexcept;

        [[nodiscard]] bool operator==(const affine_2d &) const = default;
    };

    /// <summary>
    /// An element's own render transform as a map of surface pixels: scale, skew, rotation and translation about its
    /// pivot in 'rect', its laid-out rectangle, at the context's 'scale'. Quarter turns are exact.
    /// </summary>
    [[nodiscard]] affine_2d element_transform(
      const render_transform &transform,
      const std::array<f32, 2> &pivot,
      const math::rect &rect,
      f32 scale
    ) noexcept;
}
