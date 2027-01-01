#include "editor/ui/light_handles.h"

#include "editor/core/commands/command_support.h"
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

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <optional>
#include <span>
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
        // Drafts have their own opening token and revision. Only the level changes Play state
        // or counts edits separately from other commands.
        [[nodiscard]] scene_moment play_moment(const editor_context &context) {
            return context.editing_prefab() ? scene_moment{} : context.moment();
        }

        [[nodiscard]] u64 edit_count(const editor_context &context) {
            return context.editing_prefab() ? context.revision() : context.scene_edits();
        }

        constexpr light_field SUN_TURN{"Sun elevation", "transform.rotation", nullptr, true};
        constexpr light_field RANGE_FIELD{"Range", "conjure.renderer.light.lightData.range", &object_shape::range};
        constexpr light_field INNER_RANGE{"Inner Range", "conjure.renderer.light.lightData.innerRange",
          &object_shape::innerRange};
        constexpr light_field OUTER_CONE{"Outer Cone", "conjure.renderer.light.lightData.outerConeRadians",
          &object_shape::outerRadians, true};
        constexpr light_field INNER_CONE{"Inner Cone", "conjure.renderer.light.lightData.innerConeRadians",
          &object_shape::innerRadians, true};

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        constexpr std::array<light_field, 5> VOLUME_FIELDS = {{
            {"Size X", "conjure.renderer.post_process_volume.size"},
            {"Size Y", "conjure.renderer.post_process_volume.size"},
            {"Size Z", "conjure.renderer.post_process_volume.size"},
            {"Radius", "conjure.renderer.post_process_volume.radius"},
            {"Fade", "conjure.renderer.post_process_volume.fadeDistance"},
        }};
#endif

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

        // One dot for each number the shape shows: a sphere or a rim is the same radius all the way round.
        struct handle_list {
            std::array<handle, 3> dots = {};
            usize count = 0;

            void gather(
              const shape_target &target,
              const editor_camera &camera,
              const kit::rect &picture,
              const gizmo_controller &gizmo,
              f32 scale,
              const light_field *heldField,
              const math::vec3 &heldLine
            ) {
                const object_shape &shape = target.shape;
                const f32 aspect = picture.width() / picture.height();
                const math::mat4 clip = camera.projection_matrix(aspect) * camera.view_matrix();
                if (shape.kind == object_shape_kind::DIRECTION) {
                    // Only a Skylight supplies a directional handle. When seen end-on, keep the
                    // dot outside the icon rather than hiding it underneath the transform gizmo.
                    const f32 length = LIGHT_ARROW_LENGTH * overlay_pixel_size(
                      clip, shape.position, picture.height(), scale
                    );
                    const auto start = project_to_picture(clip, shape.position, picture);
                    auto tip = project_to_picture(clip, shape.position + length * shape.forward, picture);
                    if (start && tip) {
                        const f32 gap = 24.0f * scale;
                        if (glm::distance(*tip, *start) < gap) {
                            *tip = *start + gap * math::safe_normalize(*tip - *start, math::vec2(0.0f, -1.0f));
                        }
                        if (picture.contains(*tip)) {
                            dots[count++] = {&SUN_TURN, shape.forward, *tip};
                        }
                    }
                    return;
                }
                const auto centre = gizmo.pivot_position();
                const auto pivot = centre ? project_to_picture(clip, *centre, picture) : std::nullopt;
                const math::vec2 middle = project_to_picture(clip, shape.position, picture).value_or(picture.centre());
                const math::vec3 look = camera.screen_ray((middle - picture.min) / picture.size(), aspect).direction;

                const auto place = [&](const light_field &field, const math::vec3 &line) -> std::optional<math::vec2> {
                    const f32 value = shape.*field.member;
                    const math::vec3 foot = field.angle ?
                      shape.position + shape.forward * (std::cos(value) * shape.range) : shape.position;
                    const f32 reach = field.angle ? std::sin(value) * shape.range : value;
                    auto screen = project_to_picture(clip, foot + line * reach, picture);
                    if (!screen) {
                        return std::nullopt;
                    }
                    // A small inner range lies under the icon, a small rim under the tip's dot. Only the grab
                    // point moves out: the drag still starts at the stored value.
                    const auto from = project_to_picture(clip, foot, picture);
                    const f32 gap = (field.angle ? 16.0f : 24.0f) * scale;
                    if (&field != &RANGE_FIELD && from && glm::distance(*screen, *from) < gap) {
                        const auto limit = project_to_picture(clip, foot + line * shape.range, picture);
                        const math::vec2 away = direction_on_screen(clip, foot, line, picture.size());
                        if (glm::dot(away, away) == 0.0f || (limit && glm::distance(*limit, *from) < gap)) {
                            return std::nullopt;
                        }
                        *screen = *from + away * gap;
                    }
                    if (!picture.contains(*screen) || (pivot && glm::distance(*screen, *pivot) < 18.0f * scale)) {
                        return std::nullopt;
                    }
                    return screen;
                };

                // The first line seen well enough from the side wins, so the dot keeps its place while the
                // camera moves a little. A line that points at the eye would put the dot on the centre.
                const auto add = [&](
                  const light_field &field, std::span<const math::vec3> lines, const math::vec3 &taken
                ) {
                    handle best = {};
                    f32 bestSide = 0.0f;
                    if (&field == heldField) {
                        lines = std::span(&heldLine, 1);
                    }
                    for (const math::vec3 &line : lines) {
                        const f32 side = std::min(glm::length(glm::cross(line, look)), 0.6f);
                        if (line == taken || (side <= bestSide && &field != heldField)) {
                            continue;
                        }
                        if (const auto screen = place(field, line)) {
                            best = {&field, line, *screen};
                            bestSide = side;
                        }
                    }
                    if (best.field != nullptr) {
                        dots[count++] = best;
                    }
                    return best.line;
                };

                const math::vec3 x = target.axes[0];
                const math::vec3 y = target.axes[1];
                const math::vec3 z = target.axes[2];
                if (shape.kind == object_shape_kind::SPHERE) {
                    // Between the axes, clear of the transform gizmo's arrows.
                    std::array<math::vec3, 12> lines = {
                      x + y, y - x, y + z, y - z, x + z, x - z, -x - y, x - y, -y - z, z - y, -x - z, z - x
                    };
                    for (math::vec3 &line : lines) {
                        line = math::safe_normalize(line, math::vec3(0.0f));
                    }
                    const math::vec3 taken = add(RANGE_FIELD, lines, math::vec3(0.0f));
                    (void) add(INNER_RANGE, lines, taken);
                } else if (shape.kind == object_shape_kind::CONE) {
                    // Where the lines down the cone's side meet its rims.
                    const std::array lines = {x, -x, y, -y};
                    (void) add(RANGE_FIELD, std::span(&shape.forward, 1), math::vec3(0.0f));
                    const math::vec3 taken = add(OUTER_CONE, lines, math::vec3(0.0f));
                    (void) add(INNER_CONE, lines, taken);
                }
            }

            [[nodiscard]] const handle *hit(const math::vec2 &mouse, f32 scale) const {
                f32 nearest = 7.0f * scale;
                const handle *result = nullptr;
                for (usize index = 0; index < count; ++index) {
                    const f32 distance = glm::distance(mouse, dots[index].screen);
                    if (distance < nearest) {
                        nearest = distance;
                        result = &dots[index];
                    }
                }
                return result;
            }
        };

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
          const object_shape *shape, const light_field &field, const gizmo_controller &gizmo, f32 value,
          const volume_pin *pin
        ) {
            if (has_flag(kit::modifiers_held(), platform::key_modifier_flags::CONTROL)) {
                const f32 step = field.angle ? math::radians(gizmo.snap_rotate_degrees()) : gizmo.snap_translate();
                if (step > 0.0f) {
                    value = std::round(value / step) * step;
                }
            }
            if (pin != nullptr) {
                return std::max(value, pin->control == volume_control::FADE ? 0.0f : 0.01f);
            }
            if (&field == &INNER_RANGE) {
                return std::clamp(value, 0.0f, shape->range);
            }
            if (&field == &INNER_CONE) {
                return std::clamp(value, 0.0f, shape->outerRadians);
            }
            if (&field == &OUTER_CONE) {
                return std::clamp(value, std::clamp(shape->innerRadians, 0.0f, math::HALF_PI), math::HALF_PI);
            }
            return std::max(value, std::max(shape->innerRange, 0.001f));
        }

        [[nodiscard]] f32 sun_elevation(const math::vec3 &direction) {
            return std::asin(std::clamp(-direction.y, -1.0f, 1.0f));
        }

        // Turn around world up and tilt in the vertical plane of the ray. Start from the
        // original orientation every time so returning to the grab point is exact.
        [[nodiscard]] math::quat turned_sun(
          const skylight_pose &pose, const math::vec3 &direction, math::vec2 movement, f32 scale, f32 snap
        ) {
            auto angles = movement / (LIGHT_ARROW_LENGTH * scale);
            if (snap > 0.0f && has_flag(kit::modifiers_held(), platform::key_modifier_flags::CONTROL)) {
                angles = glm::round(angles / snap) * snap;
            }
            if (angles == math::vec2(0.0f)) {
                return pose.local;
            }
            const math::vec3 up(0.0f, 1.0f, 0.0f);
            const auto across = math::safe_normalize(glm::cross(up, direction), math::vec3(1.0f, 0.0f, 0.0f));
            const auto turn = glm::angleAxis(angles.x, up) * glm::angleAxis(angles.y, across);
            return glm::normalize(glm::conjugate(pose.parentRotation) * turn * pose.parentRotation * pose.local);
        }

        void draw_value(
          const kit::painter &paint, const kit::rect &picture, math::vec2 mouse, const light_field &field, f32 value
        ) {
            std::array<char, 72> buffer = {};
            const f32 shown = field.angle ? math::degrees(value) : value;
            const int decimals = shown > 0.0f && shown < 0.05f ? 3 : 1;
            const auto result = field.member == nullptr && !field.angle ?
              std::format_to_n(buffer.data(), std::ssize(buffer), "{}: {:.4g}", field.label, shown) :
              std::format_to_n(
                buffer.data(), std::ssize(buffer), "{} {:.{}f}{}", field.label, shown, decimals,
                field.angle ? "°" : " m"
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

    math::vec3 light_handles::drag::box_size(f32 value) const {
        auto result = size;
        result[static_cast<i32>(pin->control)] = value;
        return result;
    }

    math::vec3 light_handles::drag::box_offset(f32 value) const {
        auto result = offset;
        result[static_cast<i32>(pin->control)] += (value - initial) * 0.5f * static_cast<f32>(pin->side);
        return result;
    }

    bool light_handles::matches(editor_context &context, const shape_target *light, bool showVolume) const {
        const drag &held = *mDrag;
        if (held.document != context.scene_token() || held.moment != play_moment(context) ||
          held.guid != context.selection().primary() ||
          context.scene().find_guid(held.guid) != held.entity ||
          !context.world().has_raw(held.entity, held.component)) {
            return false;
        }
        if (held.sun) {
            const auto pose = sun_pose(context.world(), held.entity);
            return light != nullptr && light->entity == held.entity && light->component == held.component &&
              light->shape.kind == held.kind && light->shape.guid == held.guid &&
              pose && pose->parent == held.sun->initial.parent &&
              pose->parentRotation == held.sun->initial.parentRotation && pose->local == held.sun->last;
        }
        if (!held.pin) {
            return light != nullptr && light->entity == held.entity && light->shape.kind == held.kind &&
              light->shape.*held.field->member == held.last;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!showVolume || !volumes.target || volumes.target->entity != held.entity ||
          volumes.target->scale != held.scale) {
            return false;
        }
        // An intervening command can change either vector after the cached Scene walk. Reacquire
        // the component, including on Escape, before replacing any of its members.
        const auto &world = context.world();
        const auto *data = static_cast<const renderer::post_process_volume_component *>(
          world.get_raw(held.entity, held.component)
        );
        if (!data || (data->shape == renderer::volume_shape::SPHERE) != held.sphere) {
            return false;
        }
        if (held.pin->edits_box()) {
            return data->size == held.box_size(held.last) && data->offset == held.box_offset(held.last);
        }
        return (held.pin->control == volume_control::RADIUS ? data->radius : data->fadeDistance) == held.last;
#else
        (void) showVolume;
        return false;
#endif
    }

    bool light_handles::apply(editor_context &context, f32 value, const math::quat *rotation) {
        drag &held = *mDrag;
        if (held.transaction) {
            const undo_entry *open = context.undo().transaction_of(0);
            if (open == nullptr || open->label != held.field->label) {
                return false;
            }
        }
        if ((rotation != nullptr) != held.sun.has_value()) {
            return false;
        }
        if (rotation ? *rotation == held.sun->last : value == held.last) {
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
            held.expectedEdits = edit_count(context);
            ++mSession;
        } else if (!held.pin && !held.sun && edit_count(context) != held.expectedEdits) {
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
        if (rotation) {
            const auto result = support::run_command(context, "component.set", core::json::object({
              {"entity", held.guid.to_string()}, {"path", held.field->path},
              {"value", editor::support::quat_json(*rotation)}
            }), mSession);
            if (!result.has_value()) {
                return false;
            }
            const auto stored = editor::support::read_rotation(result.value().root()["rotation"], "rotation", true);
            if (!stored.has_value()) {
                return false;
            }
            held.sun->last = stored.value();
        } else if (held.pin && held.pin->edits_box()) {
            // Always include both fields. One coalesced command retains their first inverse, even
            // when only one value changed by enough to round to a different float this frame.
            const auto entity = held.guid.to_string();
            auto sets = core::json::document::array();
            sets.push_back(core::json::object({
              {"entity", entity}, {"path", held.field->path},
              {"value", editor::support::vec3_json(held.box_size(value))}
            }));
            sets.push_back(core::json::object({
              {"entity", entity}, {"path", "conjure.renderer.post_process_volume.offset"},
              {"value", editor::support::vec3_json(held.box_offset(value))}
            }));
            if (!support::run_command(context, "component.set_many", core::json::object({{"sets", sets}}),
              mSession).has_value()) {
                return false;
            }
        } else {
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
        handle_list handles = {};
        handles.gather(target, context.camera(), picture, gizmo, scale, nullptr, math::vec3(0.0f));
        return handles.hit(*mouse, scale) != nullptr;
    }

    void light_handles::end_drag(editor_context &context) {
        if (mDrag && mDrag->transaction && mDrag->document == context.scene_token()) {
            // A scene change can already have cleared the history and its open transactions.
            const undo_entry *open = context.undo().transaction_of(0);
            if (open != nullptr && open->label == mDrag->field->label) {
                const bool atStart = mDrag->sun ? mDrag->sun->last == mDrag->sun->initial.local :
                  mDrag->last == mDrag->initial;
                if (atStart && mDrag->moment == play_moment(context)) {
                    // Do this before closing. Even a no-op step would otherwise evict the redo tail.
                    // In Play the live edits were attributed to Gizmo but recording was frozen.
                    const bool restored = context.undo().frozen() ? open->undo.empty() && open->redo.empty() :
                      context.undo().discard_restored_step(0, mSession);
                    if (restored && !mDrag->wasDirty && context.revision() == mDrag->expectedRevision &&
                      edit_count(context) == mDrag->expectedEdits) {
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
      const shape_target *target,
      bool showVolume,
      const kit::rect &picture,
      const gizmo_controller &gizmo,
      const theme_colour &ink,
      bool canPress
    ) {
        const bool held = mDrag.has_value();
        const auto mouse = kit::mouse_position();
        const bool released = kit::mouse_released(kit::mouse_button::LEFT);
        if (!context.has_scene() || picture.empty() ||
          (mDrag && (!matches(context, target, showVolume) || !mouse || kit::application_focus_lost() ||
            kit::any_popup_open() || (!released && !kit::mouse_down(kit::mouse_button::LEFT))))) {
            end_drag(context);
            return held;
        }
        const auto valid = [&](core::uuid guid, ecs::entity entity, ecs::component_id component) {
            return context.selection().primary() == guid && context.scene().find_guid(guid) == entity &&
              context.world().has_raw(entity, component);
        };
        const kit::painter paint = kit::painter::window();
        const kit::clip_scope clip(paint, picture);
        const f32 scale = paint.tokens().scale;
        const editor_camera &camera = context.camera();
        const f32 aspect = picture.width() / picture.height();
        handle_list handles = {};
        if (target && valid(target->shape.guid, target->entity, target->component)) {
            handles.gather(
              *target, camera, picture, gizmo, scale, held ? mDrag->field : nullptr,
              held ? mDrag->line : math::vec3(0.0f)
            );
        }
        const bool hover = canPress && mouse && !held;
        const handle *hot = hover ? handles.hit(*mouse, scale) : nullptr;
        const volume_pin *pin = nullptr;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto &volume = volumes.target;
        showVolume = showVolume && volume && valid(volume->guid, volume->entity, volume->component);
        if (showVolume && hover) {
            pin = volumes.hit(*mouse, hot ? glm::distance(hot->screen, *mouse) : 7.0f * scale);
            if (pin) {
                hot = nullptr;
            }
        }
#endif
        for (usize index = 0; index < handles.count; ++index) {
            const handle &dot = handles.dots[index];
            const bool selected = hot == &dot || (mDrag && mDrag->field == dot.field);
            const f32 size = scale * (selected ? 14.0f : 10.0f);
            paint.dot(dot.screen, size, theme_colour{16, 16, 16, 255});
            paint.dot(dot.screen, size - 4.0f * scale, ink);
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (showVolume) {
            volumes.draw_pins(held ? held_pin() : pin);
            if (pin && !kit::mouse_clicked(kit::mouse_button::LEFT)) {
                draw_value(paint, picture, *mouse, VOLUME_FIELDS[static_cast<usize>(pin->control)], pin->value);
            }
        }
#endif
        if (hot && hot->field == &SUN_TURN && !kit::mouse_clicked(kit::mouse_button::LEFT)) {
            kit::show_tooltip("Drag sideways to turn the sun or up and down to tilt it. Hold Ctrl to snap.");
        }
        if (!mouse || (!held && ((!hot && !pin) || !kit::mouse_clicked(kit::mouse_button::LEFT)))) {
            return false;
        }
        const auto ray = camera.screen_ray((*mouse - picture.min) / picture.size(), aspect);
        if (!held) {
            drag start = {};
            start.document = context.scene_token();
            start.moment = play_moment(context);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (pin) {
                start.guid = volume->guid;
                start.entity = volume->entity;
                start.component = volume->component;
                start.field = &VOLUME_FIELDS[static_cast<usize>(pin->control)];
                start.line = pin->direction;
                start.origin = pin->origin;
                start.initial = pin->value;
                start.pin = *pin;
                start.size = volume->size;
                start.offset = volume->offset;
                start.scale = volume->scale;
                start.sphere = volume->sphere;
            }
#endif
            if (hot) {
                const auto &shape = target->shape;
                start.guid = shape.guid;
                start.entity = target->entity;
                start.component = target->component;
                start.kind = shape.kind;
                start.field = hot->field;
                start.line = hot->line;
                start.origin = shape.position;
                start.forward = shape.forward;
                start.range = shape.range;
                if (hot->field == &SUN_TURN) {
                    const auto pose = sun_pose(context.world(), start.entity);
                    if (!pose) {
                        return true;
                    }
                    start.sun = sun_drag{*pose, pose->local, *mouse};
                    start.initial = sun_elevation(shape.forward);
                } else {
                    start.initial = shape.*hot->field->member;
                }
            }
            const auto at = start.sun ? std::optional(0.0f) :
              coordinate(ray, start.origin, start.forward, start.line, start.field->angle, start.range);
            if (at && std::isfinite(*at) && !context.undo().has_transaction(0)) {
                start.grab = *at;
                start.last = start.initial;
                mDrag = start;
                kit::focus_window();
            }
        } else if (kit::key_pressed(platform::key::ESCAPE)) {
            (void) apply(context, mDrag->initial, mDrag->sun ? &mDrag->sun->initial.local : nullptr);
            end_drag(context);
        } else if (mDrag->sun) {
            const auto &sun = *mDrag->sun;
            const auto turn = turned_sun(
              sun.initial, mDrag->forward, *mouse - sun.mouse, scale, math::radians(gizmo.snap_rotate_degrees())
            );
            const auto direction = sun.initial.parentRotation * turn * math::vec3(0.0f, -1.0f, 0.0f);
            if (!apply(context, sun_elevation(direction), &turn)) {
                end_drag(context);
            }
        } else {
            const drag &active = *mDrag;
            const auto at = coordinate(
              ray, active.origin, active.forward, active.line, active.field->angle, active.range
            );
            if (at && (active.transaction || *at != active.grab)) {
                const auto *grip = active.pin ? &*active.pin : nullptr;
                const f32 change = (*at - active.grab) / (grip ? grip->scale : 1.0f);
                const f32 value = *at == active.grab ? active.initial :
                  constrained(target ? &target->shape : nullptr, *active.field, gizmo, active.initial + change, grip);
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
