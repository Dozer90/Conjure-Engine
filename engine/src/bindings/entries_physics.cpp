#include "bindings/entry_support.h"

#include "conjure/bindings/log_category.h"

#include "conjure/core/enum_flags.h"
#include "conjure/core/log.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/string_id.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/physics_layers.h"
#include "conjure/physics/physics_world.h"
#include "conjure/physics/queries.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

// physics_* (docs/design/15_bindings.md 2.3, 14_physics.md 8, R49): queries and the entity-keyed body API
// of physics_world. Every query takes conjure_query_flags (triggers skipped and static bodies hit unless a flag
// says otherwise) and an entity to ignore. Velocities are read from the rigid_body mirror (the pull writes them),
// forces queue for the next push, and characters go through character_move, character_try_jump, and
// character_ground. TryJump answers false without a live controller. Other commands on a component or
// entity that is off are dropped with no error and one WARN until it is on again. A velocity set on
// one stays in the component for then.
// This file is built only with CONJURE_WITH_PHYSICS; the stubs cover the group otherwise.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    using physics::switched_off_part;

    constexpr std::string_view RIGID_BODY = "rigid_body";
    constexpr std::string_view CHARACTER_CONTROLLER = "character_controller";

    /// <summary>
    /// Results a count query (capacity 0) can report: physics_world writes at most the scratch it is handed
    /// and returns the count written, so a count query is exact up to this ceiling and a larger capacity
    /// grows the scratch to that capacity (the caller's buffer is then filled completely).
    /// </summary>
    constexpr usize MAX_QUERY_RESULTS = 1024;

    [[nodiscard]] physics::physics_world *world() noexcept {
        return active_context().physics;
    }

    /// <summary>
    /// The scratch size one query needs: the count ceiling, or the caller's capacity when that is larger.
    /// </summary>
    [[nodiscard]] usize scratch_size(int32_t capacity) noexcept {
        return std::max(MAX_QUERY_RESULTS, static_cast<usize>(capacity));
    }

    template <typename Hit = physics::raycast_hit>
    [[nodiscard]] std::vector<Hit> &hit_scratch(int32_t capacity) noexcept {
        static std::vector<Hit> sHits(MAX_QUERY_RESULTS);
        sHits.resize(scratch_size(capacity));
        return sHits;
    }

    /// <summary>
    /// Every conjure_query_flags bit; a bit outside it is refused.
    /// </summary>
    constexpr conjure_query_flags KNOWN_QUERY_FLAGS =
      conjure_query_flags::INCLUDE_TRIGGERS | conjure_query_flags::EXCLUDE_STATIC;

    /// <summary>
    /// The physics filter of a query: its layers, the entity to ignore and the conjure_query_flags (triggers
    /// only with INCLUDE_TRIGGERS, static bodies unless EXCLUDE_STATIC). False with INVALID_ARGUMENT "flags" in
    /// 'status' for an unknown bit.
    /// </summary>
    [[nodiscard]] bool filter_of(
      native_function_id id,
      uint32_t layerMask,
      uint64_t ignore,
      uint32_t flags,
      physics::query_filter &out,
      int32_t &status
    ) noexcept {
        const conjure_query_flags bits = static_cast<conjure_query_flags>(flags);
        if (has_any_flag(bits, ~KNOWN_QUERY_FLAGS)) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "flags");
            return false;
        }
        out = {};
        out.layers = physics::physics_layer_mask{layerMask};
        out.ignore = marshal::to_entity(ignore);
        out.includeTriggers = has_flag(bits, conjure_query_flags::INCLUDE_TRIGGERS);
        out.includeStatic = !has_flag(bits, conjure_query_flags::EXCLUDE_STATIC);
        return true;
    }

    template <typename Hit>
    void write_hit(const Hit &hit, conjure_raycast_hit &out) noexcept {
        out = {};
        out.entity = marshal::from_entity(hit.entity);
        out.part = marshal::from_entity(hit.part);
        out.point = marshal::from_vec3(hit.point);
        out.normal = marshal::from_vec3(hit.normal);
        out.distance = hit.distance;
        out.layer = static_cast<int32_t>(hit.layer);
        out.is_trigger = hit.isTrigger ? 1 : 0;
    }

    [[nodiscard]] bool unit_direction(
      native_function_id id,
      const conjure_vec3 &value,
      math::vec3 &out,
      int32_t &status
    ) noexcept {
        const math::vec3 direction = marshal::to_vec3(value);
        const f32 length = glm::length(direction);
        if (!(length > 0.0f) || !std::isfinite(length)) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "direction must be non-zero");
            return false;
        }
        out = direction / length;
        return true;
    }

    /// <summary>
    /// A query's max_distance must be finite and non-negative: the protocol has no infinite ray (the world
    /// would clamp one to 1e6 m), and a negative or NaN distance has no meaning. Zero is allowed and misses,
    /// for a shape cast too (physics_world::shape_cast hits nothing without a positive distance).
    /// </summary>
    [[nodiscard]] bool valid_distance(native_function_id id, float distance, int32_t &status) noexcept {
        if (!std::isfinite(distance) || distance < 0.0f) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "max_distance must be finite and >= 0");
            return false;
        }
        return true;
    }

    /// <summary>
    /// A query's rotation must be finite and near unit length (squared length within 2e-3 of one): the all-zero
    /// default(Quaternion) of an unset field, or a NaN, would otherwise reach Jolt. A near-unit rotation, such as one
    /// that drifted over frames of multiplication, is accepted; the caller normalises it before it reaches Jolt,
    /// whose matrix build asserts at a far tighter tolerance.
    /// </summary>
    [[nodiscard]] bool unit_rotation(native_function_id id, const conjure_quat_xyzw &value, int32_t &status) noexcept {
        const f32 lengthSquared = value.x * value.x + value.y * value.y + value.z * value.z + value.w * value.w;
        if (!std::isfinite(lengthSquared) || std::abs(lengthSquared - 1.0f) > scene::ROTATION_UNIT_TOLERANCE) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "rotation must be a unit quaternion");
            return false;
        }
        return true;
    }

    /// <summary>
    /// True for an entity that is disabled or under a disabled parent.
    /// </summary>
    [[nodiscard]] bool is_entity_off(ecs::entity target) noexcept {
        const ecs::world &entities = *active_world();
        if (entities.has<scene::disabled>(target) || entities.has<scene::inactive>(target)) {
            return true;
        }
        if (world()->has_body(target)) {
            return false;
        }
        // A newly spawned prefab can have parent links before TRANSFORM supplies inactive. The
        // scene has no child lists to walk yet, just as at the first physics push.
        for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
            const scene::parent *link = entities.get<scene::parent>(target);
            if (link == nullptr || link->value.is_null()) {
                break;
            }
            target = link->value;
            if (entities.has<scene::disabled>(target) || entities.has<scene::inactive>(target)) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// True when physics has the entity's component: it is there and switched on, and so is the entity.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] bool is_on(ecs::entity target) noexcept {
        const ecs::world &entities = *active_world();
        return entities.get_enabled<ComponentType>(target) != nullptr && !is_entity_off(target);
    }

    /// <summary>
    /// Whether what is asked of a component the entity has can reach physics. False when the component or the
    /// entity is switched off: the entry then does nothing and reports success, so that a script need not look at
    /// the switch before every call. A WARN names the entity, once until what it names is on again, because such a
    /// script goes on calling. Asked before physics_world, which has another body for such an entity, or none,
    /// and would refuse the command for that.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] bool takes_part(native_function_id id, ecs::entity target, std::string_view componentName) {
        if (is_on<ComponentType>(target)) {
            return true;
        }
        constexpr bool ASKS_BODY = std::is_same_v<ComponentType, physics::rigid_body>;
        constexpr switched_off_part PART = ASKS_BODY ? switched_off_part::RIGID_BODY : switched_off_part::CHARACTER;
        const bool entityOff = is_entity_off(target);
        if (!world()->first_dropped_request(target, entityOff ? switched_off_part::ENTITY : PART)) {
            return false;
        }
        const ecs::world &entities = *active_world();
        const scene::name *named = entities.get<scene::name>(target);
        core::log_label name = scene::label_of(entities, target);
        name.text = named != nullptr ? named->value.to_string() : std::string();
        if (entityOff) {
            CONJURE_LOG_WARN(
              LOG_BINDINGS,
              "{} does nothing: '{}' (entity {}) or a parent of it is switched off. This is said once until it is on "
              "again.",
              function_name(id),
              name,
              target
            );
            return false;
        }
        CONJURE_LOG_WARN(
          LOG_BINDINGS,
          "{} does nothing: the {} of '{}' (entity {}) is switched off. This is said once until it is on again.",
          function_name(id),
          componentName,
          name,
          target
        );
        return false;
    }

    [[nodiscard]] int32_t finish(native_function_id id, const core::result<void> &outcome) noexcept {
        if (!outcome.has_value()) {
            return fail_entry(id, outcome.get_error());
        }
        return 0;
    }

    [[nodiscard]] int32_t apply_force(
      native_function_id id,
      uint64_t entity,
      const conjure_vec3 *force,
      const conjure_vec3 *worldPoint,
      uint8_t mode
    ) noexcept {
        if (force == nullptr) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "force");
        }
        if (mode > static_cast<uint8_t>(conjure_force_mode::ACCELERATION)) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "mode");
        }
        int32_t status = 0;
        const ecs::entity target = resolve_alive(id, entity, status);
        if (target.is_null()) {
            return status;
        }
        const ecs::world &entities = *active_world();
        const physics::rigid_body *body = entities.get<physics::rigid_body>(target);
        if (body == nullptr) {
            return fail_entry(id, bindings_error::COMPONENT_MISSING, RIGID_BODY);
        }
        if (!takes_part<physics::rigid_body>(id, target, RIGID_BODY)) {
            return 0;
        }
        math::vec3 value = marshal::to_vec3(*force);
        const conjure_force_mode forceMode = static_cast<conjure_force_mode>(mode);
        if (forceMode == conjure_force_mode::VELOCITY_CHANGE || forceMode == conjure_force_mode::ACCELERATION) {
            // A collider supplies its mass only after the push creates or rebuilds the body. Queue the
            // unscaled value in that case. An explicit mass keeps the original calculation at the call.
            if (body->mass == 0.0f) {
                std::optional<math::vec3> point = {};
                if (worldPoint != nullptr) {
                    point = marshal::to_vec3(*worldPoint);
                }
                if (forceMode == conjure_force_mode::VELOCITY_CHANGE) {
                    return finish(id, world()->add_velocity_change(target, value, point));
                }
                return finish(id, world()->add_acceleration(target, value, point));
            }
            if (!(body->mass > 0.0f)) {
                return fail_entry(id, bindings_error::INVALID_ARGUMENT, "rigid_body.mass must be non-negative");
            }
            value *= body->mass;
        }
        const bool impulse =
          forceMode == conjure_force_mode::IMPULSE || forceMode == conjure_force_mode::VELOCITY_CHANGE;
        if (worldPoint == nullptr) {
            return finish(id, impulse ? world()->add_impulse(target, value) : world()->add_force(target, value));
        }
        const math::vec3 point = marshal::to_vec3(*worldPoint);
        return finish(
          id, impulse ? world()->add_impulse_at(target, value, point) : world()->add_force_at(target, value, point)
        );
    }

    int32_t request_sleep(native_function_id id, uint64_t entity, bool sleep) {
        if (world() == nullptr) {
            return unavailable(id, "physics");
        }
        int32_t status = 0;
        const ecs::entity body = resolve_alive(id, entity, status);
        if (body.is_null()) {
            return status;
        }
        if (!active_world()->has<physics::rigid_body>(body)) {
            return fail_entry(id, bindings_error::COMPONENT_MISSING, RIGID_BODY);
        }
        if (!takes_part<physics::rigid_body>(id, body, RIGID_BODY)) {
            return 0;
        }
        return finish(id, sleep ? world()->sleep(body) : world()->wake(body));
    }

    // Reuse the existing query scratch. Only callers requesting parts need extra space,
    // and only for the entries copied out, even when the count ceiling is larger.
    struct overlap_results {
        std::span<ecs::entity> owners = {};
        std::span<ecs::entity> parts = {};

        overlap_results(int32_t capacity, bool withParts) {
            const usize size = scratch_size(capacity);
            auto &buffer = scratch_entities();
            buffer.resize(size + (withParts ? static_cast<usize>(capacity) : 0));
            owners = std::span(buffer).first(size);
            parts = std::span(buffer).subspan(size);
        }

        [[nodiscard]] int32_t write(u32 count, uint64_t *out, int32_t capacity, uint64_t *outParts) const {
            if (!parts.empty()) {
                (void) marshal::write_entities(parts.first(std::min<usize>(count, parts.size())), outParts, capacity);
            }
            return marshal::write_entities(owners.first(count), out, capacity);
        }
    };
}

int32_t conjure::bindings::entries::physics_raycast(const conjure_ray_query *query, conjure_raycast_hit *outHit) {
    constexpr native_function_id ID = native_function_id::physics_raycast;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (query == nullptr || outHit == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "query / outHit");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    math::ray ray = {};
    ray.origin = marshal::to_vec3(query->origin);
    if (!unit_direction(ID, query->direction, ray.direction, status)) {
        return status;
    }
    if (!valid_distance(ID, query->max_distance, status)) {
        return status;
    }
    if (!finite_vec3(query->origin)) {
        return refuse_vector(ID, "origin", query->origin);
    }
    physics::query_filter filter = {};
    if (!filter_of(ID, query->layer_mask, query->ignore_entity, query->flags, filter, status)) {
        return status;
    }
    const std::optional<physics::raycast_hit> hit = world()->raycast(ray, query->max_distance, filter);
    if (!hit.has_value()) {
        return 0;
    }
    write_hit(*hit, *outHit);
    return 1;
}

int32_t conjure::bindings::entries::physics_raycast_all(
  const conjure_ray_query *query,
  conjure_raycast_hit *outHits,
  int32_t capacity
) {
    constexpr native_function_id ID = native_function_id::physics_raycast_all;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (query == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "query");
    }
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    math::ray ray = {};
    ray.origin = marshal::to_vec3(query->origin);
    if (!unit_direction(ID, query->direction, ray.direction, status)) {
        return status;
    }
    if (!valid_distance(ID, query->max_distance, status)) {
        return status;
    }
    if (!finite_vec3(query->origin)) {
        return refuse_vector(ID, "origin", query->origin);
    }
    physics::query_filter filter = {};
    if (!filter_of(ID, query->layer_mask, query->ignore_entity, query->flags, filter, status)) {
        return status;
    }
    std::vector<physics::raycast_hit> &hits = hit_scratch(capacity);
    const u32 count = world()->raycast_all(ray, query->max_distance, hits, filter);
    const usize written = outHits == nullptr ? 0 : std::min<usize>(count, static_cast<usize>(capacity));
    for (usize index = 0; index < written; ++index) {
        write_hit(hits[index], outHits[index]);
    }
    return static_cast<int32_t>(count);
}

namespace {

    int32_t perform_shape_cast(
      native_function_id id,
      const conjure_shape_query *query,
      conjure_raycast_hit *outHit,
      int32_t capacity,
      bool all
    ) {
        if (capacity < 0) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "capacity");
        }
        if (query == nullptr || (!all && outHit == nullptr)) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "query / outHit");
        }
        if (query->shape > static_cast<uint8_t>(conjure_cast_shape::CAPSULE)) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "shape");
        }
        if (world() == nullptr) {
            return unavailable(id, "physics");
        }
        int32_t status = 0;
        math::vec3 direction = math::vec3(0.0f);
        if (!unit_direction(id, query->ray.direction, direction, status)) {
            return status;
        }
        if (!valid_distance(id, query->ray.max_distance, status)) {
            return status;
        }
        if (!finite_vec3(query->ray.origin) || !finite_vec3(query->half_extents) || !std::isfinite(query->radius)) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "origin / half_extents / radius must be finite");
        }
        if (!unit_rotation(id, query->rotation, status)) {
            return status;
        }
        physics::query_filter filter = {};
        if (!filter_of(id, query->ray.layer_mask, query->ray.ignore_entity, query->ray.flags, filter, status)) {
            return status;
        }
        physics::cast_shape_desc shape = physics::sphere_shape_desc{query->radius};
        switch (static_cast<conjure_cast_shape>(query->shape)) {
            case conjure_cast_shape::SPHERE:
                break;
            case conjure_cast_shape::BOX:
                shape = physics::box_shape_desc{marshal::to_vec3(query->half_extents)};
                break;
            case conjure_cast_shape::CAPSULE:
                shape = physics::capsule_shape_desc{query->radius, query->half_extents.y};
                break;
        }
        math::transform start = {};
        start.position = marshal::to_vec3(query->ray.origin);
        start.rotation = glm::normalize(marshal::to_quat(query->rotation));
        if (all) {
            auto &hits = hit_scratch<physics::shape_cast_hit>(capacity);
            const u32 count = world()->shape_cast_all(shape, start, direction, query->ray.max_distance, hits, filter);
            const usize written = outHit == nullptr ? 0 : std::min<usize>(count, static_cast<usize>(capacity));
            for (usize index = 0; index < written; ++index) {
                write_hit(hits[index], outHit[index]);
            }
            return static_cast<int32_t>(count);
        }
        const auto hit = world()->shape_cast(shape, start, direction, query->ray.max_distance, filter);
        if (!hit.has_value()) {
            return 0;
        }
        write_hit(*hit, *outHit);
        return 1;
    }
}

int32_t conjure::bindings::entries::physics_shape_cast(const conjure_shape_query *query, conjure_raycast_hit *outHit) {
    constexpr native_function_id ID = native_function_id::physics_shape_cast;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return perform_shape_cast(ID, query, outHit, 1, false);
}

int32_t conjure::bindings::entries::physics_shape_cast_all(
  const conjure_shape_query *query,
  conjure_raycast_hit *outHits,
  int32_t capacity
) {
    constexpr native_function_id ID = native_function_id::physics_shape_cast_all;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return perform_shape_cast(ID, query, outHits, capacity, true);
}

int32_t conjure::bindings::entries::physics_overlap_sphere(
  const conjure_vec3 *center,
  float radius,
  uint32_t layerMask,
  uint32_t flags,
  uint64_t ignoreEntity,
  uint64_t *out,
  int32_t capacity,
  uint64_t *outParts
) {
    constexpr native_function_id ID = native_function_id::physics_overlap_sphere;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (center == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "center");
    }
    if (capacity < 0 || !(radius >= 0.0f) || !std::isfinite(radius)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity / radius");
    }
    if (!finite_vec3(*center)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "center must be finite");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    physics::query_filter filter = {};
    if (!filter_of(ID, layerMask, ignoreEntity, flags, filter, status)) {
        return status;
    }
    const overlap_results results(capacity, outParts != nullptr);
    const u32 count =
      world()->overlap_sphere(marshal::to_vec3(*center), radius, results.owners, filter, results.parts);
    return results.write(count, out, capacity, outParts);
}

int32_t conjure::bindings::entries::physics_overlap_box(
  const conjure_vec3 *center,
  const conjure_vec3 *halfExtents,
  const conjure_quat_xyzw *rotation,
  uint32_t layerMask,
  uint32_t flags,
  uint64_t ignoreEntity,
  uint64_t *out,
  int32_t capacity,
  uint64_t *outParts
) {
    constexpr native_function_id ID = native_function_id::physics_overlap_box;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (center == nullptr || halfExtents == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "center / halfExtents");
    }
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (!finite_vec3(*center) || !finite_vec3(*halfExtents)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "center / halfExtents must be finite");
    }
    int32_t status = 0;
    if (rotation != nullptr && !unit_rotation(ID, *rotation, status)) {
        return status;
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    physics::query_filter filter = {};
    if (!filter_of(ID, layerMask, ignoreEntity, flags, filter, status)) {
        return status;
    }
    const math::quat orientation =
      rotation == nullptr ? math::quat(1.0f, 0.0f, 0.0f, 0.0f) : glm::normalize(marshal::to_quat(*rotation));
    const overlap_results results(capacity, outParts != nullptr);
    const u32 count = world()->overlap_box(
      marshal::to_vec3(*center), marshal::to_vec3(*halfExtents), orientation, results.owners, filter, results.parts
    );
    return results.write(count, out, capacity, outParts);
}

int32_t conjure::bindings::entries::physics_get_linear_velocity(uint64_t entity, conjure_vec3 *out) {
    constexpr native_function_id ID = native_function_id::physics_get_linear_velocity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    int32_t status = 0;
    const physics::rigid_body *body = component_for_read<physics::rigid_body>(ID, entity, RIGID_BODY, status);
    if (body == nullptr) {
        return status;
    }
    *out = marshal::from_vec3(body->linearVelocity);
    return 0;
}

int32_t conjure::bindings::entries::physics_set_linear_velocity(uint64_t entity, const conjure_vec3 *value) {
    constexpr native_function_id ID = native_function_id::physics_set_linear_velocity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    physics::rigid_body *body = component_for_write<physics::rigid_body>(ID, entity, RIGID_BODY, status);
    if (body == nullptr) {
        return status;
    }
    // The queued command reaches Jolt at the push; the mirror field answers reads until the next pull. The mirror
    // is written only once the command is queued: the push diffs it, so a refused request must leave it alone.
    const math::vec3 velocity = marshal::to_vec3(*value);
    if (!is_on<physics::rigid_body>(marshal::to_entity(entity))) {
        if (!finite_vec3(*value)) {
            return refuse_vector(ID, "value", *value);
        }
        body->linearVelocity = velocity;
        return 0;
    }
    const core::result<void> queued = world()->set_linear_velocity(marshal::to_entity(entity), velocity);
    if (!queued.has_value()) {
        return fail_entry(ID, queued.get_error());
    }
    body->linearVelocity = velocity;
    return 0;
}

int32_t conjure::bindings::entries::physics_get_angular_velocity(uint64_t entity, conjure_vec3 *out) {
    constexpr native_function_id ID = native_function_id::physics_get_angular_velocity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    int32_t status = 0;
    const physics::rigid_body *body = component_for_read<physics::rigid_body>(ID, entity, RIGID_BODY, status);
    if (body == nullptr) {
        return status;
    }
    *out = marshal::from_vec3(body->angularVelocity);
    return 0;
}

int32_t conjure::bindings::entries::physics_set_angular_velocity(uint64_t entity, const conjure_vec3 *value) {
    constexpr native_function_id ID = native_function_id::physics_set_angular_velocity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    physics::rigid_body *body = component_for_write<physics::rigid_body>(ID, entity, RIGID_BODY, status);
    if (body == nullptr) {
        return status;
    }
    // Mirror after the queue, as in physics_set_linear_velocity.
    const math::vec3 velocity = marshal::to_vec3(*value);
    if (!is_on<physics::rigid_body>(marshal::to_entity(entity))) {
        if (!finite_vec3(*value)) {
            return refuse_vector(ID, "value", *value);
        }
        body->angularVelocity = velocity;
        return 0;
    }
    const core::result<void> queued = world()->set_angular_velocity(marshal::to_entity(entity), velocity);
    if (!queued.has_value()) {
        return fail_entry(ID, queued.get_error());
    }
    body->angularVelocity = velocity;
    return 0;
}

int32_t conjure::bindings::entries::physics_add_force(uint64_t entity, const conjure_vec3 *force, uint8_t mode) {
    constexpr native_function_id ID = native_function_id::physics_add_force;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    return apply_force(ID, entity, force, nullptr, mode);
}

int32_t conjure::bindings::entries::physics_add_force_at(
  uint64_t entity,
  const conjure_vec3 *force,
  const conjure_vec3 *worldPoint,
  uint8_t mode
) {
    constexpr native_function_id ID = native_function_id::physics_add_force_at;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (worldPoint == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "worldPoint");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    return apply_force(ID, entity, force, worldPoint, mode);
}

int32_t conjure::bindings::entries::physics_add_torque(uint64_t entity, const conjure_vec3 *torque, uint8_t mode) {
    constexpr native_function_id ID = native_function_id::physics_add_torque;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (torque == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "torque");
    }
    const bool supportedMode = mode == static_cast<uint8_t>(conjure_force_mode::FORCE)
      || mode == static_cast<uint8_t>(conjure_force_mode::IMPULSE);
    if (!supportedMode) {
        return fail_entry(
          ID, bindings_error::INVALID_ARGUMENT, "torque supports FORCE and IMPULSE (no inertia tensor here)"
        );
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity target = resolve_alive(ID, entity, status);
    if (target.is_null()) {
        return status;
    }
    if (!active_world()->has<physics::rigid_body>(target)) {
        return fail_entry(ID, bindings_error::COMPONENT_MISSING, RIGID_BODY);
    }
    if (!takes_part<physics::rigid_body>(ID, target, RIGID_BODY)) {
        return 0;
    }
    const math::vec3 value = marshal::to_vec3(*torque);
    if (mode == static_cast<uint8_t>(conjure_force_mode::IMPULSE)) {
        return finish(ID, world()->add_angular_impulse(target, value));
    }
    return finish(ID, world()->add_torque(target, value));
}

int32_t conjure::bindings::entries::physics_move_kinematic(uint64_t entity, const conjure_transform *target) {
    constexpr native_function_id ID = native_function_id::physics_move_kinematic;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (target == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "target");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity body = resolve_alive(ID, entity, status);
    if (body.is_null()) {
        return status;
    }
    if (!active_world()->has<physics::rigid_body>(body)) {
        return fail_entry(ID, bindings_error::COMPONENT_MISSING, RIGID_BODY);
    }
    conjure_transform scratch = {};
    const auto *pose = storable_pose(ID, *target, scratch, status);
    if (pose == nullptr) {
        return status;
    }
    if (!takes_part<physics::rigid_body>(ID, body, RIGID_BODY)) {
        return 0;
    }
    return finish(ID, world()->move_kinematic(body, marshal::to_transform(*pose)));
}

int32_t conjure::bindings::entries::physics_teleport(uint64_t entity, const conjure_transform *target) {
    constexpr native_function_id ID = native_function_id::physics_teleport;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (target == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "target");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity body = resolve_alive(ID, entity, status);
    if (body.is_null()) {
        return status;
    }
    if (!active_world()->has<physics::rigid_body>(body)) {
        return fail_entry(ID, bindings_error::COMPONENT_MISSING, RIGID_BODY);
    }
    conjure_transform scratch = {};
    const auto *pose = storable_pose(ID, *target, scratch, status);
    if (pose == nullptr) {
        return status;
    }
    if (!takes_part<physics::rigid_body>(ID, body, RIGID_BODY)) {
        return 0;
    }
    return finish(ID, world()->teleport(body, marshal::to_transform(*pose)));
}

int32_t conjure::bindings::entries::physics_is_sleeping(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::physics_is_sleeping;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity body = resolve_alive(ID, entity, status);
    if (body.is_null()) {
        return status;
    }
    if (!active_world()->has<physics::rigid_body>(body)) {
        return fail_entry(ID, bindings_error::COMPONENT_MISSING, RIGID_BODY);
    }
    return world()->is_sleeping(body) ? 1 : 0;
}

int32_t conjure::bindings::entries::physics_wake(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::physics_wake;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return request_sleep(ID, entity, false);
}

int32_t conjure::bindings::entries::physics_sleep(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::physics_sleep;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return request_sleep(ID, entity, true);
}

int32_t conjure::bindings::entries::physics_ignore_collision(uint64_t a, uint64_t b, int32_t ignore) {
    constexpr native_function_id ID = native_function_id::physics_ignore_collision;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity first = resolve_alive(ID, a, status);
    if (first.is_null()) {
        return status;
    }
    const ecs::entity second = resolve_alive(ID, b, status);
    if (second.is_null()) {
        return status;
    }
    if (!world()->ignore_collision(first, second, ignore != 0)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "expected two different live entities");
    }
    return 0;
}

int32_t conjure::bindings::entries::physics_drop_through(uint64_t actor, uint64_t platform) {
    constexpr native_function_id ID = native_function_id::physics_drop_through;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (actor == 0 || platform == 0) {
        return 0;
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const ecs::entity body = resolve_alive(ID, actor, status);
    if (body.is_null()) {
        return status;
    }
    const ecs::entity surface = resolve_alive(ID, platform, status);
    if (surface.is_null()) {
        return status;
    }
    return world()->drop_through(body, surface) ? 1 : 0;
}

int32_t conjure::bindings::entries::physics_get_gravity(conjure_vec3 *out) {
    constexpr native_function_id ID = native_function_id::physics_get_gravity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    *out = marshal::from_vec3(world()->gravity());
    return 0;
}

int32_t conjure::bindings::entries::physics_set_gravity(const conjure_vec3 *value) {
    constexpr native_function_id ID = native_function_id::physics_set_gravity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    return finish(ID, world()->set_gravity(marshal::to_vec3(*value)));
}

int32_t conjure::bindings::entries::physics_layer_index(const char *utf8, int32_t length) {
    constexpr native_function_id ID = native_function_id::physics_layer_index;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const core::result<std::string_view> name = marshal::read_utf8(utf8, length);
    if (!name.has_value()) {
        return fail_entry(ID, name.get_error());
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    // from_hash: a lookup never interns the queried string (project.json interned the real layer names).
    const std::optional<u8> index = world()->layers().find(core::string_id::from_hash(core::hash::fnv1a64(*name)));
    if (!index.has_value()) {
        return fail_entry(ID, bindings_error::NOT_FOUND, *name);
    }
    return static_cast<int32_t>(*index);
}

int32_t conjure::bindings::entries::physics_layer_name(int32_t layer, char *utf8, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::physics_layer_name;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    const physics::physics_layer_table &layers = world()->layers();
    if (layer < 0 || static_cast<u32>(layer) >= layers.count()) {
        return fail_entry(ID, bindings_error::NOT_FOUND, "layer index");
    }
    const core::string_id name = layers.name(static_cast<u8>(layer));
    if (name.is_null()) {
        return fail_entry(ID, bindings_error::NOT_FOUND, "layer index");
    }
    const std::string_view interned = name.view();
    if (!interned.empty()) {
        return marshal::write_utf8(interned, utf8, capacity);
    }
    // A name that was never interned prints as its hash; rare (every project.json layer is interned).
    return marshal::write_utf8(name.to_string(), utf8, capacity);
}

int32_t conjure::bindings::entries::physics_layers_collide(int32_t layerA, int32_t layerB) {
    constexpr native_function_id ID = native_function_id::physics_layers_collide;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    const physics::physics_layer_table &layers = world()->layers();
    const bool known = layerA >= 0 && layerB >= 0 && static_cast<u32>(layerA) < layers.count()
      && static_cast<u32>(layerB) < layers.count() && !layers.name(static_cast<u8>(layerA)).is_null()
      && !layers.name(static_cast<u8>(layerB)).is_null();
    if (!known) {
        // NOT_FOUND like physics_layer_name: a layer is looked up, not validated as a shape (15_bindings.md 2.2).
        return fail_entry(ID, bindings_error::NOT_FOUND, "layer index");
    }
    return layers.collides(static_cast<u8>(layerA), static_cast<u8>(layerB)) ? 1 : 0;
}

int32_t conjure::bindings::entries::physics_character_move(uint64_t entity, const conjure_vec3 *velocity) {
    constexpr native_function_id ID = native_function_id::physics_character_move;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (velocity == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "velocity");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    physics::character_controller *controller =
      component_for_write<physics::character_controller>(ID, entity, CHARACTER_CONTROLLER, status);
    if (controller == nullptr) {
        return status;
    }
    if (!takes_part<physics::character_controller>(ID, marshal::to_entity(entity), CHARACTER_CONTROLLER)) {
        return 0;
    }
    // The component velocity is written only once the move is queued: the step feeds it to Jolt whenever no
    // move is waiting, so a refused request (non-finite, queue full, not a character) must leave it alone.
    const math::vec3 desired = marshal::to_vec3(*velocity);
    const core::result<void> queued = world()->character_move(marshal::to_entity(entity), desired);
    if (!queued.has_value()) {
        return fail_entry(ID, queued.get_error());
    }
    controller->velocity = desired;
    return 0;
}

int32_t conjure::bindings::entries::physics_character_try_jump(uint64_t entity, float speed) {
    constexpr native_function_id ID = native_function_id::physics_character_try_jump;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (!std::isfinite(speed) || speed <= 0.0f) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "jump speed must be positive and finite");
    }
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    // Only a live character row has a last sweep to jump from. A newly reserved entity, a stale
    // generation, and a controller switched off since the last pull all answer false.
    return world()->character_try_jump(marshal::to_entity(entity), speed) ? 1 : 0;
}

int32_t conjure::bindings::entries::physics_character_is_grounded(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::physics_character_is_grounded;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world() == nullptr) {
        return unavailable(ID, "physics");
    }
    int32_t status = 0;
    const physics::character_controller *controller =
      component_for_read<physics::character_controller>(ID, entity, CHARACTER_CONTROLLER, status);
    if (controller == nullptr) {
        return status;
    }
    if (!is_on<physics::character_controller>(marshal::to_entity(entity))) {
        // There is no character, so it stands on nothing. The component still says where it stood last.
        return 0;
    }
    const std::optional<physics::ground_state> ground = world()->character_ground(marshal::to_entity(entity));
    const physics::ground_state state = ground.has_value() ? *ground : controller->ground;
    return state == physics::ground_state::ON_GROUND ? 1 : 0;
}

int32_t conjure::bindings::entries::physics_character_velocity(uint64_t entity, conjure_vec3 *out) {
    constexpr native_function_id ID = native_function_id::physics_character_velocity;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    int32_t status = 0;
    const physics::character_controller *controller =
      component_for_read<physics::character_controller>(ID, entity, CHARACTER_CONTROLLER, status);
    if (controller == nullptr) {
        return status;
    }
    *out = marshal::from_vec3(controller->velocity);
    return 0;
}
