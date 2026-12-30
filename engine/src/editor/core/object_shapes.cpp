#include "editor/core/object_shapes.h"

#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace conjure::editor {

    namespace {
        constexpr u32 MIN_CIRCLE_SEGMENTS = 8;
        constexpr u32 MAX_CIRCLE_SEGMENTS = 64;

        // Two unit vectors across 'axis' and each other.
        struct plane_axes {
            math::vec3 x = math::vec3(1.0f, 0.0f, 0.0f);
            math::vec3 y = math::vec3(0.0f, 0.0f, 1.0f);
        };

        [[nodiscard]] plane_axes across(const math::vec3 &axis) noexcept {
            const bool upright = std::abs(axis.y) > 0.99f;
            const math::vec3 other = upright ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f);
            plane_axes axes = {};
            axes.x = glm::normalize(glm::cross(other, axis));
            axes.y = glm::cross(axis, axes.x);
            return axes;
        }

        // Enough that no segment leaves the circle by more than a quarter of a pixel, so a scene of many distant
        // lights spends few lines on each.
        [[nodiscard]] u32 circle_segments(f32 pixels) noexcept {
            const f32 bend = std::acos(1.0f - 0.25f / std::max(pixels, 1.0f));
            const f32 wanted = std::ceil(std::numbers::pi_v<f32> / std::max(bend, 0.01f));
            return static_cast<u32>(
              std::clamp(wanted, static_cast<f32>(MIN_CIRCLE_SEGMENTS), static_cast<f32>(MAX_CIRCLE_SEGMENTS))
            );
        }

        // A turn of 'radians' from x towards y around 'centre', from 'start'.
        [[nodiscard]] bool emit_arc(
          const math::vec3 &centre,
          const plane_axes &axes,
          f32 radius,
          f32 start,
          f32 radians,
          overlay_mark mark,
          overlay_line_sink &sink
        ) {
            const auto at = [&](f32 angle) {
                return centre + (axes.x * std::cos(angle) + axes.y * std::sin(angle)) * radius;
            };
            const f32 share = std::abs(radians) / math::TWO_PI;
            const f32 whole = static_cast<f32>(circle_segments(radius / std::max(sink.pixel_size(centre), 1.0e-6f)));
            // An even number, so an arc has a point at its middle: a spot light's cap ends at its range.
            const u32 segments = 2u * std::max(1u, static_cast<u32>(std::ceil(whole * share * 0.5f)));
            math::vec3 from = at(start);
            for (u32 segment = 1; segment <= segments; ++segment) {
                const f32 done = static_cast<f32>(segment) / static_cast<f32>(segments);
                const math::vec3 to = at(start + radians * done);
                if (!sink.line(from, to, mark)) {
                    return false;
                }
                from = to;
            }
            return true;
        }

        // The box of a disc of 'radius' across 'axis'.
        void include_disc(math::aabb &box, const math::vec3 &centre, const math::vec3 &axis, f32 radius) noexcept {
            const math::vec3 reach = radius * glm::sqrt(glm::max(math::vec3(1.0f) - axis * axis, math::vec3(0.0f)));
            box.expand(centre - reach);
            box.expand(centre + reach);
        }

        [[nodiscard]] bool emit_direction(const object_shape &shape, overlay_line_sink &sink) {
            const f32 length = LIGHT_ARROW_LENGTH * sink.pixel_size(shape.position);
            if (!(length > 0.0f) || !std::isfinite(length)) {
                return true;
            }
            const f32 head = length * 0.16f;
            const math::vec3 tip = shape.position + shape.forward * length;
            math::aabb box = {};
            box.expand(shape.position);
            include_disc(box, tip, shape.forward, head);
            if (!sink.sees(box)) {
                return true;
            }
            if (!sink.line(shape.position, tip, overlay_mark::OBJECT)) {
                return false;
            }
            // Four barbs, so the head shows from every side.
            const plane_axes axes = across(shape.forward);
            const math::vec3 back = tip - shape.forward * head;
            for (const math::vec3 &side : {axes.x, axes.y, -axes.x, -axes.y}) {
                if (!sink.line(back + side * (head * 0.5f), tip, overlay_mark::OBJECT)) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool emit_reach(
          const object_shape &shape, bool selected, overlay_line_sink &sink, const math::mat3 &frame
        ) {
            if (!sink.sees(math::aabb::from_center_extents(shape.position, math::vec3(shape.range)))) {
                return true;
            }
            const math::vec3 x = frame[0];
            const math::vec3 y = frame[1];
            const math::vec3 z = frame[2];
            for (const plane_axes &axes : {plane_axes{x, y}, plane_axes{y, z}, plane_axes{z, x}}) {
                if (!emit_arc(
                  shape.position, axes, shape.range, 0.0f, math::TWO_PI, overlay_mark::OBJECT, sink
                )) {
                    return false;
                }
                if (selected && shape.innerRange > 0.0f && shape.innerRange < shape.range && !emit_arc(
                  shape.position, axes, shape.innerRange, 0.0f, math::TWO_PI, overlay_mark::OBJECT_INNER, sink
                )) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool emit_cone(
          const object_shape &shape,
          const plane_axes &axes,
          f32 radians,
          bool whole,
          overlay_mark mark,
          overlay_line_sink &sink
        ) {
            // The light ends at its range in every direction, so every edge is as long as that and the cone's end is a
            // piece of a sphere.
            const f32 along = std::cos(radians);
            const f32 aside = std::sin(radians);
            for (const math::vec3 &side : {axes.x, axes.y, -axes.x, -axes.y}) {
                const math::vec3 edge = shape.forward * along + side * aside;
                const math::vec3 solid = shape.position + edge * (whole ? shape.range : LIGHT_EDGE_SOLID);
                if (!sink.line(shape.position, solid, mark)) {
                    return false;
                }
                if (!whole && !sink.fading_line(solid, shape.position + edge * LIGHT_EDGE_LENGTH, mark)) {
                    return false;
                }
            }
            const math::vec3 centre = shape.position + shape.forward * (shape.range * along);
            return !whole || emit_arc(centre, axes, shape.range * aside, 0.0f, math::TWO_PI, mark, sink);
        }

        [[nodiscard]] bool emit_cones(
          const object_shape &shape, bool selected, overlay_line_sink &sink, const plane_axes &axes
        ) {
            // A fully closed cone still has a tip and can be opened again by its handles.
            if (shape.outerRadians == 0.0f) {
                const f32 length = selected ? shape.range : std::min(shape.range, LIGHT_EDGE_LENGTH);
                return sink.line(shape.position, shape.position + shape.forward * length, overlay_mark::OBJECT);
            }
            const bool whole = selected || shape.range < LIGHT_EDGE_LENGTH;
            const f32 reach = whole ? shape.range : LIGHT_EDGE_LENGTH;
            math::aabb box = {};
            box.expand(shape.position);
            box.expand(shape.position + shape.forward * reach);
            include_disc(
              box,
              shape.position + shape.forward * (reach * std::cos(shape.outerRadians)),
              shape.forward,
              reach * std::sin(shape.outerRadians)
            );
            if (!sink.sees(box)) {
                return true;
            }
            if (!emit_cone(shape, axes, shape.outerRadians, whole, overlay_mark::OBJECT, sink)) {
                return false;
            }
            if (whole) {
                for (const math::vec3 &side : {axes.x, axes.y}) {
                    const plane_axes cap = {shape.forward, side};
                    if (!emit_arc(
                      shape.position, cap, shape.range, -shape.outerRadians, 2.0f * shape.outerRadians,
                      overlay_mark::OBJECT, sink
                    )) {
                        return false;
                    }
                }
            }
            const bool inside = shape.innerRadians > 0.0f && shape.innerRadians < shape.outerRadians;
            return !inside || emit_cone(shape, axes, shape.innerRadians, whole, overlay_mark::OBJECT_INNER, sink);
        }

        // The far end of a perspective view. The camera sees as far in every direction, so it is the piece of a sphere
        // the four edges cut out, with two arcs over its middle that show the bulge.
        [[nodiscard]] bool emit_far_end(
          const object_shape &shape, const std::array<math::vec3, 4> &corners, f32 reach, overlay_line_sink &sink
        ) {
            const auto arc = [&](const math::vec3 &from, const math::vec3 &to) {
                const math::vec3 x = glm::normalize(from - shape.position);
                const math::vec3 end = glm::normalize(to - shape.position);
                const f32 along = glm::dot(x, end);
                const math::vec3 rest = end - x * along;
                const f32 aside = glm::length(rest);
                if (!(aside > 0.0f)) {
                    return true;
                }
                return emit_arc(
                  shape.position, plane_axes{x, rest / aside}, reach, 0.0f, std::atan2(aside, along),
                  overlay_mark::OBJECT, sink
                );
            };
            for (usize corner = 0; corner < corners.size(); ++corner) {
                if (!arc(corners[corner], corners[(corner + 1) % corners.size()])) {
                    return false;
                }
            }
            return arc((corners[0] + corners[3]) * 0.5f, (corners[1] + corners[2]) * 0.5f) &&
              arc((corners[0] + corners[1]) * 0.5f, (corners[2] + corners[3]) * 0.5f);
        }

        [[nodiscard]] bool emit_view(
          const object_shape &shape, f32 aspect, bool selected, overlay_line_sink &sink
        ) {
            if (!(aspect > 0.0f) || !std::isfinite(aspect)) {
                return true;
            }
            const bool perspective = shape.kind == object_shape_kind::FRUSTUM;
            const math::vec3 right = glm::cross(shape.forward, shape.up);
            const auto corners = [&](f32 distance) {
                const f32 height = 0.5f * shape.height * (perspective ? distance : 1.0f);
                const math::vec3 centre = shape.position + shape.forward * distance;
                const math::vec3 x = right * (height * aspect);
                const math::vec3 y = shape.up * height;
                return std::array<math::vec3, 4>{centre - x - y, centre + x - y, centre + x + y, centre - x + y};
            };
            const f32 depth = shape.farPlane - shape.nearPlane;
            const bool whole = selected || depth < CAMERA_EDGE_LENGTH;
            const auto front = corners(shape.nearPlane);
            const auto solid = corners(shape.nearPlane + CAMERA_EDGE_SOLID);
            auto back = corners(whole ? shape.farPlane : shape.nearPlane + CAMERA_EDGE_LENGTH);
            // The flat end lies around the curved one, so this box holds both.
            math::aabb box = {};
            for (usize corner = 0; corner < front.size(); ++corner) {
                box.expand(front[corner]);
                box.expand(back[corner]);
            }
            if (!sink.sees(box)) {
                return true;
            }
            const bool curved = whole && perspective;
            // Not before the near plane's corners, which a very wide view has further away than its far limit.
            const f32 reach = std::max(shape.farPlane, glm::distance(front[0], shape.position));
            if (curved) {
                for (math::vec3 &corner : back) {
                    corner = shape.position + glm::normalize(corner - shape.position) * reach;
                }
                if (!emit_far_end(shape, back, reach, sink)) {
                    return false;
                }
            }
            for (usize corner = 0; corner < front.size(); ++corner) {
                const usize next = (corner + 1) % front.size();
                if (!sink.line(front[corner], front[next], overlay_mark::OBJECT)) {
                    return false;
                }
                if (whole) {
                    if (!sink.line(front[corner], back[corner], overlay_mark::OBJECT) ||
                      (!curved && !sink.line(back[corner], back[next], overlay_mark::OBJECT))) {
                        return false;
                    }
                } else if (!sink.line(front[corner], solid[corner], overlay_mark::OBJECT) ||
                  !sink.fading_line(solid[corner], back[corner], overlay_mark::OBJECT)) {
                    return false;
                }
            }
            return true;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        [[nodiscard]] bool positive(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f;
        }

        // The direction 'pose' turns 'local' to, as the renderer turns a light's; 'local' where a scale flattens it.
        [[nodiscard]] math::vec3 turned(const math::mat4 &pose, const math::vec3 &local) noexcept {
            return math::safe_normalize(math::mat3(pose) * local, math::safe_normalize(local, math::vec3(0, -1, 0)));
        }

        [[nodiscard]] bool describe_light(const renderer::light &light, const math::mat4 &pose, object_shape &shape) {
            shape.tint = light.colour;
            shape.forward = turned(pose, light.direction);
            shape.range = light.range;
            switch (light.type) {
                case renderer::light_type::DIRECTIONAL:
                    shape.kind = object_shape_kind::DIRECTION;
                    return true;
                case renderer::light_type::POINT:
                    shape.kind = object_shape_kind::SPHERE;
                    shape.innerRange = light.innerRange;
                    return positive(light.range);
                case renderer::light_type::SPOT:
                    shape.kind = object_shape_kind::CONE;
                    shape.outerRadians = std::min(light.outerConeRadians, math::HALF_PI);
                    shape.innerRadians = light.innerConeRadians;
                    return positive(light.range) && std::isfinite(light.outerConeRadians) &&
                      light.outerConeRadians >= 0.0f;
            }
            return false;
        }

        [[nodiscard]] bool describe_camera(
          const renderer::camera &camera, const math::mat4 &pose, object_shape &shape
        ) {
            shape.forward = turned(pose, math::vec3(0.0f, 0.0f, -1.0f));
            const math::vec3 right = math::safe_normalize(
              glm::cross(shape.forward, turned(pose, math::vec3(0.0f, 1.0f, 0.0f))),
              across(shape.forward).x
            );
            shape.up = glm::cross(right, shape.forward);
            shape.nearPlane = camera.nearPlane;
            shape.farPlane = camera.farPlane;
            if (!std::isfinite(camera.nearPlane) || !std::isfinite(camera.farPlane) ||
              !(camera.farPlane > camera.nearPlane)) {
                return false;
            }
            if (camera.projection == renderer::projection_type::ORTHOGRAPHIC) {
                shape.kind = object_shape_kind::BOX;
                shape.height = camera.orthographicHeight;
                return positive(camera.orthographicHeight);
            }
            shape.kind = object_shape_kind::FRUSTUM;
            const bool opens = positive(camera.verticalFovRadians) &&
              camera.verticalFovRadians < std::numbers::pi_v<f32>;
            shape.height = opens ? 2.0f * std::tan(camera.verticalFovRadians * 0.5f) : 0.0f;
            return opens && camera.nearPlane > 0.0f;
        }
#endif
    }

    std::optional<skylight_pose> sun_pose(const ecs::world &world, ecs::entity entity) {
        skylight_pose pose = {};
        for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
            const auto *local = world.get<const scene::local_transform>(entity);
            if (local == nullptr) {
                return std::nullopt;
            }
            const auto *link = world.get<const scene::parent>(entity);
            entity = link ? link->value : ecs::NULL_ENTITY;
            if (depth == 0) {
                pose.local = local->rotation;
                pose.parent = entity;
            } else {
                pose.parentRotation = local->rotation * pose.parentRotation;
            }
            if (entity.is_null()) {
                pose.parentRotation = glm::normalize(pose.parentRotation);
                return pose;
            }
        }
        return std::nullopt;
    }

    std::optional<object_shape> object_shape_of(
      const ecs::world &world,
      ecs::entity entity,
      const ecs::component_mask &mask,
      const pick_components &ids,
      const math::mat4 &pose
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        object_shape shape = {};
        shape.position = math::vec3(pose[3]);
        const auto read = [&](ecs::component_id id) {
            return id.is_valid() && mask.test(id) ? world.get_raw(entity, id) : nullptr;
        };
        if (const auto *sky = static_cast<const renderer::skylight_component *>(read(ids.skylight))) {
            const auto turn = sun_pose(world, entity);
            shape.kind = object_shape_kind::DIRECTION;
            const math::vec3 down(0.0f, -1.0f, 0.0f);
            shape.forward = turn ? math::safe_normalize(turn->parentRotation * (turn->local * down), down) :
              -math::transform::from_matrix(pose).up();
            shape.tint = sky->colour;
            return shape;
        }
        if (const auto *lamp = static_cast<const renderer::light_component *>(read(ids.light)); lamp != nullptr) {
            return describe_light(lamp->lightData, pose, shape) ? std::optional(shape) : std::nullopt;
        }
        if (const auto *eye = static_cast<const renderer::camera_component *>(read(ids.camera)); eye != nullptr) {
            return describe_camera(eye->cameraData, pose, shape) ? std::optional(shape) : std::nullopt;
        }
#else
        (void) world;
        (void) entity;
        (void) mask;
        (void) ids;
        (void) pose;
#endif
        return std::nullopt;
    }

    math::mat3 shape_axes(const object_shape &shape, const math::mat4 &pose) noexcept {
        // Preserve the object's roll, but never stretch a range or turn a circular rim into an ellipse
        // under a scaled parent. For a spot the actual beam, including its local direction, fixes the normal.
        const math::vec3 z = shape.kind == object_shape_kind::CONE ? shape.forward :
          math::safe_normalize(math::vec3(pose[2]), math::vec3(0.0f, 0.0f, 1.0f));
        const math::vec3 x = math::vec3(pose[0]);
        const math::vec3 alternate = glm::cross(math::vec3(pose[1]), z);
        const math::vec3 right = math::safe_normalize(
          glm::cross(glm::cross(z, x), z), math::safe_normalize(alternate, across(z).x)
        );
        return math::mat3(right, glm::cross(z, right), z);
    }

    bool emit_object_shape(
      const object_shape &shape, f32 aspect, bool selected, overlay_line_sink &sink, const math::mat3 *axes
    ) {
        switch (shape.kind) {
            case object_shape_kind::DIRECTION:
                return emit_direction(shape, sink);
            case object_shape_kind::SPHERE:
                return emit_reach(shape, selected, sink, axes != nullptr ? *axes : math::mat3(1.0f));
            case object_shape_kind::CONE:
                return emit_cones(shape, selected, sink,
                  axes != nullptr ? plane_axes{(*axes)[0], (*axes)[1]} : across(shape.forward));
            case object_shape_kind::FRUSTUM:
            case object_shape_kind::BOX:
                return emit_view(shape, aspect, selected, sink);
        }
        return true;
    }
}
