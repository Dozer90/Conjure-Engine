#pragma once

#include "editor/ui/handle_view.h"

#include "conjure/editor/ui/gizmo_controller.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>

// The Scale tool's handles (docs/design/04_editor.md 3.9): a line for each axis, a square for each two of them, and the
// centre, which scales all three. While the axes are locked together there is one line with a square at its end, and
// it scales all three too. They are as large as ImGuizmo's handles of the Move tool and stand on the same sides.
// ImGuizmo has no squares for a scale. gizmo_controller draws them.

namespace conjure::editor::ui {

    class scale_handles {
        public:
            static constexpr f32 LINE_START = 0.1f;     // shares of a line's whole length
            static constexpr f32 SQUARE_START = 0.5f;
            static constexpr f32 SQUARE_END = 0.8f;
            static constexpr f32 LEAST_RATIO = 0.001f;

        private:
            math::vec2 mCentre = math::vec2(0.0f);      // in pixels, as every place here
            std::array<math::vec2, 3> mWays = {};       // from the centre to the end of each line
            math::vec2 mWayOfAll = math::vec2(0.0f);    // and to the end of the locked one
            std::array<bool, 3> mLines = {};            // false for a line seen from its end
            std::array<bool, 3> mSquares = {};          // by the axis across it; false for one seen from its edge
            bool mShown = false;
            bool mLocked = false;

            std::optional<scale_handle> mHeld = std::nullopt;
            math::vec2 mPress = math::vec2(0.0f);
            math::vec2 mPerPixel = math::vec2(0.0f);    // what a pixel of the pointer's way adds to the ratio
            f32 mRatio = 1.0f;
            math::vec3 mGiven = math::vec3(1.0f);       // what stretch() has given

        public:
            /// <summary>
            /// Puts the handles where this frame sees them. Call it before everything else in a frame. A drag keeps
            /// the sides and sizes it began with.
            /// </summary>
            void place(const handle_view &view, bool locked) noexcept;

            /// <summary>
            /// The handle at the pointer: the centre, else the nearest line no further than 'reach' pixels away, else
            /// the square under it.
            /// </summary>
            [[nodiscard]] std::optional<scale_handle> at(const math::vec2 &pointer, f32 reach) const noexcept;

            /// <summary>
            /// Takes hold of a handle where the pointer is.
            /// </summary>
            void take(scale_handle handle, const math::vec2 &pointer) noexcept;

            /// <summary>
            /// The factors to scale each axis by since the last call. The place where a line or a square was taken
            /// stays under the pointer. With 'snap' above 0, the ratio goes in steps of it from 1. While the axes are
            /// locked, every handle scales all three; an axis that no longer belongs goes back to where it began.
            /// </summary>
            [[nodiscard]] math::vec3 stretch(const math::vec2 &pointer, f32 snap) noexcept;

            void release() noexcept {
                mHeld = std::nullopt;
            }

            [[nodiscard]] const std::optional<scale_handle> &held() const noexcept {
                return mHeld;
            }

            /// <summary>
            /// What the drag has scaled each axis by since the handle was taken.
            /// </summary>
            [[nodiscard]] const math::vec3 &stretched() const noexcept {
                return mGiven;
            }

            /// <summary>
            /// How much the held handle has scaled its axes since it was taken.
            /// </summary>
            [[nodiscard]] f32 ratio() const noexcept {
                return mRatio;
            }

            /// <summary>
            /// True while every handle scales all three axes.
            /// </summary>
            [[nodiscard]] bool locked() const noexcept {
                return mLocked;
            }

            // What there is to draw, in pixels.

            /// <summary>
            /// False while the centre is behind the eye.
            /// </summary>
            [[nodiscard]] bool shown() const noexcept {
                return mShown;
            }

            /// <summary>
            /// False for a line seen from its end and a square seen from its edge.
            /// </summary>
            [[nodiscard]] bool shown(scale_handle handle) const noexcept;

            [[nodiscard]] const math::vec2 &centre() const noexcept {
                return mCentre;
            }

            /// <summary>
            /// The way from the centre to the end of a line; for ALL, of the locked one.
            /// </summary>
            [[nodiscard]] const math::vec2 &way(scale_handle line) const noexcept;

            /// <summary>
            /// The corners of a square, scaled by 'ratio'.
            /// </summary>
            [[nodiscard]] std::array<math::vec2, 4> corners(scale_handle square, f32 ratio) const noexcept;
    };

    /// <summary>
    /// The axis of a line, or the one across a square; nullopt for ALL.
    /// </summary>
    [[nodiscard]] std::optional<gizmo_axis> axis_of(scale_handle handle) noexcept;

    [[nodiscard]] bool is_square(scale_handle handle) noexcept;
}
