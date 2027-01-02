#include "editor/ui/rotate_rings.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace conjure::editor::ui {

    namespace {
        constexpr std::array<ring_handle, 3> AXIS_RINGS = {ring_handle::X, ring_handle::Y, ring_handle::Z};
        // ImGuizmo's sizes: the rings span 0.12 of the picture's clip space, and the outer one is never smaller than
        // 0.06 of its height.
        constexpr f32 RING_CLIP_SIZE = 0.12f;
        constexpr f32 OUTER_HEIGHT_SHARE = 0.06f;
        // Nearer than this, a ring of an axis counts as lying on the outer one, which is drawn over it.
        constexpr f32 SAME_LINE = 0.5f;
        // A ring this close to its edge (the sine of the angle to it, about 17 degrees) turns with the pointer's way
        // along it: on its plane, a pixel across it would be worth more than three along it.
        constexpr f32 EDGE = 0.3f;
        // The end of a half ring runs into the picture, where no way along it shows: the way is measured before it.
        constexpr f32 LAST_WAY_ANGLE = 1.4f;

        [[nodiscard]] f32 wrapped(f32 angle) noexcept {
            return angle - 2.0f * math::PI * std::round(angle / (2.0f * math::PI));
        }

        [[nodiscard]] f32 half_ring_angle(usize index) noexcept {
            constexpr f32 SEGMENTS = static_cast<f32>(rotate_rings::HALF_POINTS - 1);
            return -math::HALF_PI + math::PI * static_cast<f32>(index) / SEGMENTS;
        }
    }

    void rotate_rings::place(const ring_view &view) noexcept {
        mView = view;
        mCentre = math::vec3(view.view * math::vec4(view.centre, 1.0f));
        const f32 depth = (view.projection * math::vec4(mCentre, 1.0f)).w;
        mShown = depth > 1.0e-3f;
        if (!mShown) {
            return;
        }
        const f32 ratio = view.rectSize.x / view.rectSize.y;
        mRadius = RING_CLIP_SIZE * depth / (std::abs(view.projection[0][0]) * std::min(1.0f, ratio));
        mCentrePixel = pixel_of(mCentre);
        mOuterPixels = OUTER_HEIGHT_SHARE * view.rectSize.y;
        for (const ring_handle handle : AXIS_RINGS) {
            const math::vec2 end = pixel_on(circle_of(handle), -math::HALF_PI);
            mOuterPixels = std::max(mOuterPixels, glm::length(end - mCentrePixel));
        }
    }

    std::optional<ring_handle> rotate_rings::at(const math::vec2 &pointer, f32 reach) const noexcept {
        if (!mShown) {
            return std::nullopt;
        }
        std::optional<ring_handle> found = std::nullopt;
        f32 nearest = reach;
        for (const ring_handle handle : AXIS_RINGS) {
            const f32 distance = nearest_on(handle, pointer).distance;
            if (distance < nearest) {
                nearest = distance;
                found = handle;
            }
        }
        const f32 outer = std::abs(glm::length(pointer - mCentrePixel) - mOuterPixels);
        if (outer < reach && outer <= nearest + SAME_LINE) {
            found = ring_handle::SCREEN;
        }
        return found;
    }

    void rotate_rings::take(ring_handle handle, const math::vec2 &pointer) noexcept {
        const circle ring = circle_of(handle);
        const math::mat3 toWorld = glm::transpose(math::mat3(mView.view));
        mHeld = handle;
        mHeldCircle = {toWorld * ring.axis, toWorld * ring.front, toWorld * ring.side};
        mPressPixel = pointer;
        mAlong = math::vec2(0.0f);
        mTurned = 0.0f;
        mGiven = 0.0f;
        mPlaneAngle = angle_on_plane(ring, pointer);
        if (handle == ring_handle::SCREEN) {
            mGrabAngle = mPlaneAngle.value_or(0.0f);
            return;
        }
        mGrabAngle = nearest_on(handle, pointer).angle;
        if (mPlaneAngle.has_value() && std::abs(glm::dot(towards_eye(), ring.axis)) >= EDGE) {
            return;
        }
        mPlaneAngle = std::nullopt;
        constexpr f32 STEP = 0.01f;
        const f32 angle = std::clamp(mGrabAngle, -LAST_WAY_ANGLE, LAST_WAY_ANGLE);
        const math::vec2 way = (pixel_on(ring, angle + STEP) - pixel_on(ring, angle - STEP)) / (2.0f * STEP);
        const f32 length = glm::length(way);
        if (length > 0.0f) {
            // Pixels for a radian: never fewer than half the ring's size, or its ends would spin.
            mAlong = way / (length * std::max(length, 0.5f * mOuterPixels));
        }
    }

    f32 rotate_rings::turn(const math::vec2 &pointer, f32 snap) noexcept {
        if (!mHeld.has_value()) {
            return 0.0f;
        }
        if (!mPlaneAngle.has_value()) {
            mTurned = glm::dot(pointer - mPressPixel, mAlong);
        } else if (const std::optional<f32> angle = angle_on_plane(held_in_view(), pointer)) {
            mTurned += wrapped(*angle - *mPlaneAngle);
            mPlaneAngle = angle;
        }
        const f32 wanted = snap > 0.0f ? snap * std::round(mTurned / snap) : mTurned;
        const f32 step = wanted - mGiven;
        mGiven = wanted;
        return step;
    }

    f32 rotate_rings::turned() const noexcept {
        return wrapped(mGiven);
    }

    std::array<math::vec2, rotate_rings::HALF_POINTS> rotate_rings::half_ring(ring_handle handle) const noexcept {
        const circle ring = circle_of(handle);
        std::array<math::vec2, HALF_POINTS> points = {};
        for (usize index = 0; index < points.size(); ++index) {
            points[index] = pixel_on(ring, half_ring_angle(index));
        }
        return points;
    }

    std::array<math::vec2, rotate_rings::WHOLE_POINTS> rotate_rings::held_ring() const noexcept {
        const circle ring = held_in_view();
        std::array<math::vec2, WHOLE_POINTS> points = {};
        for (usize index = 0; index < points.size(); ++index) {
            points[index] = pixel_on(ring, half_ring_angle(index));
        }
        return points;
    }

    std::array<math::vec2, rotate_rings::HALF_POINTS> rotate_rings::turned_part() const noexcept {
        const circle ring = held_in_view();
        const f32 whole = turned();
        std::array<math::vec2, HALF_POINTS> points = {};
        points[0] = mCentrePixel;
        for (usize index = 1; index < points.size(); ++index) {
            const f32 share = static_cast<f32>(index - 1) / static_cast<f32>(points.size() - 2);
            points[index] = pixel_on(ring, mGrabAngle + whole * share);
        }
        return points;
    }

    rotate_rings::circle rotate_rings::circle_of(ring_handle handle) const noexcept {
        circle ring = {};
        ring.axis = handle == ring_handle::SCREEN ?
          math::vec3(0.0f, 0.0f, 1.0f) :
          glm::normalize(math::mat3(mView.view) * mView.axes[static_cast<glm::length_t>(handle)]);
        math::vec3 front = towards_eye();
        front -= glm::dot(front, ring.axis) * ring.axis;
        if (glm::length(front) < 1.0e-4f) {
            // Seen straight from the front, no half faces the eye more than another.
            front = std::abs(ring.axis.x) < 0.9f ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f);
            front -= glm::dot(front, ring.axis) * ring.axis;
        }
        ring.front = glm::normalize(front);
        ring.side = glm::cross(ring.axis, ring.front);
        return ring;
    }

    rotate_rings::circle rotate_rings::held_in_view() const noexcept {
        const math::mat3 toView(mView.view);
        return {toView * mHeldCircle.axis, toView * mHeldCircle.front, toView * mHeldCircle.side};
    }

    math::vec3 rotate_rings::towards_eye() const noexcept {
        // A projection without perspective leaves w alone.
        return mView.projection[3][3] != 0.0f ? math::vec3(0.0f, 0.0f, 1.0f) : glm::normalize(-mCentre);
    }

    math::vec2 rotate_rings::pixel_on(const circle &ring, f32 angle) const noexcept {
        return pixel_of(mCentre + mRadius * (std::cos(angle) * ring.front + std::sin(angle) * ring.side));
    }

    math::vec2 rotate_rings::pixel_of(const math::vec3 &point) const noexcept {
        const math::vec4 clip = mView.projection * math::vec4(point, 1.0f);
        const math::vec2 share = math::vec2(clip) / clip.w * 0.5f + 0.5f;
        return mView.rectMin + math::vec2(share.x, 1.0f - share.y) * mView.rectSize;
    }

    rotate_rings::nearest_point rotate_rings::nearest_on(
      ring_handle handle,
      const math::vec2 &pointer
    ) const noexcept {
        const std::array<math::vec2, HALF_POINTS> points = half_ring(handle);
        nearest_point nearest = {0.0f, std::numeric_limits<f32>::max()};
        for (usize index = 1; index < points.size(); ++index) {
            const math::vec2 from = points[index - 1];
            const math::vec2 way = points[index] - from;
            const f32 length = glm::dot(way, way);
            const f32 share = length > 0.0f ? std::clamp(glm::dot(pointer - from, way) / length, 0.0f, 1.0f) : 0.0f;
            const f32 distance = glm::length(pointer - (from + share * way));
            if (distance < nearest.distance) {
                nearest = {glm::mix(half_ring_angle(index - 1), half_ring_angle(index), share), distance};
            }
        }
        return nearest;
    }

    std::optional<f32> rotate_rings::angle_on_plane(const circle &ring, const math::vec2 &pointer) const noexcept {
        const math::vec2 share = (pointer - mView.rectMin) / mView.rectSize;
        const math::vec2 clip(share.x * 2.0f - 1.0f, 1.0f - share.y * 2.0f);
        const math::mat4 inverse = glm::inverse(mView.projection);
        // Two depths inside the picture: a far plane may be endless.
        const math::vec4 first = inverse * math::vec4(clip, 0.25f, 1.0f);
        const math::vec4 second = inverse * math::vec4(clip, 0.75f, 1.0f);
        const math::vec3 origin = math::vec3(first) / first.w;
        const math::vec3 way = math::vec3(second) / second.w - origin;
        const f32 across = glm::dot(way, ring.axis);
        if (std::abs(across) <= 1.0e-6f * glm::length(way)) {
            return std::nullopt;
        }
        const math::vec3 place = origin + way * (glm::dot(mCentre - origin, ring.axis) / across);
        if ((mView.projection * math::vec4(place, 1.0f)).w <= 0.0f) {
            return std::nullopt;        // behind the eye
        }
        const math::vec3 from = place - mCentre;
        return std::atan2(glm::dot(from, ring.side), glm::dot(from, ring.front));
    }
}
