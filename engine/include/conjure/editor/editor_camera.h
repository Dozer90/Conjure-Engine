#pragma once

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <optional>

// The editor viewport camera (docs/design/04_editor.md 4.1, 7): lives in core so view.pick, view.set_camera and
// view.focus work headless. An orbit camera (position, target, up) with perspective or orthographic projection;
// the reverse-Z convention of the renderer is used for the projection matrix so gizmos and picking agree with
// what the renderer draws. As in the renderer (docs/design/02_renderer.md R22), Far is a distance from the camera in
// perspective, and an object that reaches across it is drawn whole; an orthographic view measures it straight ahead and
// cuts there.

namespace conjure::editor {

    class CONJURE_API editor_camera {
        public:
            /// <summary>
            /// The orthographic height the 2D view starts at, which view.set_mode 2d sets: the 2D view's zoom of 100 %
            /// (orthographic_zoom). The camera's own orthographic height starts there too.
            /// </summary>
            static constexpr f32 DEFAULT_ORTHOGRAPHIC_HEIGHT = 10.0f;

            /// <summary>
            /// The range an orthographic height is held to, by every way it is set (zoom, frame, view.set_camera): a
            /// zoom of 1000 times at most and a millionth of it at least, so orthographic_zoom() stays a finite number
            /// (a height near 0 made it infinite, which a JSON document cannot hold).
            /// </summary>
            static constexpr f32 MIN_ORTHOGRAPHIC_HEIGHT = 0.01f;
            static constexpr f32 MAX_ORTHOGRAPHIC_HEIGHT = 1.0e7f;

            static constexpr f32 DEFAULT_SPEED = 5.0f;
            static constexpr f32 MIN_SPEED = 0.05f;
            static constexpr f32 MAX_SPEED = 5000.0f;

            /// <summary>
            /// One frame of Scene navigation. Look is in radians (right and up positive), axes are
            /// right, world up and forward. Speed is in metres per second before the temporary boost.
            /// </summary>
            struct flight {
                math::vec2 look = math::vec2(0.0f);
                math::vec3 axes = math::vec3(0.0f);
                f32 seconds = 0.0f;
                f32 speed = DEFAULT_SPEED;
                bool boost = false;
            };

        private:
            math::vec3 mPosition = math::vec3(10.0f, 10.0f, 10.0f);
            math::vec3 mTarget = math::vec3(0.0f);
            f32 mPlaneDepth = 0.0f;       // the last focus or placed target, independent of 3D flight
            math::vec3 mUp = math::vec3(0.0f, 1.0f, 0.0f);
            // Keep the small relative values that rounding a distant eye and target to world coordinates loses.
            math::vec3 mFlightAim = math::vec3(0.0f);
            math::vec3 mFlightRemainder = math::vec3(0.0f);
            f32 mVerticalFovRadians = 1.0471976f;           // 60 degrees
            f32 mOrthographicHeight = DEFAULT_ORTHOGRAPHIC_HEIGHT;
            f32 mNearPlane = 0.1f;
            f32 mFarPlane = 1000.0f;
            f32 mFittedFar = 1000.0f;
            bool mExplicitFar = false;
            bool mOrthographic = false;
            bool mAxisProjection = false;
            std::optional<math::vec3> mOrbitPoint = {};

            struct axis_turn {
                math::quat from = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
                math::mat3 to = math::mat3(1.0f);
                f32 distance = 0.0f;
                f32 elapsed = 0.0f;
                bool orthographic = false;
            };
            std::optional<axis_turn> mTurn = {};

            void resume_perspective(math::vec3 pivot) noexcept;

            void reset_flight() noexcept;
            void update_flight_target() noexcept;

        public:
            editor_camera();
            ~editor_camera();

            editor_camera(const editor_camera &) = default;
            editor_camera &operator=(const editor_camera &) = default;

        public:
            /// <summary>
            /// Places the camera at 'position' looking at 'target' (a target equal to the position keeps
            /// the previous view direction).
            /// </summary>
            void set_look_at(const math::vec3 &position, const math::vec3 &target);

            /// <summary>
            /// Frames a box: the target becomes its centre and the distance fits the box in the vertical field
            /// of view (orthographic: the height covers the box). An invalid box is ignored.
            /// </summary>
            void focus(const math::aabb &bounds);

            /// <summary>
            /// Rotates around the target by yaw and pitch (radians); pitch is clamped short of the poles.
            /// </summary>
            void orbit(f32 yawRadians, f32 pitchRadians);

            /// <summary>Latch the last focus point for a drag if it is in the picture, else the view centre.</summary>
            [[nodiscard]] math::vec3 orbit_pivot(f32 aspect) const noexcept;

            /// <summary>Rotate both eye and direction around a fixed point, keeping it in place on screen.</summary>
            void orbit_around(math::vec3 pivot, f32 yawRadians, f32 pitchRadians);

            /// <summary>Turn to a positive unit axis, or flip the current end-on view to its opposite.</summary>
            void start_axis_turn(const math::vec3 &axis, bool flip, bool smooth, bool orthographic);

            /// <summary>Advance a pending Scene view turn by this frame's elapsed seconds.</summary>
            void advance_axis_turn(f32 seconds);

            /// <summary>Give control back to the user at the pose reached so far.</summary>
            void cancel_axis_turn() noexcept {
                mTurn.reset();
            }

            /// <summary>Release the old scene's focus and any unfinished turn without moving the view.</summary>
            void forget_scene() noexcept {
                cancel_axis_turn();
                mOrbitPoint.reset();
            }

            /// <summary>
            /// Turns in place and moves the eye and target together, taking at most a tenth of a second.
            /// </summary>
            void fly(const flight &motion);

            /// <summary>
            /// Applies a wheel delta, including fractions of a notch, to the unboosted speed.
            /// </summary>
            [[nodiscard]] static f32 wheel_speed(f32 speed, f32 notches) noexcept;

            /// <summary>
            /// Moves position and target by an offset in view space (right, up).
            /// </summary>
            void pan(const math::vec2 &viewOffset);

            /// <summary>
            /// Scales the distance to the target (factor &gt; 1 moves away); orthographic scales the height.
            /// </summary>
            void zoom(f32 factor);

            void set_vertical_fov(f32 radians) noexcept;
            void set_orthographic(bool orthographic) noexcept;

            /// <summary>
            /// Sets the orthographic height, held to MIN_ORTHOGRAPHIC_HEIGHT to MAX_ORTHOGRAPHIC_HEIGHT; a height that
            /// is not a positive finite number is ignored.
            /// </summary>
            void set_orthographic_height(f32 height) noexcept;
            void set_planes(f32 nearPlane, f32 farPlane) noexcept;

            /// <summary>
            /// Fits the working far to a reach without changing the camera's stored planes: a distance from the
            /// camera in perspective, a depth in an orthographic view. A far plane set explicitly always wins.
            /// A zero reach restores the ordinary one.
            /// </summary>
            void fit_far(f64 reach) noexcept;

            [[nodiscard]] const math::vec3 &position() const noexcept {
                return mPosition;
            }

            [[nodiscard]] const math::vec3 &target() const noexcept {
                return mTarget;
            }

            /// <summary>Centre the 2D view at the current X and Y on its remembered editing plane.</summary>
            [[nodiscard]] math::vec3 target_2d() const noexcept {
                return math::vec3(mTarget.x, mTarget.y, mPlaneDepth);
            }

            /// <summary>Whether the Scene view fits its far plane to current content.</summary>
            [[nodiscard]] bool automatic_far() const noexcept {
                return !mExplicitFar;
            }

            [[nodiscard]] math::vec3 forward() const noexcept;

            [[nodiscard]] f32 vertical_fov() const noexcept {
                return mVerticalFovRadians;
            }

            [[nodiscard]] bool is_orthographic() const noexcept {
                return mOrthographic;
            }

            [[nodiscard]] f32 orthographic_height() const noexcept {
                return mOrthographicHeight;
            }

            /// <summary>
            /// How far the orthographic view is zoomed, as a ratio of DEFAULT_ORTHOGRAPHIC_HEIGHT to the orthographic
            /// height: 1 at the height view.set_mode 2d sets (100 %), 2 at half of it (closer in), 0.5 at twice. The
            /// 2D view's cursor chip shows it as a percentage, and view.get_camera reports it in 2D.
            /// </summary>
            [[nodiscard]] f32 orthographic_zoom() const noexcept {
                return DEFAULT_ORTHOGRAPHIC_HEIGHT / mOrthographicHeight;
            }

            [[nodiscard]] f32 near_plane() const noexcept {
                return mNearPlane;
            }

            [[nodiscard]] f32 far_plane() const noexcept {
                return mExplicitFar ? mFarPlane : mFittedFar;
            }

            /// <summary>
            /// View matrix (world to view).
            /// </summary>
            [[nodiscard]] math::mat4 view_matrix() const noexcept;

            /// <summary>
            /// World-from-view matrix (the inverse of view_matrix()).
            /// </summary>
            [[nodiscard]] math::mat4 world_from_view() const noexcept;

            /// <summary>
            /// Reverse-Z projection for a viewport aspect ratio (width / height); a non-positive aspect uses 1. It has
            /// a far plane in perspective too, where the picture has none, so that rays and the gizmo can unproject
            /// depth 0. It is not the test for what is too far away to show.
            /// </summary>
            [[nodiscard]] math::mat4 projection_matrix(f32 aspectRatio) const noexcept;

            /// <summary>
            /// The world-space ray through a normalised viewport position (origin top-left, y down).
            /// </summary>
            [[nodiscard]] math::ray screen_ray(const math::vec2 &viewportUv, f32 aspectRatio) const noexcept;

            /// <summary>
            /// World units one viewport pixel spans at the target: the visible height (the orthographic height,
            /// or 2 * distance * tan(fov / 2) in perspective) over the viewport height in pixels (at least 1), so
            /// a pan moves the scene with the cursor whatever the zoom.
            /// </summary>
            [[nodiscard]] f32 world_units_per_pixel(f32 viewportHeightPixels) const noexcept;

            /// <summary>
            /// {position, target, fov, orthographic, orthographicHeight, near, far} as view.get_camera returns;
            /// fov is the vertical field of view in degrees (the wire unit; the camera stores radians).
            /// </summary>
            [[nodiscard]] core::json::document to_json() const;

            /// <summary>
            /// Applies the members present in the object (view.set_camera); fov in degrees, 0 &lt; fov &lt; 180.
            /// A numeric far fixes the plane. Null returns it to automatic. INVALID_ARGS for a malformed member.
            /// </summary>
            [[nodiscard]] core::result<void> apply_json(const core::json::value &value);
    };
}
