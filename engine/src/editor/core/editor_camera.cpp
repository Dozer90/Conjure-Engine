#include "conjure/editor/editor_camera.h"

#include "conjure/editor/editor_error.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace conjure::editor {

    namespace {
        constexpr f32 MIN_DISTANCE = 0.01f;
        constexpr f32 MAX_PITCH = 1.5533f;      // 89 degrees
        constexpr f32 MAX_FOV_DEGREES = 180.0f;
        constexpr f32 AXIS_TURN_SECONDS = 0.3f;

        /// <summary>
        /// An orthographic height held to the camera's range (a finite zoom at either end).
        /// </summary>
        [[nodiscard]] f32 held_height(f32 height) noexcept {
            return std::clamp(
              height,
              editor_camera::MIN_ORTHOGRAPHIC_HEIGHT,
              editor_camera::MAX_ORTHOGRAPHIC_HEIGHT
            );
        }

        [[nodiscard]] core::result<math::vec3> read_vec3(const core::json::value &value, std::string_view name) {
            if (!value.is_array() || value.size() != 3) {
                return core::make_error(protocol_error_code::INVALID_ARGS, std::string(name) + ": expected [x, y, z]");
            }
            math::vec3 result = math::vec3(0.0f);
            for (usize index = 0; index < 3; ++index) {
                const core::json::value component = value[index];
                if (!component.is_number()) {
                    return core::make_error(
                      protocol_error_code::INVALID_ARGS,
                      std::string(name) + ": expected numbers"
                    );
                }
                result[static_cast<glm::length_t>(index)] = component.as_f32();
            }
            if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z)) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::string(name) + ": components must be finite"
                );
            }
            return result;
        }

        void write_vec3(core::json::document &target, std::string_view key, const math::vec3 &value) {
            core::json::document array = core::json::document::array();
            array.push_back(value.x);
            array.push_back(value.y);
            array.push_back(value.z);
            target.set(key, array);
        }
    }

    editor_camera::editor_camera() = default;
    editor_camera::~editor_camera() = default;

    void editor_camera::reset_flight() noexcept {
        mFlightAim = math::vec3(0.0f);
        mFlightRemainder = math::vec3(0.0f);
    }

    void editor_camera::update_flight_target() noexcept {
        mTarget = mPosition + mFlightAim;
        if (mTarget == mPosition) {
            // Keep a distinct orbit pivot even where a single float step exceeds the focus distance.
            glm::length_t axis = 0;
            for (glm::length_t i = 1; i < 3; ++i) {
                if (std::abs(mFlightAim[i]) > std::abs(mFlightAim[axis])) {
                    axis = i;
                }
            }
            const f32 limit = std::copysign(std::numeric_limits<f32>::max(), mFlightAim[axis]);
            mTarget[axis] = std::nextafter(mPosition[axis], limit);
        }
    }

    void editor_camera::set_look_at(const math::vec3 &position, const math::vec3 &target) {
        cancel_axis_turn();
        const math::vec3 offset = target - position;
        if (glm::dot(offset, offset) < MIN_DISTANCE * MIN_DISTANCE) {
            const math::vec3 direction = forward();
            reset_flight();
            mPosition = position;
            mTarget = position + direction * std::max(glm::length(mTarget - mPosition), 1.0f);
            mPlaneDepth = mTarget.z;
            return;
        }
        reset_flight();
        mPosition = position;
        mTarget = target;
        mPlaneDepth = target.z;
        // Keep the up vector from collapsing when looking straight up or down.
        const math::vec3 direction = glm::normalize(offset);
        if (std::abs(glm::dot(direction, math::vec3(0.0f, 1.0f, 0.0f))) > 0.999f) {
            mUp = math::vec3(0.0f, 0.0f, direction.y > 0.0f ? 1.0f : -1.0f);
        } else {
            mUp = math::vec3(0.0f, 1.0f, 0.0f);
        }
    }

    void editor_camera::focus(const math::aabb &bounds) {
        if (!bounds.is_valid()) {
            return;
        }
        const math::vec3 center = bounds.center();
        const f32 radius = std::max(glm::length(bounds.extents()), MIN_DISTANCE);
        const f32 halfFov = std::max(mVerticalFovRadians * 0.5f, 0.01f);
        const f32 distance = mOrthographic ? std::max(radius * 4.0f, 1.0f) : radius / std::sin(halfFov) * 1.1f;
        const math::vec3 position = center - forward() * distance;
        // A runaway body or overflowing bounds must not leave a non-finite camera behind.
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
            return;
        }
        if (mOrthographic) {
            mOrthographicHeight = held_height(radius * 2.2f);
        }
        reset_flight();
        cancel_axis_turn();
        mOrbitPoint = center;
        mTarget = center;
        mPlaneDepth = center.z;
        mPosition = position;
    }

    namespace {
        [[nodiscard]] math::vec3 orbit_offset(const math::vec3 &offset, f32 yawRadians, f32 pitchRadians) {
            const f32 distance = std::max(glm::length(offset), MIN_DISTANCE);
            const math::vec3 direction = offset / distance;
            f32 pitch = std::asin(std::clamp(direction.y, -1.0f, 1.0f));
            const f32 yaw = std::atan2(direction.x, direction.z) + yawRadians;
            pitch = std::clamp(pitch + pitchRadians, -MAX_PITCH, MAX_PITCH);
            const f32 flat = std::cos(pitch);
            return math::vec3(flat * std::sin(yaw), std::sin(pitch), flat * std::cos(yaw)) * distance;
        }
    }

    void editor_camera::start_axis_turn(const math::vec3 &axis, bool flip, bool smooth, bool orthographic) {
        const f32 distance = glm::length(mPosition - mTarget);
        if (!(distance > 0.0f) || !std::isfinite(distance)) {
            return;
        }
        const math::mat3 basis = glm::transpose(math::mat3(view_matrix()));
        const math::vec3 up(0.0f, 1.0f, 0.0f);
        axis_turn turn = {};
        turn.from = glm::normalize(glm::quat_cast(basis));
        turn.distance = distance;
        turn.orthographic = orthographic;
        if (flip) {
            // A half turn reflects each vector through the rotation axis. At a pole keep screen right.
            const math::vec3 around = axis.y != 0.0f ? basis[0] : up;
            for (glm::length_t i = 0; i < 3; ++i) {
                turn.to[i] = 2.0f * glm::dot(around, basis[i]) * around - basis[i];
            }
        } else {
            const math::vec3 right = axis.y != 0.0f ? math::vec3(1.0f, 0.0f, 0.0f) : glm::cross(up, axis);
            turn.to = math::mat3(right, glm::cross(axis, right), axis);
        }
        mOrbitPoint = mTarget;
        mTurn = turn;
        if (!smooth) {
            advance_axis_turn(AXIS_TURN_SECONDS);
        }
    }

    void editor_camera::advance_axis_turn(f32 seconds) {
        if (!mTurn || !(seconds > 0.0f)) {
            return;
        }
        auto &turn = *mTurn;
        turn.elapsed += seconds;
        math::mat3 basis = turn.to;
        const bool finished = turn.elapsed >= AXIS_TURN_SECONDS;
        if (!finished) {
            const f32 t = turn.elapsed / AXIS_TURN_SECONDS;
            const f32 eased = t * t * (3.0f - 2.0f * t);
            const math::quat to = glm::normalize(glm::quat_cast(turn.to));
            basis = glm::mat3_cast(glm::normalize(glm::slerp(turn.from, to, eased)));
        }
        reset_flight();
        mPosition = mTarget + basis[2] * turn.distance;
        mUp = basis[1];
        if (finished) {
            if (turn.orthographic && !mOrthographic) {
                set_orthographic_height(world_units_per_pixel(1.0f));
                mOrthographic = true;
                mAxisProjection = true;
            }
            mTurn.reset();
        }
    }

    void editor_camera::resume_perspective(math::vec3 pivot) noexcept {
        if (!mAxisProjection) {
            return;
        }
        // Match the orthographic height at the pivot's depth, even if panning moved it off centre.
        const math::vec3 heading = forward();
        const f32 distance = mOrthographicHeight / (2.0f * std::tan(mVerticalFovRadians * 0.5f));
        if (std::isfinite(distance) && distance > 0.0f) {
            mPosition += heading * (glm::dot(pivot - mPosition, heading) - distance);
            mTarget = mPosition + heading * distance;
            reset_flight();
        }
        mOrthographic = false;
        mAxisProjection = false;
    }

    math::vec3 editor_camera::orbit_pivot(f32 aspect) const noexcept {
        if (mOrbitPoint) {
            const auto clip = projection_matrix(aspect) * view_matrix() * math::vec4(*mOrbitPoint, 1.0f);
            if (clip.w > 0.0f && std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w &&
              clip.z >= 0.0f && clip.z <= clip.w) {
                return *mOrbitPoint;
            }
        }
        return mTarget;
    }

    void editor_camera::orbit(f32 yawRadians, f32 pitchRadians) {
        orbit_around(mTarget, yawRadians, pitchRadians);
    }

    void editor_camera::orbit_around(math::vec3 pivot, f32 yawRadians, f32 pitchRadians) {
        cancel_axis_turn();
        if (yawRadians == 0.0f && pitchRadians == 0.0f) {
            return;
        }
        resume_perspective(pivot);
        const math::mat3 basis = glm::transpose(math::mat3(view_matrix()));
        const f32 pitch = std::asin(std::clamp(basis[2].y, -1.0f, 1.0f));
        // A top/bottom axis view starts outside the normal pitch limits. Let it leave the pole gradually.
        const f32 next = std::clamp(pitch + pitchRadians, std::min(-MAX_PITCH, pitch), std::max(MAX_PITCH, pitch));
        const math::quat spin = glm::angleAxis(yawRadians, math::vec3(0.0f, 1.0f, 0.0f)) *
          glm::angleAxis(pitch - next, basis[0]);
        reset_flight();
        mPosition = pivot + spin * (mPosition - pivot);
        mTarget = pivot + spin * (mTarget - pivot);
        mUp = spin * basis[1];
    }

    void editor_camera::fly(const flight &motion) {
        cancel_axis_turn();
        const math::vec3 up(0.0f, 1.0f, 0.0f);
        if (motion.look != math::vec2(0.0f) && std::isfinite(motion.look.x) && std::isfinite(motion.look.y)) {
            resume_perspective(mTarget);
            const auto offset = mFlightAim == math::vec3(0.0f) ? mPosition - mTarget : -mFlightAim;
            mFlightAim = -orbit_offset(offset, -motion.look.x, -motion.look.y);
            mUp = up;
            update_flight_target();
        }
        if (!(motion.seconds > 0.0f) || !std::isfinite(motion.seconds) || !std::isfinite(motion.speed)) {
            return;
        }
        const math::vec3 ahead = forward();
        // A nearly vertical view can have a different up axis. Strafe along the displayed
        // right, while E and Q continue to climb and descend along world Y.
        const math::vec3 right = math::vec3(glm::transpose(view_matrix())[0]);
        const math::vec3 travel = right * motion.axes.x + up * motion.axes.y + ahead * motion.axes.z;
        const f32 length = glm::length(travel);
        if (!(length > 0.0f) || !std::isfinite(length)) {
            return;
        }
        const f32 speed = std::clamp(motion.speed, MIN_SPEED, MAX_SPEED) * (motion.boost ? 3.0f : 1.0f);
        if (mFlightAim == math::vec3(0.0f)) {
            mFlightAim = mTarget - mPosition;
        }
        const math::vec3 step = (travel / length) * (speed * std::min(motion.seconds, 0.1f));
        const math::vec3 requested = step + mFlightRemainder;
        const math::vec3 position = mPosition + requested;
        mFlightRemainder = requested - (position - mPosition);
        mPosition = position;
        update_flight_target();
    }

    f32 editor_camera::wheel_speed(f32 speed, f32 notches) noexcept {
        const f32 base = std::isfinite(speed) ? std::clamp(speed, MIN_SPEED, MAX_SPEED) : DEFAULT_SPEED;
        // 100 notches already covers the full range. Bound the exponent even on a faulty device.
        const f32 steps = std::isfinite(notches) ? std::clamp(notches, -100.0f, 100.0f) : 0.0f;
        if (steps == 0.0f) {
            return base;
        }
        // Keep one speed for flight, the chip, and the field. Four significant digits fit even near the minimum.
        const f64 scaled = static_cast<f64>(base) * std::pow(1.2, static_cast<f64>(steps));
        const f64 factor = std::pow(10.0, 3.0 - std::floor(std::log10(scaled)));
        const f32 rounded = static_cast<f32>(std::round(scaled * factor) / factor);
        return std::clamp(rounded, MIN_SPEED, MAX_SPEED);
    }

    void editor_camera::pan(const math::vec2 &viewOffset) {
        cancel_axis_turn();
        const math::mat4 worldFromView = world_from_view();
        const math::vec3 right = math::vec3(worldFromView[0]);
        const math::vec3 up = math::vec3(worldFromView[1]);
        const math::vec3 delta = right * viewOffset.x + up * viewOffset.y;
        const bool flying = mFlightAim != math::vec3(0.0f);
        mFlightRemainder = math::vec3(0.0f);
        mPosition += delta;
        if (flying) {
            update_flight_target();
        } else {
            mTarget += delta;
        }
    }

    void editor_camera::zoom(f32 factor) {
        if (!(factor > 0.0f) || !std::isfinite(factor)) {
            return;
        }
        cancel_axis_turn();
        if (mOrthographic) {
            mOrthographicHeight = held_height(mOrthographicHeight * factor);
            return;
        }
        const math::vec3 offset = mFlightAim == math::vec3(0.0f) ? mPosition - mTarget : -mFlightAim;
        reset_flight();
        const f32 distance = std::max(glm::length(offset) * factor, MIN_DISTANCE);
        mPosition = mTarget + math::safe_normalize(offset, math::vec3(0.0f, 0.0f, 1.0f)) * distance;
    }

    void editor_camera::set_vertical_fov(f32 radians) noexcept {
        if (std::isfinite(radians)) {
            cancel_axis_turn();
            mVerticalFovRadians = std::clamp(radians, 0.01f, 3.1f);
        }
    }

    void editor_camera::set_orthographic(bool orthographic) noexcept {
        cancel_axis_turn();
        mAxisProjection = false;
        mOrthographic = orthographic;
    }

    void editor_camera::set_orthographic_height(f32 height) noexcept {
        if (std::isfinite(height) && height > 0.0f) {
            mOrthographicHeight = held_height(height);
        }
    }

    void editor_camera::set_planes(f32 nearPlane, f32 farPlane) noexcept {
        if (std::isfinite(nearPlane) && std::isfinite(farPlane) && nearPlane > 0.0f && farPlane > nearPlane) {
            mNearPlane = nearPlane;
            mFarPlane = farPlane;
            mExplicitFar = true;
        }
    }

    void editor_camera::fit_far(f64 reach) noexcept {
        // Keep a little room beyond an object's back face. The AO pass stores view depth in R16_FLOAT.
        const f64 finite = std::isfinite(reach) ? std::clamp(reach, 0.0, 65504.0) : 0.0;
        mFittedFar = static_cast<f32>(std::clamp(finite * 1.01, 1000.0, 65504.0));
    }

    math::vec3 editor_camera::forward() const noexcept {
        const math::vec3 aim = mFlightAim == math::vec3(0.0f) ? mTarget - mPosition : mFlightAim;
        return math::safe_normalize(aim, math::vec3(0.0f, 0.0f, -1.0f));
    }

    math::mat4 editor_camera::view_matrix() const noexcept {
        // A tiny horizontal component can disappear in the rounded world target near a pole.
        // Use the relative heading during flight. Zooming back onto the rounded pivot can also
        // leave the heading parallel to the old up axis, or both endpoints on the same float.
        const math::vec3 heading = forward();
        const math::vec3 side = glm::cross(heading, mUp);
        math::vec3 up = mUp;
        if (glm::dot(side, side) < 1.0e-12f) {
            up = std::abs(heading.y) > 0.99f ? math::vec3(0.0f, 0.0f, 1.0f) : math::vec3(0.0f, 1.0f, 0.0f);
        }
        if (mFlightAim != math::vec3(0.0f) || mTarget == mPosition) {
            math::mat4 view = glm::lookAtRH(math::vec3(0.0f), heading, up);
            view[3] = view * math::vec4(-mPosition, 1.0f);
            return view;
        }
        return glm::lookAtRH(mPosition, mTarget, up);
    }

    math::mat4 editor_camera::world_from_view() const noexcept {
        return glm::inverse(view_matrix());
    }

    math::mat4 editor_camera::projection_matrix(f32 aspectRatio) const noexcept {
        const f32 aspect = (std::isfinite(aspectRatio) && aspectRatio > 0.0f) ? aspectRatio : 1.0f;
        // Reverse-Z: the near plane maps to depth 1 and the far plane to depth 0 (near and far swapped).
        if (mOrthographic) {
            const f32 halfHeight = mOrthographicHeight * 0.5f;
            const f32 halfWidth = halfHeight * aspect;
            return glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, far_plane(), mNearPlane);
        }
        return glm::perspectiveRH_ZO(mVerticalFovRadians, aspect, far_plane(), mNearPlane);
    }

    math::ray editor_camera::screen_ray(const math::vec2 &viewportUv, f32 aspectRatio) const noexcept {
        const math::mat4 clipFromWorld = projection_matrix(aspectRatio) * view_matrix();
        const math::mat4 worldFromClip = glm::inverse(clipFromWorld);
        const f32 ndcX = viewportUv.x * 2.0f - 1.0f;
        const f32 ndcY = 1.0f - viewportUv.y * 2.0f;
        // Reverse-Z: depth 1 is the near plane, depth 0 the far plane.
        math::vec4 nearPoint = worldFromClip * math::vec4(ndcX, ndcY, 1.0f, 1.0f);
        math::vec4 farPoint = worldFromClip * math::vec4(ndcX, ndcY, 0.0f, 1.0f);
        if (std::abs(nearPoint.w) > 1.0e-12f) {
            nearPoint /= nearPoint.w;
        }
        if (std::abs(farPoint.w) > 1.0e-12f) {
            farPoint /= farPoint.w;
        }
        math::ray result = {};
        result.origin = math::vec3(nearPoint);
        result.direction = math::safe_normalize(math::vec3(farPoint) - math::vec3(nearPoint), forward());
        return result;
    }

    f32 editor_camera::world_units_per_pixel(f32 viewportHeightPixels) const noexcept {
        const f32 pixels = std::isfinite(viewportHeightPixels) ? std::max(viewportHeightPixels, 1.0f) : 1.0f;
        if (mOrthographic) {
            return mOrthographicHeight / pixels;
        }
        const f32 distance = glm::length(mPosition - mTarget);
        const f32 visibleHeight = 2.0f * distance * std::tan(mVerticalFovRadians * 0.5f);
        return visibleHeight / pixels;
    }

    core::json::document editor_camera::to_json() const {
        core::json::document document = core::json::document::object();
        write_vec3(document, "position", mPosition);
        write_vec3(document, "target", mTarget);
        document.set("fov", math::degrees(mVerticalFovRadians));
        document.set("orthographic", mOrthographic);
        document.set("orthographicHeight", mOrthographicHeight);
        document.set("near", mNearPlane);
        document.set("far", mFarPlane);
        return document;
    }

    core::result<void> editor_camera::apply_json(const core::json::value &value) {
        if (!value.is_object()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "args: camera settings must be an object");
        }

        // Every member is validated into a local first and the camera is written only once all of them passed,
        // so a failed view.set_camera leaves the camera exactly as it was (docs/design/04_editor.md D4).
        math::vec3 position = mPosition;
        math::vec3 target = mTarget;
        f32 fovRadians = mVerticalFovRadians;
        bool orthographic = mOrthographic;
        f32 orthographicHeight = mOrthographicHeight;
        f32 nearPlane = mNearPlane;
        f32 farPlane = mFarPlane;
        if (value.contains("position")) {
            CONJURE_TRY_ASSIGN(position, read_vec3(value["position"], "args.position"));
        }
        if (value.contains("target")) {
            CONJURE_TRY_ASSIGN(target, read_vec3(value["target"], "args.target"));
        }
        if (value.contains("position") || value.contains("target")) {
            // set_look_at would silently keep the old direction for coincident points; a client gets an error.
            const math::vec3 offset = target - position;
            if (!(glm::dot(offset, offset) >= MIN_DISTANCE * MIN_DISTANCE)) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  "args.position and args.target must be at least 0.01 apart"
                );
            }
        }
        if (value.contains("fov")) {
            // The wire unit is degrees (the catalogue: "vertical fov (degrees)"); radians stay internal.
            const core::json::value fov = value["fov"];
            if (!fov.is_number() || !(fov.as_f32() > 0.0f) || !(fov.as_f32() < MAX_FOV_DEGREES)) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "args.fov: expected degrees in (0, 180)");
            }
            fovRadians = math::radians(fov.as_f32());
        }
        if (value.contains("orthographic")) {
            const core::json::value orthographicValue = value["orthographic"];
            if (!orthographicValue.is_bool()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "args.orthographic: expected a boolean");
            }
            orthographic = orthographicValue.as_bool();
        }
        if (value.contains("orthographicHeight")) {
            const core::json::value height = value["orthographicHeight"];
            if (!height.is_number() || !(height.as_f32() > 0.0f)) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  "args.orthographicHeight: expected a positive number"
                );
            }
            // Held to the camera's range, as a zoom is: the view is never zoomed in or out without end.
            orthographicHeight = held_height(height.as_f32());
        }
        const bool automatic = value.contains("far") && value["far"].is_null();
        if (value.contains("near") || value.contains("far")) {
            nearPlane = value.contains("near") ? value["near"].as_f32(mNearPlane) : mNearPlane;
            if (value.contains("far")) {
                farPlane = automatic ? 1000.0f : value["far"].as_f32(0.0f);
            }
            if (!(nearPlane > 0.0f) || !(farPlane > nearPlane)) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS, "args.near and args.far: 0 < near < far is required"
                );
            }
        }

        cancel_axis_turn();
        if (value.contains("orthographic")) {
            mAxisProjection = false;
        }
        mVerticalFovRadians = fovRadians;
        mOrthographic = orthographic;
        mOrthographicHeight = orthographicHeight;
        mNearPlane = nearPlane;
        mFarPlane = farPlane;
        if (value.contains("far")) {
            mExplicitFar = !automatic;
        }
        if (value.contains("target") || value.contains("position")) {
            set_look_at(position, target);
        }
        return core::result<void>::success();
    }
}
