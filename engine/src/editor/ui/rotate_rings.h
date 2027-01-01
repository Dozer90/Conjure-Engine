#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>

// The Rotate tool's rings (docs/design/04_editor.md 3.9): a half ring for each axis, on the side that faces the eye,
// and the outer ring, which turns about the view. They look like ImGuizmo's. Those were found where the pointer's ray
// meets the ring's plane: seen from its edge, a pixel beside the ring is far away on that plane, so the ring answered
// on its line alone and turned in jumps. Here the nearest drawn line wins, and a ring seen from near its edge turns
// with the pointer's way along it. gizmo_controller draws them.

namespace conjure::editor::ui {

    /// <summary>
    /// A ring: of an axis, or the outer one (SCREEN), which turns about the direction of the view.
    /// </summary>
    enum class ring_handle : u8 {
        X = 0,
        Y,
        Z,
        SCREEN
    };

    /// <summary>
    /// Where the rings are and what they are seen through.
    /// </summary>
    struct ring_view {
        math::mat4 view = math::mat4(1.0f);
        math::mat4 projection = math::mat4(1.0f);
        math::vec3 centre = math::vec3(0.0f);       // in the world
        math::mat3 axes = math::mat3(1.0f);         // unit columns, in the world
        math::vec2 rectMin = math::vec2(0.0f);      // the picture, in pixels
        math::vec2 rectSize = math::vec2(1.0f);
    };

    class rotate_rings {
        public:
            static constexpr usize HALF_POINTS = 65;
            static constexpr usize WHOLE_POINTS = 2 * HALF_POINTS - 1;

        private:
            // A point of it at 'angle' is 'front' turned about the axis towards 'side'.
            struct circle {
                math::vec3 axis = math::vec3(0.0f);
                math::vec3 front = math::vec3(0.0f);
                math::vec3 side = math::vec3(0.0f);
            };

            struct nearest_point {
                f32 angle = 0.0f;
                f32 distance = 0.0f;                // in pixels
            };

            ring_view mView = {};
            math::vec3 mCentre = math::vec3(0.0f);  // in the view's space
            math::vec2 mCentrePixel = math::vec2(0.0f);
            f32 mRadius = 0.0f;
            f32 mOuterPixels = 0.0f;
            bool mShown = false;

            // The drag. Its circle is kept in the world, so the view may move under it.
            std::optional<ring_handle> mHeld = std::nullopt;
            circle mHeldCircle = {};
            f32 mGrabAngle = 0.0f;                  // where on the circle it was taken
            math::vec2 mPressPixel = math::vec2(0.0f);
            math::vec2 mAlong = math::vec2(0.0f);   // radians a pixel turns, for a ring seen from near its edge
            std::optional<f32> mPlaneAngle = std::nullopt;  // the pointer on the ring's plane, for every other ring
            f32 mTurned = 0.0f;                     // since the press, before snapping
            f32 mGiven = 0.0f;                      // what turn() has given out of it

        public:
            /// <summary>
            /// Puts the rings where this frame sees them. Call it before everything else in a frame.
            /// </summary>
            void place(const ring_view &view) noexcept;

            /// <summary>
            /// The ring whose drawn line is nearest to the pointer and no further than 'reach' pixels away. Where the
            /// ring of an axis lies on the outer one, it is the outer one.
            /// </summary>
            [[nodiscard]] std::optional<ring_handle> at(const math::vec2 &pointer, f32 reach) const noexcept;

            /// <summary>
            /// Takes hold of a ring where the pointer is.
            /// </summary>
            void take(ring_handle handle, const math::vec2 &pointer) noexcept;

            /// <summary>
            /// How far the held ring turned since the last call, in radians about axis(). With 'snap' above 0, the
            /// whole drag turns in steps of it.
            /// </summary>
            [[nodiscard]] f32 turn(const math::vec2 &pointer, f32 snap) noexcept;

            void release() noexcept {
                mHeld = std::nullopt;
            }

            [[nodiscard]] const std::optional<ring_handle> &held() const noexcept {
                return mHeld;
            }

            /// <summary>
            /// The axis the held ring turns about, in the world.
            /// </summary>
            [[nodiscard]] const math::vec3 &axis() const noexcept {
                return mHeldCircle.axis;
            }

            /// <summary>
            /// What the drag has turned so far, within half a turn either way.
            /// </summary>
            [[nodiscard]] f32 turned() const noexcept;

            // What there is to draw, in pixels.

            /// <summary>
            /// False while the centre is behind the eye.
            /// </summary>
            [[nodiscard]] bool shown() const noexcept {
                return mShown;
            }

            [[nodiscard]] const math::vec2 &centre() const noexcept {
                return mCentrePixel;
            }

            [[nodiscard]] f32 outer_radius() const noexcept {
                return mOuterPixels;
            }

            /// <summary>
            /// The half of an axis's ring that faces the eye.
            /// </summary>
            [[nodiscard]] std::array<math::vec2, HALF_POINTS> half_ring(ring_handle handle) const noexcept;

            /// <summary>
            /// The whole held ring.
            /// </summary>
            [[nodiscard]] std::array<math::vec2, WHOLE_POINTS> held_ring() const noexcept;

            /// <summary>
            /// The part of the circle the drag has turned: the centre, then the way from where the ring was taken.
            /// </summary>
            [[nodiscard]] std::array<math::vec2, HALF_POINTS> turned_part() const noexcept;

        private:
            [[nodiscard]] circle circle_of(ring_handle handle) const noexcept;
            [[nodiscard]] circle held_in_view() const noexcept;
            [[nodiscard]] math::vec3 towards_eye() const noexcept;
            [[nodiscard]] math::vec2 pixel_on(const circle &ring, f32 angle) const noexcept;
            [[nodiscard]] math::vec2 pixel_of(const math::vec3 &point) const noexcept;
            [[nodiscard]] nearest_point nearest_on(ring_handle handle, const math::vec2 &pointer) const noexcept;
            [[nodiscard]] std::optional<f32> angle_on_plane(
              const circle &ring,
              const math::vec2 &pointer
            ) const noexcept;
    };
}
