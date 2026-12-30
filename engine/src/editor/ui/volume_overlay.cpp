#include "editor/ui/volume_overlay.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/kit/shaded_line.h"
#include "editor/ui/scene_overlays.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace conjure::editor::ui {
    namespace {
        using quad = std::array<math::vec2, 4>;

        [[nodiscard]] theme_colour pin_border(theme_colour ink) {
            auto hsv = kit::to_hsv(ink.r / 255.0f, ink.g / 255.0f, ink.b / 255.0f);
            hsv.s = std::min(1.0f, hsv.s * 1.2f);
            hsv.v *= 0.42f;
            const auto rgb = kit::to_rgb(hsv);
            const auto byte = [](f32 channel) {
                return static_cast<u8>(std::round(channel * 255.0f));
            };
            return {byte(rgb.r), byte(rgb.g), byte(rgb.b), 255};
        }

        // Cut each piece before counting off dashes. A very near contour can extend far past the picture.
        struct volume_projection {
            const editor_camera &camera;
            const kit::rect &picture;
            const math::mat4 &clip;
            f32 scale;
            std::vector<volume_stroke> &lines;
            std::array<volume_pin, 4> &pins;
            usize &count;
            const volume_pin *held;
            bool twoD;
            bool &partial;
            bool primary = false;
            f32 opacity = 1.0f;
            f32 phase = 0.0f;
            math::vec2 low = math::vec2(std::numeric_limits<f32>::max());
            math::vec2 high = -low;

            void stroke(math::vec3 from, math::vec3 to, f32 strength, bool dashed = false) {
                if (lines.size() >= MAX_OVERLAY_LINES) {
                    partial = true;
                    return;
                }
                if (const auto cut = clip_segment(clip, from, to, picture)) {
                    lines.push_back({cut->from, cut->to, opacity * strength, phase, dashed, primary});
                    if (dashed) {
                        phase = std::fmod(phase + glm::distance(cut->from, cut->to), 8.0f * scale);
                    } else {
                        low = glm::min(low, glm::min(cut->from, cut->to));
                        high = glm::max(high, glm::max(cut->from, cut->to));
                    }
                }
            }

            [[nodiscard]] math::vec3 towards_eye(math::vec3 from) const {
                return camera.is_orthographic() ? -camera.forward() : camera.position() - from;
            }

            [[nodiscard]] bool large_enough() const {
                return high.x - low.x >= 48.0f * scale || high.y - low.y >= 48.0f * scale;
            }

            // The outer boundary is the convex hull of the eight corner spheres. A plane through the
            // eye supporting the farthest of them touches the exact rounded silhouette. Choose the
            // projection axis through the closest point so even a corner behind the camera is well defined.
            void contour(const renderer::post_process_shape &shape, f32 radius, bool dashed) {
                const auto basis = glm::transpose(shape.worldToBox);
                const auto local = shape.worldToBox * (camera.position() - shape.centre);
                const auto nearest = glm::clamp(local, -shape.halfSize, shape.halfSize);
                const auto toward = shape.centre + basis * nearest - camera.position();
                if (!camera.is_orthographic() && glm::dot(toward, toward) <= radius * radius) {
                    return;
                }
                const auto look = camera.is_orthographic() ? camera.forward() : glm::normalize(toward);
                const auto helper = std::abs(look.y) < 0.9f ? math::vec3(0, 1, 0) : math::vec3(1, 0, 0);
                const auto right = glm::normalize(glm::cross(look, helper));
                const auto up = glm::cross(right, look);
                std::array<math::vec3, 8> corners = {};
                const usize total = shape.radius > 0.0f ? 1 : 8;
                for (usize i = 0; i < total; ++i) {
                    const math::vec3 sign(i & 1u ? 1 : -1, i & 2u ? 1 : -1, i & 4u ? 1 : -1);
                    corners[i] = shape.centre + basis * (shape.halfSize * sign);
                }
                phase = 0.0f;
                math::vec3 first = {};
                math::vec3 last = {};
                constexpr usize SAMPLES = 96;
                for (usize i = 0; i < SAMPLES; ++i) {
                    const f32 angle = 2.0f * math::PI * static_cast<f32>(i) / static_cast<f32>(SAMPLES);
                    const auto tangent = right * std::cos(angle) + up * std::sin(angle);
                    f32 best = -std::numeric_limits<f32>::max();
                    math::vec3 centre = {};
                    for (usize j = 0; j < total; ++j) {
                        const auto v = corners[j] - camera.position();
                        const f32 x = glm::dot(tangent, v);
                        f32 reach = x;
                        if (!camera.is_orthographic()) {
                            const f32 z = glm::dot(look, v);
                            const f32 divisor = std::max(z * z - radius * radius, 1.0e-10f);
                            reach = (x * z + radius * std::sqrt(divisor + x * x)) / divisor;
                        }
                        if (reach > best) {
                            centre = corners[j];
                            best = reach;
                        }
                    }
                    const auto normal = camera.is_orthographic() ? tangent : glm::normalize(tangent - look * best);
                    const auto point = centre + normal * radius;
                    if (i == 0) {
                        first = point;
                    } else {
                        stroke(last, point, 1.0f, dashed);
                    }
                    last = point;
                }
                stroke(last, first, 1.0f, dashed);
            }

            [[nodiscard]] quad face(math::vec3 origin, math::vec3 u, math::vec3 v) const {
                quad result = {};
                const std::array corners{origin - u - v, origin + u - v, origin + u + v, origin - u + v};
                for (usize i = 0; i < corners.size(); ++i) {
                    const auto screen = project_to_picture(clip, corners[i], picture);
                    if (!screen) {
                        return {};
                    }
                    result[i] = *screen;
                }
                const auto a = result[1] - result[0];
                const auto b = result[3] - result[0];
                if (a.x * b.y < a.y * b.x) {
                    std::swap(result[1], result[3]);
                }
                return result;
            }

            void pin(volume_pin dot, math::vec3 origin, math::vec3 u, math::vec3 v) {
                const auto screen = project_to_picture(clip, origin, picture);
                if (!screen) {
                    return;
                }
                const auto p = clip * math::vec4(origin, 1.0f);
                const auto d = clip * math::vec4(dot.direction, 0.0f);
                const auto delta = (math::vec2(d) * p.w - math::vec2(p) * d.w) *
                  math::vec2(picture.width(), -picture.height());
                if (glm::dot(delta, delta) < 1.0e-6f) {
                    return;
                }
                dot.foot = *screen;
                dot.screen = dot.foot + glm::normalize(delta) * (26.0f * scale);
                if (!picture.contains(dot.screen)) {
                    return;
                }
                const f32 magnification = camera.projection_matrix(picture.width() / picture.height())[1][1];
                const f32 half = 14.0f * scale * p.w / (picture.height() * std::abs(magnification));
                dot.square = face(origin, u * half, v * half);
                pins[count++] = dot;
            }

            void sphere(const volume_target &volume, bool selected, bool inside) {
                const auto &shape = volume.shape;
                const f32 radius = shape.radius;
                if (!(radius > 0.0f)) {
                    return;
                }
                const auto axes = math::mat3(camera.world_from_view());
                const auto eye = towards_eye(shape.centre);
                // Rings around the world's axes give the ball its depth. In a flat view they would only cross it.
                const math::mat3 world(1.0f);
                for (i32 axis = 0; axis < 3 && !twoD; ++axis) {
                    const auto u = world[(axis + 1) % 3] * radius;
                    const auto v = world[(axis + 2) % 3] * radius;
                    auto last = u;
                    for (i32 i = 1; i <= 64; ++i) {
                        const f32 angle = math::PI * static_cast<f32>(i) / 32.0f;
                        const auto point = u * std::cos(angle) + v * std::sin(angle);
                        const bool front = glm::dot(point, eye) >= (camera.is_orthographic() ? 0.0f : radius * radius);
                        // From within the rings are all that is left of the ball, and none is behind another.
                        stroke(shape.centre + last, shape.centre + point, inside ? 1.0f : front ? 0.55f : 0.16f);
                        last = point;
                    }
                }
                if (inside) {
                    return;
                }
                contour(shape, radius, false);
                if (selected && shape.fadeDistance > 0.0f) {
                    contour(shape, radius + shape.fadeDistance, true);
                }
                if (!primary || !large_enough()) {
                    return;
                }
                const auto normal = [&](math::vec3 screen, f32 extent) {
                    if (camera.is_orthographic()) {
                        return screen;
                    }
                    const f32 depth = glm::dot(eye, axes[2]);
                    const f32 side = glm::dot(eye, screen);
                    const f32 squared = side * side + depth * depth;
                    const f32 arm = std::sqrt(std::max(0.0f, squared - extent * extent));
                    return math::safe_normalize(screen * (side * extent + depth * arm) +
                      axes[2] * (depth * extent - side * arm), screen);
                };
                volume_pin radial = {};
                radial.control = volume_control::RADIUS;
                radial.origin = shape.centre;
                radial.direction = normal(axes[0], radius);
                radial.value = volume.radius;
                radial.scale = radius / volume.radius;
                pin(radial, shape.centre + radial.direction * radius, axes[1], axes[2]);

                const auto upperLeft = glm::normalize(axes[1] - axes[0]);
                const auto outer = radius + shape.fadeDistance;
                const auto foot = shape.centre + normal(upperLeft, radius) * radius;
                const auto end = shape.centre + normal(upperLeft, outer) * outer;
                const auto from = project_to_picture(clip, foot, picture);
                const auto to = project_to_picture(clip, end, picture);
                if (from && to && picture.contains(*to)) {
                    auto &fade = pins[count++];
                    fade = {};
                    fade.direction = normal(upperLeft, outer);
                    fade.origin = foot;
                    fade.foot = *from;
                    fade.screen = *to;
                    fade.value = shape.fadeDistance;
                }
            }

            void box(const volume_target &volume, bool selected, bool inside) {
                const auto &shape = volume.shape;
                const auto basis = glm::transpose(shape.worldToBox);
                const auto localEye = shape.worldToBox * towards_eye(shape.centre);
                const auto half = shape.halfSize;
                const auto side_distance = [&](i32 axis, f32 sign) {
                    return sign * localEye[axis] - (camera.is_orthographic() ? 0.0f : half[axis]);
                };
                // Each edge joins two faces. It belongs to the silhouette when exactly one faces the eye.
                std::array<volume_pin, 12> candidates = {};
                usize edges = 0;
                for (i32 index = 0; index < 12; ++index) {
                    const i32 along = index / 4;
                    const i32 a = (along + 1) % 3;
                    const i32 b = (along + 2) % 3;
                    const f32 sa = (index & 1) != 0 ? 1.0f : -1.0f;
                    const f32 sb = (index & 2) != 0 ? 1.0f : -1.0f;
                    const auto u = basis[a] * sa;
                    const auto v = basis[b] * sb;
                    const auto middle = shape.centre + u * half[a] + v * half[b];
                    const auto extent = basis[along] * half[along];
                    const f32 x = side_distance(a, sa);
                    const f32 y = side_distance(b, sb);
                    stroke(middle - extent, middle + extent, x > 0.0f || y > 0.0f || inside ? 1.0f : 0.38f);
                    const bool fixed = held != nullptr && held->control == volume_control::FADE;
                    if (!primary || inside || (fixed ? index != held->side : (x > 0.0f) == (y > 0.0f))) {
                        continue;
                    }
                    // Tangency to the rounded edge in its cross-section. The hollow dot stays at its
                    // chosen midpoint when the camera moves to the other side during a drag.
                    const f32 distance = camera.is_orthographic() ? 0.0f : shape.fadeDistance;
                    // If the eye lies within the expanded face, this edge no longer supports the
                    // outer silhouette. Pick a different edge unless the user already holds this one.
                    if (!fixed && std::max(x, y) < distance) {
                        continue;
                    }
                    const f32 arm = std::sqrt(std::max(0.0f, x * x + y * y - distance * distance));
                    const auto outward = math::safe_normalize(
                      u * (x * distance + std::abs(y) * arm) + v * (y * distance + std::abs(x) * arm), u
                    );
                    const auto normal = fixed ? held->direction : outward;
                    const auto foot = project_to_picture(clip, middle, picture);
                    const auto dot = project_to_picture(clip, middle + normal * shape.fadeDistance, picture);
                    if (dot && foot && picture.contains(*dot)) {
                        auto &edge = candidates[edges++];
                        edge.origin = middle;
                        edge.direction = normal;
                        edge.side = index;
                        edge.foot = *foot;
                        edge.screen = *dot;
                        edge.value = shape.fadeDistance;
                    }
                }
                if (inside || !selected) {
                    return;
                }
                if (shape.fadeDistance > 0.0f) {
                    contour(shape, shape.fadeDistance, true);
                }
                if (!primary || !large_enough()) {
                    return;
                }
                const auto facing = glm::abs(shape.worldToBox * camera.forward());
                const i32 endOn = facing.x >= facing.y && facing.x >= facing.z ? 0 : (facing.y >= facing.z ? 1 : 2);
                for (i32 axis = 0; axis < 3; ++axis) {
                    volume_pin dot = {};
                    dot.control = static_cast<volume_control>(axis);
                    dot.scale = std::abs(volume.scale[axis]);
                    const bool fixed = held != nullptr && held->control == dot.control;
                    if (!(dot.scale > 0.0f) || (!fixed && ((twoD && axis == endOn) || facing[axis] > 0.9999f))) {
                        continue;
                    }
                    const i32 sign = volume.scale[axis] < 0.0f ? -1 : 1;
                    dot.side = fixed ? held->side : (localEye[axis] * static_cast<f32>(sign) < 0.0f ? -1 : 1);
                    dot.direction = basis[axis] * static_cast<f32>(dot.side * sign);
                    dot.origin = shape.centre;
                    dot.value = volume.size[axis];
                    const auto middle = shape.centre + dot.direction * half[axis];
                    const i32 a = (axis + 1) % 3;
                    const i32 b = (axis + 2) % 3;
                    dot.face = face(middle, basis[a] * half[a], basis[b] * half[b]);
                    pin(dot, middle, basis[a], basis[b]);
                }
                f32 best = -1.0f;
                usize chosen = 0;
                for (usize i = 0; i < edges; ++i) {
                    f32 nearest = std::numeric_limits<f32>::max();
                    for (usize j = 0; j < count; ++j) {
                        nearest = std::min(nearest, glm::distance(candidates[i].screen, pins[j].screen));
                    }
                    if (nearest > best) {
                        chosen = i;
                        best = nearest;
                    }
                }
                if (edges != 0 && (best >= 14.0f * scale || (held && held->control == volume_control::FADE))) {
                    pins[count++] = candidates[chosen];
                }
            }
        };

        constexpr theme_colour VOLUME_WHITE{255, 255, 255, 255};
    }

    bool volume_overlay::draw(
      editor_context &context, const kit::rect &picture, std::span<const volume_target> volumes,
      std::span<const core::uuid> selected, core::uuid primary, const volume_pin *held
    ) {
        const auto paint = kit::painter::window();
        const auto &camera = context.camera();
        const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
        const f32 scale = paint.tokens().scale;
        const auto clip = camera.projection_matrix(picture.width() / picture.height()) * camera.view_matrix();
        const bool sameGrip = !held ? !mHeld :
          mHeld && held->control == mHeld->control && held->side == mHeld->side && held->direction == mHeld->direction;
        if (!sameGrip || primary != mPrimary || picture != mPicture || mClip != clip || mScale != scale ||
          mTwoD != twoD || !std::ranges::equal(mShapes, volumes) || !std::ranges::equal(mSelection, selected)) {
            mClip = clip;
            mPicture = picture;
            mScale = scale;
            mTwoD = twoD;
            mPrimary = primary;
            mHeld = held ? std::optional(*held) : std::nullopt;
            mShapes.assign(volumes.begin(), volumes.end());
            mSelection.assign(selected.begin(), selected.end());
            mLines.clear();
            mCount = 0;
            mPartial = false;
            target.reset();
            for (const bool chosen : {true, false}) {
                for (const auto &volume : volumes) {
                    if (std::binary_search(selected.begin(), selected.end(), volume.guid) != chosen) {
                        continue;
                    }
                    if (mLines.size() >= MAX_OVERLAY_LINES) {
                        mPartial = true;
                        break;
                    }
                    volume_projection draw{
                      camera, picture, clip, scale, mLines, mPins, mCount, held, twoD, mPartial
                    };
                    draw.primary = chosen && volume.guid == primary;
                    draw.opacity = (chosen ? 1.0f : 0.35f) * (volume.active ? 1.0f : 0.5f);
                    // A flat view looks at the volume from outside, wherever its camera stands.
                    const bool inside = !twoD && renderer::region_weight(volume.shape, camera.position()) >= 1.0f;
                    if (volume.sphere) {
                        draw.sphere(volume, chosen, inside);
                    } else {
                        draw.box(volume, chosen, inside);
                    }
                    // Keep an existing drag alive if the shape shrinks below the press threshold.
                    if (draw.primary) {
                        target = volume;
                    }
                }
            }
        }
        for (const auto &line : mLines) {
            if (line.dashed) {
                paint.dashed_line(line.start, line.end, kit::colour_token::ACCENT,
                  4.0f * scale, 4.0f * scale, 1.2f * scale, line.phase);
            } else {
                auto ink = paint.tokens().colour(kit::colour_token::ACCENT);
                ink.a = static_cast<u8>(std::round(255.0f * line.strength));
                (void) kit::paint_shaded_line(paint, line.start, line.end, ink, ink, 1.5f * scale);
            }
        }
        return !mPartial;
    }

    const volume_pin *volume_overlay::hit(math::vec2 mouse, f32 maxDistance) const {
        const volume_pin *result = nullptr;
        for (usize i = 0; i < mCount; ++i) {
            const f32 distance = glm::distance(mPins[i].screen, mouse);
            if (distance <= maxDistance) {
                result = &mPins[i];
                maxDistance = distance;
            }
        }
        return result;
    }

    void volume_overlay::draw_pins(const volume_pin *hot) const {
        const auto paint = kit::painter::window();
        const auto accent = paint.tokens().colour(kit::colour_token::ACCENT);
        const auto border = pin_border(accent);
        const auto highlighted = [&](const volume_pin &pin) {
            return hot && hot->control == pin.control;
        };
        if (hot && hot->control == volume_control::FADE) {
            for (const auto &line : mLines) {
                if (line.primary && line.dashed) {
                    (void) kit::paint_shaded_line(
                      paint, line.start, line.end, VOLUME_WHITE, VOLUME_WHITE, 1.5f * mScale
                    );
                }
            }
        } else if (hot && hot->edits_box()) {
            for (usize i = 0; i < mCount; ++i) {
                const auto &dot = mPins[i];
                if (highlighted(dot) && dot.face[0] != dot.face[2]) {
                    auto fill = accent;
                    fill.a = 45;
                    paint.polygon(dot.face, fill, theme_colour{0, 0, 0, 0});
                }
            }
        }
        for (usize i = 0; i < mCount; ++i) {
            const auto &dot = mPins[i];
            const bool hollow = dot.control == volume_control::FADE;
            const auto colour = highlighted(dot) ? VOLUME_WHITE : accent;
            const auto rim = hollow ? colour : border;
            const auto fill = hollow ? border : colour;
            (void) kit::paint_shaded_line(paint, dot.foot, dot.screen, border, border, 4.0f * mScale);
            (void) kit::paint_shaded_line(paint, dot.foot, dot.screen, colour, colour, 1.6f * mScale);
            if (!hollow && dot.square[0] != dot.square[2]) {
                paint.polygon(dot.square, fill, border, 1.5f * mScale);
            }
            paint.dot(dot.screen, 12.0f * mScale, rim);
            paint.dot(dot.screen, (hollow ? 7.5f : 9.0f) * mScale, fill);
        }
    }
}

#endif
