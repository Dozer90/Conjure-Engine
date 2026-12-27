#include "editor/ui/light_handles.h"

#include "editor/core/scene_view_items.h"
#include "editor/ui/scene_overlays.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/enum_flags.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math/ray.h"
#include "conjure/ecs/world.h"
#include "conjure/platform/key.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    struct light_field {
        std::string_view label = {};
        std::string_view path = {};
        f32 object_shape::*member = nullptr;
        bool angle = false;
    };

    namespace {
        constexpr light_field RANGE_FIELD{"Range", "conjure.renderer.light.lightData.range", &object_shape::range};
        constexpr light_field INNER_RANGE{"Inner Range", "conjure.renderer.light.lightData.innerRange",
          &object_shape::innerRange};
        constexpr light_field OUTER_CONE{"Outer Cone", "conjure.renderer.light.lightData.outerConeRadians",
          &object_shape::outerRadians, true};
        constexpr light_field INNER_CONE{"Inner Cone", "conjure.renderer.light.lightData.innerConeRadians",
          &object_shape::innerRadians, true};

        struct handle {
            const light_field *field = nullptr;
            math::vec3 line = math::vec3(0.0f);   // positive travel, or the outward direction in the rim
            math::vec2 screen = math::vec2(0.0f);
        };

        // Screen direction of a world line at 'point'. Unlike projecting a metre along it this works
        // even if that metre would run through the eye.
        [[nodiscard]] math::vec2 direction_on_screen(
          const math::mat4 &clip, const math::vec3 &point, const math::vec3 &line, const math::vec2 &size
        ) {
            const math::vec4 at = clip * math::vec4(point, 1.0f);
            const math::vec4 step = clip * math::vec4(line, 0.0f);
            const math::vec2 delta = math::vec2(step) * at.w - math::vec2(at) * step.w;
            return math::safe_normalize(delta * math::vec2(size.x, -size.y), math::vec2(0.0f));
        }

        struct handle_list {
            std::array<handle, 12> dots = {};     // two sets of six on the spheres, or one tip and two rims of four
            usize count = 0;

            void gather(
              const shape_target &target,
              const math::mat4 &clip,
              const kit::rect &picture,
              const gizmo_controller &gizmo,
              f32 scale
            ) {
                const object_shape &shape = target.shape;
                const auto centre = gizmo.pivot_position();
                const auto pivot = centre ? project_to_picture(clip, *centre, picture) : std::nullopt;
                const auto add = [&](const light_field &field, const math::vec3 &line) {
                    const f32 value = shape.*field.member;
                    const math::vec3 offset = field.angle ?
                      (shape.forward * std::cos(value) + line * std::sin(value)) * shape.range : line * value;
                    auto screen = project_to_picture(clip, shape.position + offset, picture);
                    if (!screen) {
                        return;
                    }
                    if (&field == &INNER_RANGE && value == 0.0f) {
                        // Only the grab point moves away from the centre. The drag still starts at zero.
                        const math::vec2 away = direction_on_screen(clip, shape.position, line, picture.size());
                        if (glm::dot(away, away) == 0.0f) {
                            return;
                        }
                        *screen += away * (24.0f * scale);
                    }
                    if (!picture.contains(*screen) || (pivot && glm::distance(*screen, *pivot) < 18.0f * scale)) {
                        return;
                    }
                    dots[count++] = {&field, line, *screen};
                };
                switch (shape.kind) {
                    case object_shape_kind::SPHERE:
                        for (i32 axis = 0; axis < 3; ++axis) {
                            for (const math::vec3 &line : {target.axes[axis], -target.axes[axis]}) {
                                add(RANGE_FIELD, line);
                                add(INNER_RANGE, line);
                            }
                        }
                        break;
                    case object_shape_kind::CONE:
                        add(RANGE_FIELD, shape.forward);
                        for (i32 axis = 0; axis < 2; ++axis) {
                            for (const math::vec3 &line : {target.axes[axis], -target.axes[axis]}) {
                                add(OUTER_CONE, line);
                                add(INNER_CONE, line);
                            }
                        }
                        break;
                    default:
                        break;
                }
            }

            [[nodiscard]] const handle *hit(
              const math::vec2 &mouse, const std::optional<math::vec2> &centre, f32 scale
            ) const {
                f32 nearest = 7.0f * scale;
                const handle *result = nullptr;
                for (usize index = 0; index < count; ++index) {
                    const handle &dot = dots[index];
                    const f32 distance = glm::distance(mouse, dot.screen);
                    // At touching limits the two dots coincide. Grab their inner half to pull them apart
                    // from inside, or the outer half to move the outer limit.
                    const bool inside = centre && glm::dot(dot.screen - *centre, mouse - dot.screen) < 0.0f;
                    const bool inner = dot.field == &INNER_RANGE || dot.field == &INNER_CONE;
                    // At zero aperture the ring covers the tip. Keep its centre for Range and use the
                    // edge to reopen the ring. The first side wins a tie between sides of one ring.
                    const bool coversTip = result != nullptr && result->field == &RANGE_FIELD &&
                      dot.field->angle;
                    const bool changeRing = result != nullptr && inner && inside && result->field != dot.field;
                    if (distance < nearest || (distance == nearest &&
                      (coversTip ? distance > 3.0f * scale : changeRing))) {
                        nearest = distance;
                        result = &dot;
                    }
                }
                return result;
            }
        };

        [[nodiscard]] math::mat4 clip_from_world(const editor_camera &camera, const kit::rect &picture) {
            return camera.projection_matrix(picture.width() / picture.height()) * camera.view_matrix();
        }

        [[nodiscard]] std::optional<f32> coordinate(
          const math::ray &ray,
          const math::vec3 &origin,
          const math::vec3 &forward,
          const math::vec3 &line,
          bool angle,
          f32 range
        ) {
            if (angle) {
                const math::vec3 normal = glm::cross(forward, line);
                if (std::abs(glm::dot(normal, ray.direction)) > 0.001f) {
                    const auto point = ray_plane_point(ray, origin, normal);
                    if (point) {
                        const math::vec3 arm = *point - origin;
                        return std::atan2(glm::dot(arm, line), glm::dot(arm, forward));
                    }
                }
            }
            // Closest point on the drag line to the pointer ray. Seen edge-on, a cone's radial plane
            // has no unique intersection. The rim's distance down the beam is range * cos(angle).
            const math::vec3 axis = angle ? forward : line;
            const math::vec3 across = axis - ray.direction * glm::dot(axis, ray.direction);
            const f32 divisor = glm::dot(across, across);
            if (!(divisor > 1.0e-6f)) {
                return std::nullopt;
            }
            const f32 along = glm::dot(ray.origin - origin, across) / divisor;
            return angle ? std::acos(std::clamp(along / range, 0.0f, 1.0f)) : along;
        }

        [[nodiscard]] f32 constrained(
          const object_shape &shape, const light_field &field, const gizmo_controller &gizmo, f32 value
        ) {
            if (has_flag(kit::modifiers_held(), platform::key_modifier_flags::CONTROL)) {
                const f32 step = field.angle ? math::radians(gizmo.snap_rotate_degrees()) : gizmo.snap_translate();
                if (step > 0.0f) {
                    value = std::round(value / step) * step;
                }
            }
            if (&field == &INNER_RANGE) {
                return std::clamp(value, 0.0f, shape.range);
            }
            if (&field == &INNER_CONE) {
                return std::clamp(value, 0.0f, shape.outerRadians);
            }
            if (&field == &OUTER_CONE) {
                return std::clamp(value, std::clamp(shape.innerRadians, 0.0f, math::HALF_PI), math::HALF_PI);
            }
            return std::max(value, std::max(shape.innerRange, 0.001f));
        }

        void draw_value(
          const kit::painter &paint, const kit::rect &picture, math::vec2 mouse, const light_field &field, f32 value
        ) {
            std::array<char, 72> buffer = {};
            const f32 shown = field.angle ? math::degrees(value) : value;
            const int decimals = shown > 0.0f && shown < 0.05f ? 3 : 1;
            const auto result = std::format_to_n(
              buffer.data(), std::ssize(buffer), "{} {:.{}f}{}", field.label, shown, decimals, field.angle ? "°" : " m"
            );
            const std::string_view label(buffer.data(), static_cast<usize>(result.out - buffer.data()));
            const f32 scale = paint.tokens().scale;
            const math::vec2 padding = math::vec2(5.0f, 2.0f) * scale;
            const math::vec2 text = kit::require_kit().metrics().measure(kit::type_role::CAPTION, label);
            const math::vec2 size = text + 2.0f * padding;
            mouse += math::vec2(14.0f * scale);
            const math::vec2 corner = glm::max(picture.min, glm::min(mouse, picture.max - size));
            paint.fill(kit::rect::at(corner, size), kit::colour_token::MENU, 3.0f * scale);
            (void) paint.text(kit::type_role::CAPTION, corner + padding, kit::colour_token::BODY_TEXT, label);
        }
    }

    bool light_handles::apply(editor_context &context, f32 value) {
        drag &held = *mDrag;
        if (held.transaction) {
            const undo_entry *open = context.undo().transaction_of(0);
            if (open == nullptr || open->label != held.field->label) {
                return false;
            }
        }
        if (value == held.last) {
            return true;
        }
        const edit_origin_scope gizmoEdits(context.play(), edit_origin::GIZMO);
        const bool first = !held.transaction;
        if (first) {
            // Open on the first change. Clicking a dot neither edits the scene nor consumes an Undo step.
            if (context.undo().has_transaction(0) || !support::run_command(
              context, "editor.begin_transaction", core::json::object({{"label", held.field->label}})
            ).has_value()) {
                return false;
            }
            held.transaction = true;
            held.wasDirty = context.scene_dirty();
            held.expectedRevision = context.revision();
            held.expectedEdits = context.scene_edits();
            ++mSession;
        } else if (context.scene_edits() != held.expectedEdits) {
            // Another edit may have arrived after the Scene walk. Never write over it on Escape.
            const auto current = support::run_command(context, "component.get", core::json::object({
              {"entity", held.guid.to_string()}, {"path", held.field->path}
            }));
            const f32 expected = held.last == held.initial ? held.original : held.last;
            if (!current.has_value() || !current.value().root()["value"].is_number() ||
              current.value().root()["value"].as_f32() != expected) {
                return false;
            }
        }
        // The outline caps a cone at half pi. Restore the authored number even at that limit.
        const f32 written = value == held.initial ? held.original : value;
        auto args = core::json::object({
          {"entity", held.guid.to_string()}, {"path", held.field->path}, {"value", written}
        });
        const auto result = support::run_command(context, "component.set", std::move(args), mSession);
        if (!result.has_value()) {
            return false;
        }
        if (first) {
            held.original = result.value().root()["previous"].as_f32(held.initial);
        }
        // Count only our own successful writes. Never adopt a later edit's or save's revision.
        ++held.expectedRevision;
        ++held.expectedEdits;
        held.last = value;
        return true;
    }

    bool light_handles::is_over(
      editor_context &context,
      const shape_target &target,
      const kit::rect &picture,
      const gizmo_controller &gizmo
    ) const {
        const auto mouse = kit::mouse_position();
        if (!mouse || !picture.contains(*mouse)) {
            return false;
        }
        const f32 scale = kit::require_kit().tokens().scale;
        const math::mat4 view = clip_from_world(context.camera(), picture);
        handle_list handles = {};
        handles.gather(target, view, picture, gizmo, scale);
        return handles.hit(*mouse, project_to_picture(view, target.shape.position, picture), scale) != nullptr;
    }

    void light_handles::end_drag(editor_context &context) {
        if (mDrag && mDrag->transaction) {
            // A scene change can already have cleared the history and its open transactions.
            const undo_entry *open = context.undo().transaction_of(0);
            if (open != nullptr && open->label == mDrag->field->label) {
                if (mDrag->last == mDrag->initial && mDrag->moment == context.moment()) {
                    // Do this before closing. Even a no-op step would otherwise evict the redo tail.
                    // In Play the live edits were attributed to Gizmo but recording was frozen.
                    const bool restored = context.undo().frozen() ? open->undo.empty() && open->redo.empty() :
                      context.undo().discard_restored_step(0, mSession);
                    if (restored && !mDrag->wasDirty && context.revision() == mDrag->expectedRevision &&
                      context.scene_edits() == mDrag->expectedEdits) {
                        context.set_scene_dirty(false);
                    }
                }
                support::fire_command(context, "editor.end_transaction", core::json::document::object());
            }
        }
        mDrag.reset();
    }

    bool light_handles::draw(
      editor_context &context,
      const shape_target &target,
      const kit::rect &picture,
      const gizmo_controller &gizmo,
      const theme_colour &ink,
      bool canPress
    ) {
        const object_shape &shape = target.shape;
        const bool held = mDrag.has_value();
        const auto mouse = kit::mouse_position();
        const bool released = kit::mouse_released(kit::mouse_button::LEFT);
        if (!context.has_scene() || context.selection().primary() != shape.guid ||
          context.scene().find_guid(shape.guid) != target.entity ||
          !context.world().has_raw(target.entity, target.component) || picture.empty() ||
          (mDrag && (mDrag->moment != context.moment() || mDrag->entity != target.entity ||
            mDrag->guid != shape.guid || mDrag->kind != shape.kind || mDrag->last != shape.*mDrag->field->member ||
            !mouse || kit::application_focus_lost() || kit::any_popup_open() ||
            (!released && !kit::mouse_down(kit::mouse_button::LEFT))))) {
            end_drag(context);
            return held;
        }

        const kit::painter paint = kit::painter::window();
        const kit::clip_scope clip(paint, picture);
        const f32 scale = paint.tokens().scale;
        const editor_camera &camera = context.camera();
        const f32 aspect = picture.width() / picture.height();
        const math::mat4 view = clip_from_world(camera, picture);
        handle_list handles = {};
        handles.gather(target, view, picture, gizmo, scale);
        const handle *hot = canPress && mouse && !held ?
          handles.hit(*mouse, project_to_picture(view, shape.position, picture), scale) : nullptr;
        for (usize index = 0; index < handles.count; ++index) {
            const handle &dot = handles.dots[index];
            const bool selected = hot == &dot || (mDrag && mDrag->field == dot.field && mDrag->line == dot.line);
            const f32 size = scale * (selected ? 14.0f : 10.0f);
            paint.dot(dot.screen, size, theme_colour{16, 16, 16, 255});
            paint.dot(dot.screen, size - 4.0f * scale, ink);
        }
        if (!mouse || (!held && (hot == nullptr || !kit::mouse_clicked(kit::mouse_button::LEFT)))) {
            return false;
        }
        const auto ray = camera.screen_ray((*mouse - picture.min) / picture.size(), aspect);
        if (!held) {
            const auto at = coordinate(ray, shape.position, shape.forward, hot->line, hot->field->angle, shape.range);
            if (at && std::isfinite(*at) && !context.undo().has_transaction(0)) {
                const f32 initial = shape.*hot->field->member;
                mDrag = drag{
                  context.moment(), shape.guid, target.entity, shape.kind, hot->field, hot->line, shape.position,
                  shape.forward, shape.range, initial, initial, *at
                };
                kit::focus_window();
            }
        } else if (kit::key_pressed(platform::key::ESCAPE)) {
            (void) apply(context, mDrag->initial);
            end_drag(context);
        } else {
            const drag &active = *mDrag;
            const auto at = coordinate(
              ray, active.origin, active.forward, active.line, active.field->angle, active.range
            );
            if (at && (active.transaction || *at != active.grab)) {
                const f32 value = *at == active.grab ? active.initial :
                  constrained(shape, *active.field, gizmo, active.initial + (*at - active.grab));
                if (std::isfinite(value) && !apply(context, value)) {
                    end_drag(context);
                }
            }
        }
        if (mDrag) {
            draw_value(paint, picture, *mouse, *mDrag->field, mDrag->last);
            if (released) {
                end_drag(context);
            }
        }
        return true;
    }
}
