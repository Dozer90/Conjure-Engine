#include "ui/affine_2d.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace conjure::ui::detail {

    namespace {

        // The sine (x) and cosine (y) of an angle in degrees, exact at every quarter turn: std::sin of a rounded pi
        // would leave a turned rectangle's edges a hair off the axes.
        math::vec2 affine_turn(f32 degrees) noexcept {
            const f32 wrapped = std::fmod(degrees, 360.0f);
            const f32 quarters = std::round(wrapped / 90.0f);       // -4 to 4
            const f32 rest = math::radians(wrapped - quarters * 90.0f);
            const f32 sine = std::sin(rest);
            const f32 cosine = std::cos(rest);
            switch ((static_cast<i32>(quarters) + 4) % 4) {
                case 1:
                    return {cosine, -sine};
                case 2:
                    return {-sine, -cosine};
                case 3:
                    return {-cosine, sine};
                default:
                    return {sine, cosine};
            }
        }

        // How far a composed step may be from a whole one and count as it: over 4,000 pixels it is 0.04 of one.
        constexpr f32 AFFINE_STEP_SLACK = 1.0e-5f;

        bool affine_near_whole(math::vec2 step) noexcept {
            return std::abs(step.x - std::round(step.x)) <= AFFINE_STEP_SLACK &&
              std::abs(step.y - std::round(step.y)) <= AFFINE_STEP_SLACK;
        }

        bool affine_fits(std::initializer_list<f64> values) noexcept {
            const f64 most = static_cast<f64>(math::F32_MAX);
            // A NaN compares false, so it does not fit.
            return std::all_of(values.begin(), values.end(), [most](f64 value) { return std::abs(value) <= most; });
        }
    }

    math::rect affine_2d::bounds(const math::rect &rect) const noexcept {
        const math::vec2 first = apply(rect.min);
        if (rect.is_empty()) {
            return {.min = first, .max = first};
        }
        math::rect out = {.min = first, .max = first};
        out.expand(apply({rect.max.x, rect.min.y}));
        out.expand(apply(rect.max));
        out.expand(apply({rect.min.x, rect.max.y}));
        return out;
    }

    f32 affine_2d::magnification() const noexcept {
        // In f64, where the products of two f32 values fit.
        const f64 one = static_cast<f64>(stepX.x) * static_cast<f64>(stepY.y);
        const f64 other = static_cast<f64>(stepX.y) * static_cast<f64>(stepY.x);
        return static_cast<f32>(std::sqrt(std::abs(one - other)));
    }

    affine_2d affine_2d::after(const affine_2d &first) const noexcept {
        return {
          .stepX = stepX * first.stepX.x + stepY * first.stepX.y,
          .stepY = stepX * first.stepY.x + stepY * first.stepY.y,
          .origin = apply(first.origin),
        };
    }

    std::optional<affine_2d> affine_2d::inverse() const noexcept {
        // In f64: the products of two f32 cannot overflow there, and the origin of a far corner keeps its fraction.
        const f64 xx = static_cast<f64>(stepX.x);
        const f64 xy = static_cast<f64>(stepX.y);
        const f64 yx = static_cast<f64>(stepY.x);
        const f64 yy = static_cast<f64>(stepY.y);
        const f64 area = xx * yy - yx * xy;
        if (!std::isfinite(area) || area == 0.0) {
            return std::nullopt;
        }
        const f64 originX = static_cast<f64>(origin.x);
        const f64 originY = static_cast<f64>(origin.y);
        const f64 backX = (yx * originY - yy * originX) / area;
        const f64 backY = (xy * originX - xx * originY) / area;
        if (!affine_fits({yy / area, xy / area, yx / area, xx / area, backX, backY})) {
            return std::nullopt;
        }
        return affine_2d{
          .stepX = {static_cast<f32>(yy / area), static_cast<f32>(-xy / area)},
          .stepY = {static_cast<f32>(-yx / area), static_cast<f32>(xx / area)},
          .origin = {static_cast<f32>(backX), static_cast<f32>(backY)},
        };
    }

    bool affine_2d::keeps_rectangles() const noexcept {
        return (stepX.y == 0.0f && stepY.x == 0.0f) || (stepX.x == 0.0f && stepY.y == 0.0f);
    }

    bool affine_2d::keeps_pixels() const noexcept {
        return stepX.y == 0.0f && stepY.x == 0.0f && stepX.x == std::round(stepX.x) &&
          stepY.y == std::round(stepY.y);
    }

    affine_2d affine_2d::with_whole_steps() const noexcept {
        if (!affine_near_whole(stepX) || !affine_near_whole(stepY)) {
            return *this;
        }
        return {
          .stepX = {std::round(stepX.x), std::round(stepX.y)},
          .stepY = {std::round(stepY.x), std::round(stepY.y)},
          .origin = origin,
        };
    }

    affine_2d element_transform(
      const render_transform &transform,
      const std::array<f32, 2> &pivot,
      const math::rect &rect,
      f32 scale
    ) noexcept {
        // Scale, then skew: x leans the upright edges, y the level ones. Then the turn, clockwise on a screen whose y
        // points down.
        const f32 leanX = std::tan(math::radians(transform.skew[0]));
        const f32 leanY = std::tan(math::radians(transform.skew[1]));
        const math::vec2 turn = affine_turn(transform.rotate);
        const affine_2d turned = {.stepX = {turn.y, turn.x}, .stepY = {-turn.x, turn.y}};
        const affine_2d leant = {
          .stepX = {transform.scale[0], leanY * transform.scale[0]},
          .stepY = {leanX * transform.scale[1], transform.scale[1]},
        };
        affine_2d out = turned.after(leant);
        const math::vec2 centre = rect.min + math::vec2(pivot[0], pivot[1]) * rect.size();
        const math::vec2 moved = math::vec2(transform.translate[0], transform.translate[1]) * scale;
        // The move last: without a turn or a scale the bracket is exactly 0, wherever the element stands.
        out.origin = moved + (centre - out.apply(centre));
        return out;
    }
}
