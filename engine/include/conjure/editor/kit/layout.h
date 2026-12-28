#pragma once

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <cmath>
#include <string_view>

// The kit's pure layout core (docs/design/04b_editor_widget_kit.md 3.16.1, graft 3): the rectangle every kit
// signature uses, and a row of slots arranged along one axis with no ImGui, so rows, strips and table columns are
// measured and placed the same way in tests and in the editor. A slot is FIXED (its size), FILL (a share of what
// the fixed slots and gaps leave, by weight) or FIT (its measured content, which a FILL never takes from). Gaps go
// between slots, padding before the first and after the last. ui::arrange_axis (conjure/ui/layout_axis.h) places the
// slots, as it places the rows of a game's UI.
//
//   row_layout row(6.0f, 10.0f, 10.0f);     // gap 6, padding 10 at both ends
//   row.fixed(6.0f);                        // a fixed slot
//   row.fixed(78.0f);                       // another
//   row.fill();                             // the rest
//   row.fixed(20.0f);                       // a trailing fixed slot
//   const row_arrangement placed = row.arrange(0.0f, 340.0f);   // 6 | 78 | 198 | 20
//
// A row holds at most MAX_ROW_SLOTS slots in place (no allocation), so a steady frame lays out without touching the
// heap.

namespace conjure::editor::kit {

    /// <summary>
    /// An axis-aligned rectangle in screen pixels, from its top-left corner 'min' to its bottom-right corner 'max'
    /// (max excluded, as ImGui's rectangles are).
    /// </summary>
    struct rect {
        math::vec2 min = math::vec2(0.0f, 0.0f);
        math::vec2 max = math::vec2(0.0f, 0.0f);

        /// <summary>
        /// The extent along x: max.x - min.x (negative for an inverted rectangle).
        /// </summary>
        [[nodiscard]] f32 width() const noexcept {
            return max.x - min.x;
        }

        /// <summary>
        /// The extent along y: max.y - min.y (negative for an inverted rectangle).
        /// </summary>
        [[nodiscard]] f32 height() const noexcept {
            return max.y - min.y;
        }

        /// <summary>
        /// The width and the height.
        /// </summary>
        [[nodiscard]] math::vec2 size() const noexcept {
            return max - min;
        }

        /// <summary>
        /// The point halfway between the corners.
        /// </summary>
        [[nodiscard]] math::vec2 centre() const noexcept {
            return (min + max) * 0.5f;
        }

        /// <summary>
        /// True when the rectangle has no area it can be drawn in: a width or height at or below 0, or an edge that is
        /// not finite (infinite or NaN).
        /// </summary>
        [[nodiscard]] bool empty() const noexcept {
            const bool finite = std::isfinite(min.x) && std::isfinite(min.y) && std::isfinite(max.x) &&
              std::isfinite(max.y);
            return !finite || !(max.x > min.x) || !(max.y > min.y);
        }

        /// <summary>
        /// True when 'point' lies inside: on or after the top-left corner and before the bottom-right one, which is
        /// excluded, so neighbouring rectangles never both contain a point. An empty rectangle contains none.
        /// </summary>
        [[nodiscard]] bool contains(const math::vec2 &point) const noexcept {
            return point.x >= min.x && point.y >= min.y && point.x < max.x && point.y < max.y;
        }

        /// <summary>
        /// The rectangle moved inwards by 'amount' on every side (outwards for a negative amount).
        /// </summary>
        [[nodiscard]] rect inset(f32 amount) const noexcept {
            return rect{min + math::vec2(amount, amount), max - math::vec2(amount, amount)};
        }

        /// <summary>
        /// The rectangle moved inwards by 'horizontal' on the left and right and 'vertical' at the top and bottom.
        /// </summary>
        [[nodiscard]] rect inset(f32 horizontal, f32 vertical) const noexcept {
            return rect{min + math::vec2(horizontal, vertical), max - math::vec2(horizontal, vertical)};
        }

        /// <summary>
        /// A rectangle at 'position' of 'extent'.
        /// </summary>
        [[nodiscard]] static rect at(const math::vec2 &position, const math::vec2 &extent) noexcept {
            return rect{position, position + extent};
        }

        [[nodiscard]] bool operator==(const rect &) const = default;
    };

    /// <summary>
    /// The rectangle with every edge rounded to the nearest whole pixel: where the kit draws a shape, so a 1 px line
    /// never straddles two pixels.
    /// </summary>
    [[nodiscard]] CONJURE_API rect snap(const rect &area) noexcept;

    /// <summary>
    /// The most slots one row_layout holds.
    /// </summary>
    inline constexpr usize MAX_ROW_SLOTS = 32;

    /// <summary>
    /// How a slot takes its size.
    /// </summary>
    enum class slot_kind : u8 {
        FIXED = 0,      // exactly 'size'
        FIT,            // its measured content, 'size'; like FIXED, but named so a reader sees it was measured
        FILL            // a share of the free space by 'weight', at least 'size'
    };

    /// <summary>
    /// One slot of a row.
    /// </summary>
    struct slot {
        slot_kind kind = slot_kind::FIXED;
        f32 size = 0.0f;        // FIXED, FIT: the size; FILL: the least size
        f32 weight = 1.0f;      // FILL only

        [[nodiscard]] bool operator==(const slot &) const = default;
    };

    /// <summary>
    /// Where one slot landed: its start along the axis and its extent.
    /// </summary>
    struct slot_box {
        f32 start = 0.0f;
        f32 extent = 0.0f;

        /// <summary>
        /// Where the box ends along the axis: start + extent.
        /// </summary>
        [[nodiscard]] f32 end() const noexcept {
            return start + extent;
        }

        [[nodiscard]] bool operator==(const slot_box &) const = default;
    };

    /// <summary>
    /// The result of arranging a row: one box per slot, in the order they were added.
    /// </summary>
    struct row_arrangement {
        std::array<slot_box, MAX_ROW_SLOTS> boxes = {};
        usize count = 0;
        f32 overflow = 0.0f;    // how far the slots' least sizes, gaps and padding exceed the space (0 when they fit)

        /// <summary>
        /// The box of slot 'index'; an empty box at the row's start for an index past the end.
        /// </summary>
        [[nodiscard]] slot_box box(usize index) const noexcept {
            return index < count ? boxes[index] : slot_box{};
        }
    };

    /// <summary>
    /// A row of slots along one axis with a gap between neighbours and padding at both ends.
    /// </summary>
    class CONJURE_API row_layout {
        private:
            std::array<slot, MAX_ROW_SLOTS> mSlots = {};
            usize mCount = 0;
            f32 mGap = 0.0f;
            f32 mPaddingStart = 0.0f;
            f32 mPaddingEnd = 0.0f;

        public:
            /// <summary>
            /// An empty row; negative or non-finite gaps and paddings count as 0.
            /// </summary>
            explicit row_layout(f32 gap = 0.0f, f32 paddingStart = 0.0f, f32 paddingEnd = 0.0f) noexcept;

        public:
            /// <summary>
            /// Appends a slot of exactly 'size' (negative or non-finite: 0). Asserts when the row is full; in a build
            /// without asserts the slot is dropped. Returns the slot's index.
            /// </summary>
            usize fixed(f32 size) noexcept;

            /// <summary>
            /// Appends a slot whose size is its measured content (as fixed()).
            /// </summary>
            usize fit(f32 measuredSize) noexcept;

            /// <summary>
            /// Appends a slot that takes 'weight' shares of the free space (weights at or below 0 count as 1), never
            /// less than 'minimum'.
            /// </summary>
            usize fill(f32 weight = 1.0f, f32 minimum = 0.0f) noexcept;

            /// <summary>
            /// Appends any slot (the forms above call this).
            /// </summary>
            usize add(const slot &value) noexcept;

            /// <summary>
            /// Places the slots in the span from 'origin' over 'extent': the padding, then each slot and a gap between
            /// neighbours. The free space (extent less padding, gaps and every slot's size, FILL slots counted at their
            /// least size) is shared among the FILL slots by weight on top of their least size; when it is negative
            /// every FILL slot keeps its least size and 'overflow' reports the excess. Without FILL slots the free
            /// space stays at the end. Positions are exact (no rounding): callers snap to pixels where they draw.
            /// </summary>
            [[nodiscard]] row_arrangement arrange(f32 origin, f32 extent) const noexcept;

            /// <summary>
            /// The least extent the row needs: padding, gaps and every slot's size (FILL at its least size).
            /// </summary>
            [[nodiscard]] f32 minimum_extent() const noexcept;

            /// <summary>
            /// How many slots the row holds (at most MAX_ROW_SLOTS).
            /// </summary>
            [[nodiscard]] usize size() const noexcept {
                return mCount;
            }

            /// <summary>
            /// True when the row holds no slot.
            /// </summary>
            [[nodiscard]] bool empty() const noexcept {
                return mCount == 0;
            }

            /// <summary>
            /// The slot at 'index', in the order the slots were added. Asserts past the last slot; in a build without
            /// asserts it returns the first slot (a default one in an empty row).
            /// </summary>
            [[nodiscard]] const slot &at(usize index) const noexcept;

            /// <summary>
            /// The gap between neighbouring slots (0 for a negative or non-finite one given).
            /// </summary>
            [[nodiscard]] f32 gap() const noexcept {
                return mGap;
            }

            /// <summary>
            /// Parses a CSS-like track list, the form tables use: lengths in pixels ("150"), fractions ("1fr",
            /// "2.5fr") and "fit:<pixels>" for a measured column, separated by spaces, with the given gap and padding.
            /// Fails with INVALID_ARGUMENT for an empty list, a track that is none of these forms, a negative or
            /// non-finite number or more than MAX_ROW_SLOTS tracks; the message names the offending track and its
            /// position.
            /// </summary>
            [[nodiscard]] static core::result<row_layout> from_template(
              std::string_view tracks,
              f32 gap = 0.0f,
              f32 paddingStart = 0.0f,
              f32 paddingEnd = 0.0f
            );
    };

    /// <summary>
    /// The start that centres an extent of 'size' in a span from 'start' over 'extent', rounded down to a whole pixel
    /// (an odd remainder leaves the extra pixel below or to the right, as the mockup's flex centring renders).
    /// </summary>
    [[nodiscard]] CONJURE_API f32 centre_in(f32 start, f32 extent, f32 size) noexcept;
}
