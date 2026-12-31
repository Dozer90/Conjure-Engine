#include "editor/ui/scene_overlays.h"

#include "editor/ui/display_text.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // Corners of a projected frame closer than this lie on one line, so the frame is a rectangle on screen.
        constexpr f32 ALIGNED_TOLERANCE = 0.01f;

        // A ray this close to parallel with a plane meets it nowhere useful (or far beyond any view).
        constexpr f32 PARALLEL_EPSILON = 1.0e-6f;

        [[nodiscard]] bool finite(const math::vec2 &value) noexcept {
            return std::isfinite(value.x) && std::isfinite(value.y);
        }

        [[nodiscard]] bool finite(const math::vec3 &value) noexcept {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        [[nodiscard]] f32 scaled(f32 base, const kit::token_set &tokens) noexcept {
            const f32 scale = std::isfinite(tokens.scale) && tokens.scale > 0.0f ? tokens.scale : 1.0f;
            return std::max(1.0f, std::round(base * scale));
        }

        /// <summary>
        /// Zero for a value that rounds to zero at two decimals, so it is written 0.00, never -0.00 (-0.005f is
        /// -0.00499999988, which {:.2f} writes -0.00). Decided in double, where a float times 100 is exact.
        /// </summary>
        [[nodiscard]] f32 without_negative_zero(f32 value) noexcept {
            return std::round(static_cast<f64>(value) * 100.0) == 0.0 ? 0.0f : value;
        }

        /// <summary>
        /// The byte where the UTF-8 character holding byte 'at' starts (its lead byte), so a cut there keeps whole
        /// characters.
        /// </summary>
        [[nodiscard]] usize character_start(std::string_view text, usize at) noexcept {
            while (at > 0 && at < text.size() && (static_cast<u8>(text[at]) & 0xC0u) == 0x80u) {
                --at;
            }
            return at;
        }

        /// <summary>
        /// The text std::format_to_n wrote into 'buffer', cut at its size.
        /// </summary>
        template <typename ResultType>
        [[nodiscard]] std::string_view written(std::span<char> buffer, const ResultType &result) noexcept {
            const usize size = static_cast<usize>(std::max<std::ptrdiff_t>(result.size, 0));
            return std::string_view(buffer.data(), std::min(size, buffer.size()));
        }

        // Room for a 32-bit float in fixed notation with two decimals: at most 39 digits before the point, a sign, the
        // point and the decimals.
        constexpr usize FIXED_TEXT_CAPACITY = 64;

        /// <summary>
        /// 'value' in fixed notation with 'precision' decimals, as std::format's "{:.Nf}" writes it (both round the
        /// exact value to the nearest, ties to even), written with std::to_chars into 'digits': std::format of a
        /// floating-point value allocates in MSVC's library, and the chips are written every frame. Empty where it does
        /// not fit.
        /// </summary>
        [[nodiscard]] std::string_view fixed_text(std::span<char> digits, f64 value, int precision) noexcept {
            const std::to_chars_result result = std::to_chars(
              digits.data(),
              digits.data() + digits.size(),
              value,
              std::chars_format::fixed,
              precision
            );
            if (result.ec != std::errc()) {
                return {};
            }
            return std::string_view(digits.data(), static_cast<usize>(result.ptr - digits.data()));
        }

        /// <summary>
        /// True for a rectangle with area wholly inside another.
        /// </summary>
        [[nodiscard]] bool inside_of(const kit::rect &area, const kit::rect &container) noexcept {
            return !area.empty() && area.min.x >= container.min.x && area.min.y >= container.min.y &&
              area.max.x <= container.max.x && area.max.y <= container.max.y;
        }

        /// <summary>
        /// True when two rectangles share area (touching edges do not).
        /// </summary>
        [[nodiscard]] bool overlap(const kit::rect &left, const kit::rect &right) noexcept {
            return left.min.x < right.max.x && right.min.x < left.max.x && left.min.y < right.max.y &&
              right.min.y < left.max.y;
        }

        /// <summary>
        /// A line in the picture, from its left end to its right one.
        /// </summary>
        struct flat_line {
            math::vec2 left = math::vec2(0.0f);
            math::vec2 right = math::vec2(0.0f);
        };

        [[nodiscard]] flat_line left_to_right(const math::vec2 &one, const math::vec2 &other) noexcept {
            return other.x < one.x ? flat_line{other, one} : flat_line{one, other};
        }

        /// <summary>
        /// The part of a line inside 'area' (its edges included); nullopt when it misses it.
        /// </summary>
        [[nodiscard]] std::optional<flat_line> part_inside(const flat_line &line, const kit::rect &area) noexcept {
            const math::vec2 along = line.right - line.left;
            f32 first = 0.0f;
            f32 last = 1.0f;
            for (int axis = 0; axis < 2; ++axis) {
                if (along[axis] == 0.0f) {
                    if (line.left[axis] < area.min[axis] || line.left[axis] > area.max[axis]) {
                        return std::nullopt;
                    }
                    continue;
                }
                const f32 low = (area.min[axis] - line.left[axis]) / along[axis];
                const f32 high = (area.max[axis] - line.left[axis]) / along[axis];
                first = std::max(first, std::min(low, high));
                last = std::min(last, std::max(low, high));
            }
            if (first > last) {
                return std::nullopt;
            }
            return flat_line{line.left + along * first, line.left + along * last};
        }

        /// <summary>
        /// The least of a four-cornered outline's 'reads' between 'from' and 'to' of its other axis: with reads 1 how
        /// high it reaches between two columns, with reads 0 how far left between two rows. Columns or rows beyond the
        /// outline count as its nearest one.
        /// </summary>
        [[nodiscard]] f32 outline_least(
          std::span<const math::vec2, 4> outline,
          int reads,
          f32 from,
          f32 to
        ) noexcept {
            const int across = 1 - reads;
            f32 low = outline[0][across];
            f32 high = low;
            for (const math::vec2 &corner : outline) {
                low = std::min(low, corner[across]);
                high = std::max(high, corner[across]);
            }
            from = std::clamp(from, low, high);
            to = std::clamp(to, from, high);
            f32 least = std::numeric_limits<f32>::max();
            for (usize index = 0; index < outline.size(); ++index) {
                math::vec2 start = outline[index];
                math::vec2 end = outline[(index + 1) % outline.size()];
                if (end[across] < start[across]) {
                    std::swap(start, end);
                }
                const f32 enter = std::max(from, start[across]);
                const f32 leave = std::min(to, end[across]);
                if (enter > leave) {
                    continue;
                }
                const f32 length = end[across] - start[across];
                if (!(length > 0.0f)) {
                    least = std::min({least, start[reads], end[reads]});
                    continue;
                }
                const f32 rise = (end[reads] - start[reads]) / length;
                least = std::min(least, start[reads] + rise * (enter - start[across]));
                least = std::min(least, start[reads] + rise * (leave - start[across]));
            }
            return least;
        }

        /// <summary>
        /// How low something between two columns may reach and still be 'gap' away from every line of an outline below
        /// it. The highest f32 when no line comes that near.
        /// </summary>
        [[nodiscard]] f32 lowest_above(
          std::span<const math::vec2, 4> outline,
          f32 from,
          f32 to,
          f32 gap
        ) noexcept {
            // A line beside it that is this near to being clear counts as clear. Rounding would otherwise push it past
            // the upper end of an upright line it stands exactly 'gap' beside.
            constexpr f32 CLEAR = 15.0f / 16.0f;
            const f32 reach = gap * CLEAR;
            f32 lowest = std::numeric_limits<f32>::max();
            for (usize index = 0; index < outline.size(); ++index) {
                math::vec2 start = outline[index];
                math::vec2 end = outline[(index + 1) % outline.size()];
                if (end.x < start.x) {
                    std::swap(start, end);
                }
                const f32 length = end.x - start.x;
                const f32 rise = length > 0.0f ? (end.y - start.y) / length : 0.0f;
                const auto keep_off = [&](f32 column, f32 height) {
                    const f32 beside = std::max({from - column, column - to, 0.0f});
                    if (beside <= reach) {
                        lowest = std::min(lowest, height - std::sqrt(gap * gap - beside * beside));
                    }
                };
                keep_off(start.x, start.y);
                keep_off(end.x, end.y);
                // Between its ends a line is nearest at an end of the columns, or a little past it where it is steep.
                const f32 past = std::min(gap * std::abs(rise) / std::sqrt(1.0f + rise * rise), reach);
                for (const f32 column : {from - past, from, to, to + past}) {
                    if (column > start.x && column < end.x) {
                        keep_off(column, start.y + rise * (column - start.x));
                    }
                }
            }
            return lowest;
        }

        /// <summary>
        /// True when a point lies inside a four-cornered convex outline, whichever way round its corners go.
        /// </summary>
        [[nodiscard]] bool outline_holds(std::span<const math::vec2, 4> outline, const math::vec2 &point) noexcept {
            bool left = false;
            bool right = false;
            for (usize index = 0; index < outline.size(); ++index) {
                const math::vec2 edge = outline[(index + 1) % outline.size()] - outline[index];
                const math::vec2 to = point - outline[index];
                const f32 side = edge.x * to.y - edge.y * to.x;
                left = left || side < 0.0f;
                right = right || side > 0.0f;
            }
            return left != right;
        }

        // The grid's step stays between 10^-12 and 10^12 world units, whatever a camera's scale says.
        constexpr f64 GRID_EXPONENT_LIMIT = 12.0;

        // A 3D camera nearer its target than this fades its grid as if it were this far.
        constexpr f32 MIN_FADE_DISTANCE = 1.0e-3f;

        // A line index past this would lose whole steps in a float, far beyond any view.
        constexpr f64 GRID_INDEX_LIMIT = 1.0e7;

        /// <summary>
        /// What a 2D picture shows of the XY plane, as its (u, v) corners (low, high): where the rays through the
        /// picture's four corners meet the plane; nullopt when one does not (the plane is not in front of the camera).
        /// </summary>
        [[nodiscard]] std::optional<std::array<math::vec2, 2>> shown_on_plane(
          const editor_camera &camera,
          const kit::rect &picture
        ) noexcept {
            const f32 aspect = picture.width() / picture.height();
            constexpr std::array<math::vec2, 4> CORNERS = {
                math::vec2(0.0f, 0.0f),
                math::vec2(1.0f, 0.0f),
                math::vec2(1.0f, 1.0f),
                math::vec2(0.0f, 1.0f),
            };
            constexpr f32 FAR_AWAY = std::numeric_limits<f32>::infinity();
            std::array<math::vec2, 2> shown = {math::vec2(FAR_AWAY), math::vec2(-FAR_AWAY)};
            for (const math::vec2 &corner : CORNERS) {
                const std::optional<math::vec3> hit = ray_plane_point(
                  camera.screen_ray(corner, aspect),
                  math::vec3(0.0f),
                  math::vec3(0.0f, 0.0f, 1.0f)
                );
                if (!hit.has_value()) {
                    return std::nullopt;
                }
                shown[0] = glm::min(shown[0], math::vec2(hit->x, hit->y));
                shown[1] = glm::max(shown[1], math::vec2(hit->x, hit->y));
            }
            return shown;
        }

        /// <summary>
        /// Sets a level's line indices on both axes from the stretch it spans: the multiples of its step from low to
        /// high. False when an index lies beyond GRID_INDEX_LIMIT or an axis would hold more than GRID_MAX_LINES lines.
        /// </summary>
        [[nodiscard]] bool place_lines(grid_level &level) noexcept {
            for (usize axis = 0; axis < 2; ++axis) {
                const f64 low = static_cast<f64>(level.low[static_cast<math::vec2::length_type>(axis)]);
                const f64 high = static_cast<f64>(level.high[static_cast<math::vec2::length_type>(axis)]);
                const f64 first = std::ceil(low / static_cast<f64>(level.step));
                const f64 last = std::floor(high / static_cast<f64>(level.step));
                const bool bounded = std::abs(first) <= GRID_INDEX_LIMIT && std::abs(last) <= GRID_INDEX_LIMIT;
                if (!std::isfinite(first) || !std::isfinite(last) || !bounded) {
                    return false;
                }
                level.first[axis] = static_cast<i64>(first);
                level.last[axis] = static_cast<i64>(last);
                if (level.line_count(axis) > GRID_MAX_LINES) {
                    return false;
                }
            }
            return true;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Projection

    f32 overlay_pixel_size(const math::mat4 &clipFromWorld, const math::vec3 &point, f32 height, f32 scale) noexcept {
        // The clip height of a metre across the view, and the w that divides it at the point.
        const math::vec4 row = glm::transpose(clipFromWorld)[1];
        const f32 depth = std::max((clipFromWorld * math::vec4(point, 1.0f)).w, PROJECTION_MIN_W);
        const f32 metre = glm::length(math::vec3(row)) * std::max(height, 1.0f) * 0.5f;
        return metre > 0.0f ? scale * depth / metre : 1.0f;
    }

    std::optional<math::vec2> project_to_picture(
      const math::mat4 &clipFromWorld,
      const math::vec3 &point,
      const kit::rect &picture
    ) noexcept {
        const math::vec4 clip = clipFromWorld * math::vec4(point, 1.0f);
        if (!(clip.w > PROJECTION_MIN_W)) {
            return std::nullopt;
        }
        const math::vec2 normalised(clip.x / clip.w, clip.y / clip.w);
        const math::vec2 size = picture.size();
        const math::vec2 screen(
          picture.min.x + (normalised.x * 0.5f + 0.5f) * size.x,
          picture.min.y + (0.5f - normalised.y * 0.5f) * size.y
        );
        if (!finite(screen)) {
            return std::nullopt;
        }
        return screen;
    }

    std::optional<kit::rect> screen_bounds(
      const math::aabb &bounds,
      const math::mat4 &clipFromWorld,
      const kit::rect &picture
    ) noexcept {
        if (!bounds.is_valid() || !finite(bounds.min) || !finite(bounds.max)) {
            return std::nullopt;
        }
        constexpr f32 FAR_AWAY = std::numeric_limits<f32>::infinity();
        kit::rect covered{math::vec2(FAR_AWAY, FAR_AWAY), math::vec2(-FAR_AWAY, -FAR_AWAY)};
        for (u32 corner = 0; corner < 8; ++corner) {
            const math::vec3 point(
              (corner & 1u) != 0 ? bounds.max.x : bounds.min.x,
              (corner & 2u) != 0 ? bounds.max.y : bounds.min.y,
              (corner & 4u) != 0 ? bounds.max.z : bounds.min.z
            );
            const std::optional<math::vec2> placed = project_to_picture(clipFromWorld, point, picture);
            if (!placed.has_value()) {
                return std::nullopt;
            }
            covered.min = glm::min(covered.min, *placed);
            covered.max = glm::max(covered.max, *placed);
        }
        return covered;
    }

    selection_outline outline_around(const kit::rect &bounds, const kit::token_set &tokens) noexcept {
        const f32 gap = scaled(SELECTION_OUTLINE_GAP, tokens);
        selection_outline outline = {};
        outline.area = kit::rect{
          math::vec2(std::floor(bounds.min.x - gap), std::floor(bounds.min.y - gap)),
          math::vec2(std::ceil(bounds.max.x + gap), std::ceil(bounds.max.y + gap)),
        };
        outline.thickness = tokens.px(kit::metric::OVERLINE);
        // A radius of the mockup's 7 follows the theme's rounding as the kit's radii do: RADIUS_CONTROL is the mockup's
        // 5 at the tokens' scale and rounding.
        const f32 controlBase = kit::metric_base_value(kit::metric::RADIUS_CONTROL);
        outline.radius = tokens.px(kit::metric::RADIUS_CONTROL) * SELECTION_OUTLINE_RADIUS / controlBase;
        return outline;
    }

    std::optional<picture_segment> clip_segment(
      const math::mat4 &clipFromWorld,
      const math::vec3 &from,
      const math::vec3 &to,
      const kit::rect &picture
    ) noexcept {
        if (!finite(from) || !finite(to)) {
            return std::nullopt;
        }
        const math::vec4 start = clipFromWorld * math::vec4(from, 1.0f);
        const math::vec4 end = clipFromWorld * math::vec4(to, 1.0f);
        // Liang and Barsky's clip in homogeneous coordinates: each boundary is a plane whose value is at least zero on
        // the side the camera shows (w - PROJECTION_MIN_W, w + x, w - x, w + y, w - y, z for the far plane and w - z
        // for the near one under reverse-Z); the segment keeps the stretch from 'enter' to 'leave' inside all of them.
        const auto boundaries = [](const math::vec4 &clip) {
            return std::array<f32, 7>{
                clip.w - PROJECTION_MIN_W,
                clip.w + clip.x,
                clip.w - clip.x,
                clip.w + clip.y,
                clip.w - clip.y,
                clip.z,
                clip.w - clip.z,
            };
        };
        const std::array<f32, 7> atStart = boundaries(start);
        const std::array<f32, 7> atEnd = boundaries(end);
        f32 enter = 0.0f;
        f32 leave = 1.0f;
        for (usize index = 0; index < atStart.size(); ++index) {
            const f32 first = atStart[index];
            const f32 second = atEnd[index];
            if (!std::isfinite(first) || !std::isfinite(second)) {
                return std::nullopt;
            }
            if (first < 0.0f && second < 0.0f) {
                return std::nullopt;
            }
            if (first < 0.0f) {
                enter = std::max(enter, first / (first - second));
            } else if (second < 0.0f) {
                leave = std::min(leave, first / (first - second));
            }
        }
        if (!(enter <= leave)) {
            return std::nullopt;
        }
        const auto to_picture = [&](f32 at) -> std::optional<math::vec2> {
            const math::vec4 clip = start + (end - start) * at;
            if (!(clip.w > 0.0f)) {
                return std::nullopt;
            }
            const math::vec2 size = picture.size();
            const math::vec2 screen(
              picture.min.x + (clip.x / clip.w * 0.5f + 0.5f) * size.x,
              picture.min.y + (0.5f - clip.y / clip.w * 0.5f) * size.y
            );
            return finite(screen) ? std::optional<math::vec2>(screen) : std::nullopt;
        };
        const std::optional<math::vec2> first = to_picture(enter);
        const std::optional<math::vec2> second = to_picture(leave);
        if (!first.has_value() || !second.has_value()) {
            return std::nullopt;
        }
        return picture_segment{*first, *second, enter, leave};
    }

    bool box_in_view(const math::mat4 &clipFromWorld, const math::aabb &bounds) noexcept {
        if (!bounds.is_valid() || !finite(bounds.min) || !finite(bounds.max)) {
            return false;
        }
        // The planes clip_segment keeps the part inside of, each a value at least zero on the side the camera shows:
        // the box is out of view when its eight corners all lie on the far side of one of them.
        std::array<bool, 7> outside = {true, true, true, true, true, true, true};
        for (u32 corner = 0; corner < 8; ++corner) {
            const math::vec3 point(
              (corner & 1u) != 0 ? bounds.max.x : bounds.min.x,
              (corner & 2u) != 0 ? bounds.max.y : bounds.min.y,
              (corner & 4u) != 0 ? bounds.max.z : bounds.min.z
            );
            const math::vec4 clip = clipFromWorld * math::vec4(point, 1.0f);
            const std::array<f32, 7> sides = {
                clip.w - PROJECTION_MIN_W,
                clip.w + clip.x,
                clip.w - clip.x,
                clip.w + clip.y,
                clip.w - clip.y,
                clip.z,
                clip.w - clip.z,
            };
            for (usize side = 0; side < sides.size(); ++side) {
                if (!std::isfinite(sides[side])) {
                    return false;
                }
                outside[side] = outside[side] && sides[side] < 0.0f;
            }
        }
        return std::none_of(outside.begin(), outside.end(), [](bool out) {
            return out;
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The grid

    std::optional<grid_layout> arrange_grid(
      const editor_camera &camera,
      bool twoD,
      const kit::rect &picture,
      const kit::token_set &tokens
    ) noexcept {
        if (picture.empty() || !finite(picture.min) || !finite(picture.max)) {
            return std::nullopt;
        }
        f32 eyeDistance = glm::length(camera.position() - camera.target());
        const bool perspectiveGround = !twoD && !camera.is_orthographic();
        f32 unitsPerPixel = camera.world_units_per_pixel(picture.height());
        if (perspectiveGround && std::abs(camera.position().y) > eyeDistance) {
            // Flying moves the target with the eye, even when the ground gets much farther away.
            eyeDistance = std::abs(camera.position().y);
            unitsPerPixel = 2.0f * eyeDistance * std::tan(camera.vertical_fov() * 0.5f) /
              std::max(picture.height(), 1.0f);
        }
        if (!std::isfinite(unitsPerPixel) || !(unitsPerPixel > 0.0f)) {
            return std::nullopt;
        }
        const f32 scale = std::isfinite(tokens.scale) && tokens.scale > 0.0f ? tokens.scale : 1.0f;
        const f32 minCell = GRID_MIN_CELL * scale;
        const f32 fullCell = GRID_FULL_CELL * scale;
        // The camera's scale step: the smallest power of ten whose cells are minCell across at the target.
        const f64 exponent = std::ceil(std::log10(static_cast<f64>(minCell) * static_cast<f64>(unitsPerPixel)));
        const f64 bounded = std::clamp(exponent, -GRID_EXPONENT_LIMIT, GRID_EXPONENT_LIMIT);
        const f32 step = static_cast<f32>(std::pow(10.0, bounded));
        if (!std::isfinite(step) || !(step > 0.0f)) {
            return std::nullopt;
        }
        grid_layout layout = {};
        layout.plane = twoD ? grid_plane::XY : grid_plane::XZ;
        layout.eye = camera.position();
        if (!twoD && camera.is_orthographic()) {
            // Its own eye may lie anywhere along its view, and its zoom moves it nowhere: the grid fades from where a
            // perspective eye would show the same height at the target.
            eyeDistance = camera.orthographic_height() * GRID_ORTHOGRAPHIC_EYE;
            layout.eye = camera.target() - camera.forward() * eyeDistance;
        }
        layout.minor.step = step;
        layout.minor.opacity = std::clamp((step / unitsPerPixel - minCell) / (fullCell - minCell), 0.0f, 1.0f);
        layout.major.step = step * static_cast<f32>(GRID_MAJOR_EVERY);

        // The stretch of the plane the lines span, in its (u, v).
        if (twoD) {
            const std::optional<std::array<math::vec2, 2>> shown = shown_on_plane(camera, picture);
            if (!shown.has_value()) {
                return std::nullopt;
            }
            for (grid_level *level : {&layout.minor, &layout.major}) {
                level->low = (*shown)[0];
                level->high = (*shown)[1];
            }
        } else {
            // The ground within the fade's reach of the eye: a circle about the point under it, of the radius at which
            // the distance from the eye reaches the fade's end. The finer lines end sooner, within their reach in
            // cells.
            const f32 distance = std::max(eyeDistance, MIN_FADE_DISTANCE);
            const f32 height = std::abs(layout.eye.y);
            const math::vec2 foot(layout.eye.x, layout.eye.z);
            layout.major.fadeStart = GRID_FADE_START * distance;
            layout.major.fadeEnd = GRID_FADE_END * distance;
            if (perspectiveGround && height > 0.0f) {
                // The steepest ray toward the ground is the bottom (or top) centre ray,
                // unless the view already includes the point directly below (or above) the eye.
                const f32 toward = layout.eye.y > 0.0f ? -camera.forward().y : camera.forward().y;
                const f32 half = camera.vertical_fov() * 0.5f;
                const f32 cosine = std::cos(half);
                const f32 horizontal = std::sqrt(std::max(0.0f, 1.0f - toward * toward));
                const f32 steepest = toward >= cosine ? 1.0f : toward * cosine + horizontal * std::sin(half);
                if (steepest * layout.major.fadeEnd <= height) {
                    return std::nullopt;
                }
            }
            const f32 minorReach = static_cast<f32>(GRID_MINOR_REACH) * step;
            const f32 minorEnd = std::sqrt(minorReach * minorReach + height * height);
            layout.minor.fadeEnd = std::min(layout.major.fadeEnd, minorEnd);
            layout.minor.fadeStart = std::min(
              layout.major.fadeStart,
              layout.minor.fadeEnd * GRID_FADE_START / GRID_FADE_END
            );
            if (!(height < layout.major.fadeEnd) || !std::isfinite(layout.major.fadeEnd)) {
                return std::nullopt;
            }
            for (grid_level *level : {&layout.minor, &layout.major}) {
                const f32 across = level->fadeEnd > height ?
                  std::sqrt(level->fadeEnd * level->fadeEnd - height * height) :
                  0.0f;
                level->low = foot - math::vec2(across);
                level->high = foot + math::vec2(across);
            }
        }

        for (grid_level *level : {&layout.minor, &layout.major}) {
            const bool placed = place_lines(*level);
            if (!placed && level == &layout.major) {
                return std::nullopt;
            }
            if (!placed) {
                level->first = {0, 0};
                level->last = {-1, -1};
            }
        }
        return layout;
    }

    math::vec3 grid_point(grid_plane plane, f32 u, f32 v) noexcept {
        if (plane == grid_plane::XZ) {
            return math::vec3(u, 0.0f, v);
        }
        return math::vec3(u, v, 0.0f);
    }

    f32 grid_opacity(const grid_level &level, const math::vec3 &eye, const math::vec3 &point) noexcept {
        const f32 opacity = std::clamp(level.opacity, 0.0f, 1.0f);
        if (!(level.fadeEnd > 0.0f)) {
            return opacity;
        }
        const f32 distance = glm::length(point - eye);
        if (!std::isfinite(distance) || distance >= level.fadeEnd) {
            return 0.0f;
        }
        if (distance <= level.fadeStart) {
            return opacity;
        }
        return opacity * (level.fadeEnd - distance) / (level.fadeEnd - level.fadeStart);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The camera frame's label

    std::optional<kit::rect> place_frame_label(
      std::span<const math::vec2, 4> frame,
      const math::vec2 &size,
      f32 gap,
      std::span<const kit::rect> taken,
      const kit::rect &picture
    ) noexcept {
        if (picture.empty() || !finite(size) || !(size.x > 0.0f) || !(size.y > 0.0f)) {
            return std::nullopt;
        }
        bool reached = outline_holds(frame, picture.centre());
        for (usize index = 0; index < frame.size(); ++index) {
            const math::vec2 &corner = frame[index];
            if (!finite(corner)) {
                return std::nullopt;
            }
            const math::vec2 &next = frame[(index + 1) % frame.size()];
            reached = reached || part_inside(left_to_right(corner, next), picture).has_value();
        }
        if (!reached) {
            return std::nullopt;
        }
        const auto fits = [&](const kit::rect &area) {
            if (!inside_of(area, picture)) {
                return false;
            }
            for (const kit::rect &other : taken) {
                if (overlap(area, other)) {
                    return false;
                }
            }
            return true;
        };
        const f32 leftmost = picture.min.x + gap;
        const f32 rightmost = picture.max.x - gap - size.x;
        std::array<math::vec2, 2> places = {};
        usize count = 0;
        // Above the frame: over the left end of its top edge (the camera's own, from its top right to its top left).
        const flat_line top = left_to_right(frame[2], frame[3]);
        const std::optional<flat_line> shown = part_inside(top, picture);
        if (shown.has_value()) {
            // The steeper the edge, the further left of that end the label goes, up to all of it. An edge seen end on
            // is as steep as can be from both sides, so nothing jumps as the view passes it.
            const math::vec2 along = top.right - top.left;
            const f32 steep = std::abs(along.y);
            const bool rises = along.y < 0.0f;
            f32 back = 0.0f;
            if (rises) {
                // As far as it takes to stay clear of the edge two gaps above its end.
                const f32 flat = along.x / steep;
                back = std::max(size.x - gap * (2.0f * flat - std::sqrt(1.0f + flat * flat)), 0.0f);
            } else {
                constexpr f32 STEEPEST_FALL = 2.0f;
                back = steep > STEEPEST_FALL * along.x ? size.x * (1.0f - STEEPEST_FALL * along.x / steep) : 0.0f;
            }
            // An edge hardly higher at one end than at the other turns from flat to steep within a pixel or two, so the
            // label goes as far as the height allows.
            constexpr f32 FULL_HEIGHT = 5.0f;
            back *= std::clamp((steep / gap - 1.0f) / (FULL_HEIGHT - 1.0f), 0.0f, 1.0f);
            const f32 left = std::min(std::max(shown->left.x - back, leftmost), rightmost);
            f32 bottom = lowest_above(frame, left, left + size.x, gap);
            if (left + size.x <= shown->left.x) {
                bottom = std::min(bottom, shown->left.y - (rises ? 2.0f * gap : gap));
            }
            places[count++] = math::vec2(left, bottom - size.y);
        }
        // Inside it, under its top and right of its left edge. Moving right can bring the label under a lower part of
        // a falling top, and moving down beside a part of the left edge that lies further right, so a few turns.
        {
            constexpr int TURNS = 8;
            const f32 highest = outline_least(frame, 1, picture.min.x, picture.max.x);
            math::vec2 inside(leftmost, std::max(shown.has_value() ? shown->left.y : highest, picture.min.y) + gap);
            for (int turn = 0; turn < TURNS; ++turn) {
                const f32 upper = outline_least(frame, 0, inside.y, inside.y);
                const f32 lower = outline_least(frame, 0, inside.y + size.y, inside.y + size.y);
                inside.x = std::min(std::max({upper, lower, picture.min.x}) + gap, rightmost);
                const f32 start = outline_least(frame, 1, inside.x, inside.x);
                const f32 end = outline_least(frame, 1, inside.x + size.x, inside.x + size.x);
                const f32 under = std::max({inside.y, start + gap, end + gap});
                if (under == inside.y) {
                    break;
                }
                inside.y = under;
            }
            places[count++] = inside;
        }
        for (const math::vec2 &corner : std::span(places).first(count)) {
            const kit::rect area = kit::rect::at(corner, size);
            if (!inside_of(area, picture)) {
                continue;
            }
            const kit::rect *met = nullptr;
            for (const kit::rect &other : taken) {
                if (overlap(area, other)) {
                    met = &other;
                    break;
                }
            }
            if (met == nullptr) {
                return area;
            }
            const kit::rect right = kit::rect::at(math::vec2(met->max.x + gap, area.min.y), size);
            if (fits(right)) {
                return right;
            }
            const kit::rect below = kit::rect::at(math::vec2(area.min.x, met->max.y + gap), size);
            if (fits(below)) {
                return below;
            }
        }
        return std::nullopt;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Room for the overlays

    math::vec2 overlay_px(const math::vec2 &base, const kit::token_set &tokens) noexcept {
        // The kit rounds an overlay's padding and line gap to whole pixels, without the metrics' least pixel.
        return math::vec2(std::round(base.x * tokens.scale), std::round(base.y * tokens.scale));
    }

    kit::rect overlay_bounds(
      std::span<const kit::overlay_span> spans,
      const math::vec2 &padding,
      f32 lineGap,
      const kit::overlay_anchor &anchor,
      const kit::text_metrics &metrics,
      const kit::token_set &tokens
    ) {
        const kit::overlay_arrangement placed = kit::arrange_overlay(spans, padding, lineGap, 0.0f, metrics, tokens);
        return kit::place_overlay(anchor, placed.size, tokens);
    }

    std::array<bool, SCENE_OVERLAY_COUNT> choose_overlays(
      std::span<const std::optional<kit::rect>, SCENE_OVERLAY_COUNT> wanted,
      const kit::rect &picture
    ) noexcept {
        std::array<bool, SCENE_OVERLAY_COUNT> shown = {};
        for (usize index = 0; index < SCENE_OVERLAY_COUNT; ++index) {
            if (!wanted[index].has_value() || !inside_of(*wanted[index], picture)) {
                continue;
            }
            bool free = true;
            for (usize before = 0; before < index; ++before) {
                if (shown[before] && overlap(*wanted[before], *wanted[index])) {
                    free = false;
                }
            }
            shown[index] = free;
        }
        return shown;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The view-axes disc

    math::vec3 axis_direction(gizmo_axis axis) noexcept {
        switch (axis) {
            case gizmo_axis::X:
                return math::vec3(1.0f, 0.0f, 0.0f);
            case gizmo_axis::Y:
                return math::vec3(0.0f, 1.0f, 0.0f);
            case gizmo_axis::Z:
                return math::vec3(0.0f, 0.0f, 1.0f);
        }
        return math::vec3(1.0f, 0.0f, 0.0f);
    }

    std::string_view axis_letter(gizmo_axis axis) noexcept {
        switch (axis) {
            case gizmo_axis::X:
                return "X";
            case gizmo_axis::Y:
                return "Y";
            case gizmo_axis::Z:
                return "Z";
        }
        return "X";
    }

    view_axes_layout arrange_view_axes(
      const math::mat4 &viewFromWorld,
      const kit::rect &picture,
      const kit::token_set &tokens
    ) noexcept {
        view_axes_layout layout = {};
        const f32 diameter = scaled(VIEW_AXES_DIAMETER, tokens);
        const f32 inset = scaled(SCENE_OVERLAY_INSET, tokens);
        layout.disc = kit::rect::at(
          math::vec2(std::round(picture.max.x - inset - diameter), std::round(picture.min.y + inset)),
          math::vec2(diameter, diameter)
        );
        layout.centre = layout.disc.centre();
        layout.ball = scaled(VIEW_AXES_BALL, tokens);
        layout.endDot = scaled(VIEW_AXES_END_DOT, tokens);
        layout.line = scaled(VIEW_AXES_LINE, tokens);
        const f32 reach = VIEW_AXES_REACH * (diameter / VIEW_AXES_DIAMETER);

        const math::mat3 rotation(viewFromWorld);
        for (u8 index = 0; index < 3; ++index) {
            view_axis &axis = layout.axes[index];
            axis.axis = static_cast<gizmo_axis>(index);
            const math::vec3 turned = math::safe_normalize(
              rotation * axis_direction(axis.axis),
              math::vec3(0.0f, 0.0f, 1.0f)
            );
            // View space is right-handed with the camera looking down -z: +x is right, +y up, +z towards the viewer.
            const math::vec2 across(turned.x, -turned.y);
            axis.towardViewer = turned.z;
            axis.endOn = glm::length(across) * reach < layout.endDot * 0.5f || !finite(across);
            axis.tip = axis.endOn ? layout.centre : layout.centre + across * reach;
        }
        std::sort(layout.drawOrder.begin(), layout.drawOrder.end(), [&layout](u8 left, u8 right) {
            return layout.axes[left].towardViewer < layout.axes[right].towardViewer;
        });
        return layout;
    }

    math::vec3 axis_view_position(const math::vec3 &position, const math::vec3 &target, gizmo_axis axis) noexcept {
        const f32 distance = std::max(glm::length(position - target), 1.0f);
        return target + axis_direction(axis) * (std::isfinite(distance) ? distance : 1.0f);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The camera frame

    std::optional<std::array<math::vec2, 4>> camera_frame(
      const math::mat4 &cameraWorldFromClip,
      const math::mat4 &clipFromWorld,
      const kit::rect &picture
    ) noexcept {
        // The near plane is depth 1 under reverse-Z; an orthographic camera's rectangle is the same at any depth.
        constexpr std::array<math::vec2, 4> CORNERS = {
            math::vec2(-1.0f, -1.0f),
            math::vec2(1.0f, -1.0f),
            math::vec2(1.0f, 1.0f),
            math::vec2(-1.0f, 1.0f),
        };
        std::array<math::vec2, 4> placed = {};
        for (usize index = 0; index < CORNERS.size(); ++index) {
            const math::vec4 world = cameraWorldFromClip * math::vec4(CORNERS[index], 1.0f, 1.0f);
            if (!(std::abs(world.w) > PROJECTION_MIN_W)) {
                return std::nullopt;
            }
            const math::vec3 point = math::vec3(world) / world.w;
            if (!finite(point)) {
                return std::nullopt;
            }
            const std::optional<math::vec2> screen = project_to_picture(clipFromWorld, point, picture);
            if (!screen.has_value()) {
                return std::nullopt;
            }
            placed[index] = *screen;
        }
        return placed;
    }

    std::optional<kit::rect> axis_aligned_frame(std::span<const math::vec2, 4> corners) noexcept {
        const auto same = [](f32 left, f32 right) {
            return std::abs(left - right) <= ALIGNED_TOLERANCE;
        };
        // Either the first edge runs across the screen (0-1 and 2-3 horizontal) or, turned a quarter, down it.
        const bool across = same(corners[0].y, corners[1].y) && same(corners[1].x, corners[2].x) &&
          same(corners[2].y, corners[3].y) && same(corners[3].x, corners[0].x);
        const bool down = same(corners[0].x, corners[1].x) && same(corners[1].y, corners[2].y) &&
          same(corners[2].x, corners[3].x) && same(corners[3].y, corners[0].y);
        if (!across && !down) {
            return std::nullopt;
        }
        kit::rect frame{corners[0], corners[0]};
        for (const math::vec2 &corner : corners) {
            frame.min = glm::min(frame.min, corner);
            frame.max = glm::max(frame.max, corner);
        }
        return frame;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The point under the pointer

    std::optional<math::vec3> ray_plane_point(
      const math::ray &ray,
      const math::vec3 &planePoint,
      const math::vec3 &planeNormal
    ) noexcept {
        const f32 facing = glm::dot(ray.direction, planeNormal);
        if (!(std::abs(facing) > PARALLEL_EPSILON)) {
            return std::nullopt;
        }
        const f32 distance = glm::dot(planePoint - ray.origin, planeNormal) / facing;
        if (!(distance >= 0.0f)) {
            return std::nullopt;
        }
        const math::vec3 point = ray.origin + ray.direction * distance;
        if (!finite(point)) {
            return std::nullopt;
        }
        return point;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Texts

    std::string_view format_cursor(std::span<char> buffer, const math::vec3 &point, bool twoD) noexcept {
        std::array<char, FIXED_TEXT_CAPACITY> xText = {};
        std::array<char, FIXED_TEXT_CAPACITY> yText = {};
        const std::string_view x = fixed_text(xText, static_cast<f64>(without_negative_zero(point.x)), 2);
        const std::string_view y = fixed_text(yText, static_cast<f64>(without_negative_zero(point.y)), 2);
        if (twoD) {
            return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "cursor {}, {}", x, y));
        }
        std::array<char, FIXED_TEXT_CAPACITY> zText = {};
        const std::string_view z = fixed_text(zText, static_cast<f64>(without_negative_zero(point.z)), 2);
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "cursor {}, {}, {}", x, y, z));
    }

    std::string_view format_zoom(std::span<char> buffer, f32 zoom) noexcept {
        if (!std::isfinite(zoom) || !(zoom > 0.0f)) {
            return {};
        }
        const f64 percent = static_cast<f64>(zoom) * 100.0;
        // From 1 % up a whole percent, rounded half away from zero ({:.0f} alone rounds half to even); below 1 % the
        // decimals, so 0.5 % never reads "zoom 1 %". The unit stands a space after its number (the house style).
        if (percent >= 1.0) {
            std::array<char, FIXED_TEXT_CAPACITY> wholeText = {};
            const std::string_view whole = fixed_text(wholeText, std::round(percent), 0);
            return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "zoom {} %", whole));
        }
        // Two decimals without the zeros that end them: "0.5", not "0.50".
        std::array<char, FIXED_TEXT_CAPACITY> digits = {};
        std::string_view shown = fixed_text(digits, percent, 2);
        while (!shown.empty() && shown.back() == '0') {
            shown.remove_suffix(1);
        }
        if (!shown.empty() && shown.back() == '.') {
            shown.remove_suffix(1);
        }
        if (shown.empty() || shown == "0") {
            return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "zoom <0.01 %"));
        }
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "zoom {} %", shown));
    }

    std::string_view format_simulation(std::span<char> buffer, u64 frame, f64 seconds) noexcept {
        std::array<char, FIXED_TEXT_CAPACITY> secondsText = {};
        const std::string_view shown = fixed_text(secondsText, std::isfinite(seconds) ? seconds : 0.0, 2);
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "frame {} sim {} s", frame, shown));
    }

    std::string_view format_cpu(std::span<char> buffer, f32 milliseconds) noexcept {
        std::array<char, FIXED_TEXT_CAPACITY> millisecondsText = {};
        const f32 value = std::isfinite(milliseconds) ? std::max(milliseconds, 0.0f) : 0.0f;
        const std::string_view shown = fixed_text(millisecondsText, static_cast<f64>(value), 2);
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "cpu {} ms", shown));
    }

    std::string_view format_gpu(std::span<char> buffer, f32 milliseconds) noexcept {
        std::array<char, FIXED_TEXT_CAPACITY> millisecondsText = {};
        const f32 value = std::isfinite(milliseconds) ? std::max(milliseconds, 0.0f) : 0.0f;
        const std::string_view shown = fixed_text(millisecondsText, static_cast<f64>(value), 2);
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "gpu {} ms", shown));
    }

    std::string_view format_count(std::span<char> buffer, std::string_view label, u64 count) noexcept {
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "{} {}", label, count));
    }

    std::string_view partial_overlays_text(
      bool boundsPartial, bool collidersPartial, bool objectShapesPartial
    ) noexcept {
        if (objectShapesPartial) {
            return boundsPartial || collidersPartial ? "some overlay shapes left out" :
                                                       "some light and camera shapes left out";
        }
        if (boundsPartial && collidersPartial) {
            return "some bounds and colliders left out";
        }
        if (boundsPartial) {
            return "some bounds left out";
        }
        if (collidersPartial) {
            return "some colliders left out";
        }
        return {};
    }

    std::string_view format_camera_label(std::span<char> buffer, std::string_view name) noexcept {
        const std::string_view shownName = name.empty() ? std::string_view("Camera") : name;
        // A name too long for the buffer is cut at a character boundary and ends in the ellipsis, so no character is
        // split; a buffer too small for the ellipsis keeps the whole characters that fit.
        std::string_view kept = shownName;
        std::string_view ellipsis = {};
        if (shownName.size() > buffer.size()) {
            if (buffer.size() >= display::ELLIPSIS.size()) {
                const usize room = buffer.size() - display::ELLIPSIS.size();
                kept = shownName.substr(0, character_start(shownName, room));
                ellipsis = display::ELLIPSIS;
            } else {
                kept = shownName.substr(0, character_start(shownName, buffer.size()));
            }
        }
        return written(buffer, std::format_to_n(buffer.data(), std::ssize(buffer), "{}{}", kept, ellipsis));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    picture_frame_stats picture_frame_stats_of(const renderer::render_stats &stats, u64 target) noexcept {
        picture_frame_stats numbers = {};
        if (target == 0) {
            // No target: an invalid id would name the swapchain's view, which is not the picture's.
            return numbers;
        }
        const renderer::view_stats *view = stats.view_of(renderer::render_target_id::from_u64(target));
        if (view == nullptr) {
            return numbers;
        }
        numbers.drawCalls = view->drawCalls;
        if (view->gpuTimed && std::isfinite(view->gpuMilliseconds)) {
            numbers.gpuMilliseconds = view->gpuMilliseconds;
        }
        return numbers;
    }
#endif
}
