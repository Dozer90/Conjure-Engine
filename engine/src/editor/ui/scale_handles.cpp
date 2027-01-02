#include "editor/ui/scale_handles.h"

#include <algorithm>
#include <cmath>

namespace conjure::editor::ui {

    namespace {
        constexpr std::array<scale_handle, 3> LINES = {scale_handle::X, scale_handle::Y, scale_handle::Z};
        constexpr std::array<scale_handle, 3> SQUARES = {scale_handle::YZ, scale_handle::ZX, scale_handle::XY};
        // The size ImGuizmo gives its handles.
        constexpr f32 CLIP_SIZE = 0.1f;
        // A line shorter than this share of its length, or a square smaller than this share of its size, is hidden.
        constexpr f32 LEAST_SEEN = 0.1f;
        // A line taken right beside the centre would scale without measure.
        constexpr f32 LEAST_GRAB = 0.2f;
        // The centre answers a little further away than a line: it is a dot.
        constexpr f32 CENTRE_REACH = 1.5f;

        [[nodiscard]] usize index_of(gizmo_axis axis) noexcept {
            return static_cast<usize>(axis);
        }

        [[nodiscard]] f32 cross_of(const math::vec2 &left, const math::vec2 &right) noexcept {
            return left.x * right.y - left.y * right.x;
        }

        /// <summary>
        /// How far the pointer is from the part of a line that is drawn.
        /// </summary>
        [[nodiscard]] f32 distance_to(const math::vec2 &from, const math::vec2 &way) noexcept {
            const f32 share = glm::dot(from, way) / std::max(glm::dot(way, way), 1.0e-6f);
            return glm::length(from - std::clamp(share, scale_handles::LINE_START, 1.0f) * way);
        }
    }

    std::optional<gizmo_axis> axis_of(scale_handle handle) noexcept {
        switch (handle) {
            case scale_handle::X:
            case scale_handle::YZ:
                return gizmo_axis::X;
            case scale_handle::Y:
            case scale_handle::ZX:
                return gizmo_axis::Y;
            case scale_handle::Z:
            case scale_handle::XY:
                return gizmo_axis::Z;
            case scale_handle::ALL:
                break;
        }
        return std::nullopt;
    }

    bool is_square(scale_handle handle) noexcept {
        return handle == scale_handle::YZ || handle == scale_handle::ZX || handle == scale_handle::XY;
    }

    void scale_handles::place(const handle_view &view, bool locked) noexcept {
        // A drag of all axes has no single one to fall back to, so it keeps the handle it has.
        mLocked = mHeld == scale_handle::ALL ? mLocked : locked;
        const math::vec3 centre(view.view * math::vec4(view.centre, 1.0f));
        const f32 depth = depth_of(view, centre);
        mShown = depth > 1.0e-3f;
        if (!mShown) {
            return;
        }
        mCentre = pixel_of(view, centre);
        if (mHeld.has_value()) {
            return;
        }
        const f32 length = handle_length(view, depth, CLIP_SIZE);
        const f32 whole = glm::length(pixel_of(view, centre + math::vec3(length, 0.0f, 0.0f)) - mCentre);
        mWayOfAll = whole * glm::normalize(math::vec2(1.0f, -1.0f));
        for (usize index = 0; index < mWays.size(); ++index) {
            const math::vec3 axis = length * (math::mat3(view.view) * view.axes[static_cast<glm::length_t>(index)]);
            // The side that looks longer is the one towards the eye.
            const math::vec2 ahead = pixel_of(view, centre + axis) - mCentre;
            const math::vec2 behind = pixel_of(view, centre - axis) - mCentre;
            const f32 most = std::max(glm::length(ahead), glm::length(behind));
            mWays[index] = glm::length(behind) - glm::length(ahead) > 1.0e-3f * whole ? behind : ahead;
            mLines[index] = most >= LEAST_SEEN * whole;
        }
        for (usize index = 0; index < mSquares.size(); ++index) {
            const f32 size = std::abs(cross_of(mWays[(index + 1) % 3], mWays[(index + 2) % 3]));
            mSquares[index] = size >= LEAST_SEEN * whole * whole;
        }
    }

    std::optional<scale_handle> scale_handles::at(const math::vec2 &pointer, f32 reach) const noexcept {
        if (!mShown) {
            return std::nullopt;
        }
        const math::vec2 from = pointer - mCentre;
        if (glm::length(from) <= CENTRE_REACH * reach) {
            return scale_handle::ALL;
        }
        if (mLocked) {
            return distance_to(from, mWayOfAll) <= reach ? std::optional(scale_handle::ALL) : std::nullopt;
        }
        std::optional<scale_handle> found = std::nullopt;
        f32 nearest = reach;
        for (const scale_handle line : LINES) {
            const f32 distance = distance_to(from, way(line));
            if (shown(line) && distance <= nearest) {
                nearest = distance;
                found = line;
            }
        }
        if (found.has_value()) {
            return found;
        }
        for (const scale_handle square : SQUARES) {
            if (!shown(square)) {
                continue;
            }
            const usize across = index_of(*axis_of(square));
            const math::vec2 &first = mWays[(across + 1) % 3];
            const math::vec2 &second = mWays[(across + 2) % 3];
            const f32 size = cross_of(first, second);
            const f32 along = cross_of(from, second) / size;
            const f32 up = cross_of(first, from) / size;
            if (std::min(along, up) >= SQUARE_START && std::max(along, up) <= SQUARE_END) {
                return square;
            }
        }
        return std::nullopt;
    }

    void scale_handles::take(scale_handle handle, const math::vec2 &pointer) noexcept {
        mHeld = handle;
        mPress = pointer;
        mRatio = 1.0f;
        mGiven = math::vec3(1.0f);
        math::vec2 line = mWayOfAll;
        if (is_square(handle)) {
            const usize across = index_of(*axis_of(handle));
            line = mWays[(across + 1) % 3] + mWays[(across + 2) % 3];
        } else if (handle != scale_handle::ALL) {
            line = way(handle);
        }
        const f32 length = std::max(glm::length(line), 1.0e-3f);
        const math::vec2 direction = line / length;
        f32 taken = std::max(glm::dot(pointer - mCentre, direction) / length, LEAST_GRAB);
        if (handle == scale_handle::ALL && (!mLocked || taken <= LEAST_GRAB)) {
            taken = 1.0f;       // the centre has no place of its own to keep under the pointer
        }
        // Never fewer pixels than for half a line, or one seen almost from its end would scale without measure.
        mPerPixel = direction / (taken * std::max(length, 0.5f * glm::length(mWayOfAll)));
    }

    math::vec3 scale_handles::stretch(const math::vec2 &pointer, f32 snap) noexcept {
        if (!mHeld.has_value()) {
            return math::vec3(1.0f);
        }
        const f32 change = glm::dot(pointer - mPress, mPerPixel);
        mRatio = std::max(1.0f + (snap > 0.0f ? snap * std::round(change / snap) : change), LEAST_RATIO);
        math::vec3 wanted(1.0f);
        const std::optional<gizmo_axis> axis = axis_of(*mHeld);
        for (glm::length_t index = 0; index < 3; ++index) {
            const bool own = axis.has_value() && static_cast<glm::length_t>(*axis) == index;
            if (mLocked || !axis.has_value() || own != is_square(*mHeld)) {
                wanted[index] = mRatio;
            }
        }
        const math::vec3 step = wanted / mGiven;
        mGiven = wanted;
        return step;
    }

    bool scale_handles::shown(scale_handle handle) const noexcept {
        if (handle == scale_handle::ALL || mLocked) {
            return handle == scale_handle::ALL;
        }
        return is_square(handle) ? mSquares[index_of(*axis_of(handle))] : mLines[index_of(*axis_of(handle))];
    }

    const math::vec2 &scale_handles::way(scale_handle line) const noexcept {
        return line == scale_handle::ALL ? mWayOfAll : mWays[index_of(*axis_of(line))];
    }

    std::array<math::vec2, 4> scale_handles::corners(scale_handle square, f32 ratio) const noexcept {
        const usize across = index_of(*axis_of(square));
        const math::vec2 first = ratio * mWays[(across + 1) % 3];
        const math::vec2 second = ratio * mWays[(across + 2) % 3];
        return {
          mCentre + SQUARE_START * (first + second),
          mCentre + SQUARE_END * first + SQUARE_START * second,
          mCentre + SQUARE_END * (first + second),
          mCentre + SQUARE_START * first + SQUARE_END * second,
        };
    }
}
