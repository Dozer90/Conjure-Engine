#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/components.h"
#include "conjure/physics/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/math/transform.h"
#include "conjure/scene/components.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>
#include <Jolt/Physics/EActivation.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <span>
#include <utility>

namespace conjure::physics {

namespace {
    constexpr usize MAX_PART_DEPTH = 64;

    [[nodiscard]] collider_set enabled_colliders(const ecs::world &world, ecs::entity entity) noexcept {
        return {
            world.get_enabled<box_collider>(entity),
            world.get_enabled<sphere_collider>(entity),
            world.get_enabled<capsule_collider>(entity),
            world.get_enabled<convex_collider>(entity),
            world.get_enabled<mesh_collider>(entity)
        };
    }

    [[nodiscard]] shape_build_input with_set(shape_build_input input, const collider_set &set) noexcept {
        input.box = set.box;
        input.sphere = set.sphere;
        input.capsule = set.capsule;
        input.convex = set.convex;
        input.mesh = set.mesh;
        return input;
    }

    // Remember which references are waiting. Retry as each becomes available, without
    // rebuilding valid siblings (and waking the owner) on every tick of a long load.
    [[nodiscard]] u8 pending_mask(const collider_set &set, motion_type motion) noexcept {
        u8 mask = 0;
        if (set.convex != nullptr && !set.convex->mesh.id().is_null() && set.convex->mesh.get() == nullptr) {
            mask |= 1;
        }
        if (set.mesh != nullptr && motion != motion_type::DYNAMIC
          && plan_collider_body({.mesh = set.mesh}, motion, math::vec3(1.0f)).pending) {
            mask |= 2;
        }
        return mask;
    }

    [[nodiscard]] shape_build_input available(shape_build_input input, u8 pending) noexcept {
        if ((pending & 1) != 0) {
            input.convex = nullptr;
        }
        if ((pending & 2) != 0) {
            input.mesh = nullptr;
        }
        return input;
    }

    [[nodiscard]] bool finite_vector(const math::vec3 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    // Start in the rigid frame: the owner provides translation and rotation through Jolt. Its
    // scale belongs to the geometry. Full matrices preserve offset order through scaled groups.
    void place_part(
      child_collider_plan &plan,
      const math::vec3 &scale,
      std::span<const scene::local_transform *const> path
    ) noexcept {
        math::transform basis = {};
        basis.scale = scale;
        math::mat4 matrix = basis.to_matrix();
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            if (*it != nullptr) {
                const math::transform local = (*it)->to_transform();
                matrix *= local.to_matrix();
                plan.rotation *= local.rotation;
            }
        }
        plan.position = math::vec3(matrix[3]);
        const math::vec3 x(matrix[0]);
        const math::vec3 y(matrix[1]);
        const math::vec3 z(matrix[2]);
        const math::vec3 lengths(glm::length(x), glm::length(y), glm::length(z));
        if (!finite_vector(plan.position) || !finite_vector(lengths)) {
            plan.invalid = true;
            return;
        }
        // A shear cannot be represented by a rigid placement and an axis scale. Keep the
        // position and authored rotation in that case, just as for an unsupported scale.
        constexpr f32 TOLERANCE = 1.0e-5f;
        if (lengths.x == 0.0f || lengths.y == 0.0f || lengths.z == 0.0f
          || std::abs(glm::dot(x, y)) > TOLERANCE * lengths.x * lengths.y
          || std::abs(glm::dot(y, z)) > TOLERANCE * lengths.y * lengths.z
          || std::abs(glm::dot(z, x)) > TOLERANCE * lengths.z * lengths.x) {
            plan.unscaled = true;
            return;
        }
        const auto placement = math::transform::from_matrix(matrix);
        plan.rotation = placement.rotation;
        plan.scale = placement.scale;
    }

    // One top-level entry per contributing object, even when the object has several colliders.
    // Its index stays with the entry if the acceleration structure changes the traversal order.
    [[nodiscard]] JPH::RefConst<JPH::Shape> assemble(
      ecs::entity owner,
      std::span<const compound_piece> pieces
    ) {
        if (pieces.empty()) {
            return {};
        }
        const auto bits = static_cast<u32>(std::bit_width(pieces.size() - 1));
        JPH::StaticCompoundShapeSettings compound = {};
        for (usize i = 0; i < pieces.size(); ++i) {
            const auto &piece = pieces[i];
            if (bits >= 31 || piece.shape->GetSubShapeIDBitsRecursive() + bits > JPH::SubShapeID::MaxBits) {
                CONJURE_LOG_WARN(LOG_PHYSICS, "entity {}: too many subshapes for child {}", owner, piece.entity);
                return {};
            }
            compound.AddShape(
              jolt::to_jolt(piece.position),
              jolt::to_jolt(piece.rotation),
              piece.shape,
              static_cast<u32>(i)
            );
        }
        const auto result = compound.Create();
        if (result.HasError()) {
            CONJURE_LOG_WARN(LOG_PHYSICS, "entity {}: child compound failed: {}", owner, result.GetError().c_str());
            return {};
        }
        return result.Get();
    }
}

collider_set collider_set::matching(bool triggers) const noexcept {
    const auto keep = [triggers](const auto *value) {
        return value != nullptr && value->isTrigger == triggers ? value : nullptr;
    };
    return {keep(box), keep(sphere), keep(capsule), keep(convex), keep(mesh)};
}

child_collider_plan plan_child_colliders(
  const ecs::world &world,
  ecs::entity entity,
  const collider_set &colliders
) noexcept {
    if (!colliders.any() || world.get_enabled<rigid_body>(entity) != nullptr
      || world.get_enabled<character_controller>(entity) != nullptr) {
        return {};
    }
    std::array<const scene::local_transform *, MAX_PART_DEPTH> path = {};
    ecs::entity cursor = entity;
    child_collider_plan plan = {};
    usize depth = 0;
    math::vec3 scale(1.0f);
    while (world.is_alive(cursor)) {
        if (world.has<scene::inactive>(cursor) || world.has<scene::disabled>(cursor)) {
            return {};
        }
        const auto *local = world.get<scene::local_transform>(cursor);
        if (plan.owner.is_null()) {
            if (world.get_enabled<character_controller>(cursor) != nullptr) {
                return {};
            }
            if (const auto *owner = world.get_enabled<rigid_body>(cursor)) {
                plan.owner = cursor;
                plan.motion = owner->motionType;
                const collider_set own = enabled_colliders(world, cursor);
                plan.joined = colliders.matching(false).any() && (!own.any() || own.matching(false).any());
                plan.sensor = colliders.matching(true).any() && (plan.joined || !colliders.matching(false).any());
            }
        }
        if (plan.owner.is_null()) {
            if (depth == path.size()) {
                return {};
            }
            path[depth] = local;
        } else if (local != nullptr) {
            scale *= local->scale;
        }
        const auto *link = world.get<scene::parent>(cursor);
        if (link == nullptr || link->value.is_null()) {
            if (plan.joined) {
                place_part(plan, scale, std::span(path).first(depth));
            }
            return plan;
        }
        if (++depth > MAX_PART_DEPTH) {
            return {};
        }
        cursor = link->value;
    }
    return {};
}

void physics_world::state::track_child(ecs::entity target, ecs::component_id added) {
    if (added == ids.parent) {
        const auto mask = world->active_mask_of(target);
        if (!mask.test(ids.box) && !mask.test(ids.sphere) && !mask.test(ids.capsule)
          && !mask.test(ids.convex) && !mask.test(ids.mesh)) {
            return;
        }
    } else if (!ids.is_collider(added) || !world->has_raw(target, ids.parent)) {
        return;
    }
    childColliders.try_emplace(target.to_u64());
}

void physics_world::state::change_owner(ecs::entity owner) {
    const auto *body = read_counting<rigid_body>(owner);
    if (body == nullptr || read_counting<character_controller>(owner) != nullptr) {
        return;
    }
    if (const auto *row = find_row(owner)) {
        auto dirty = record_dirty_flags::SHAPE;
        if (row->motion != body->motionType) {
            // A child mesh must leave before the owner becomes dynamic.
            dirty |= record_dirty_flags::MOTION | record_dirty_flags::PROPERTIES;
        }
        mark_rebuild(owner, dirty);
    } else {
        mark_pending_create(owner);
    }
}

void physics_world::state::resolve_children(ecs::command_buffer &deferred) {
    for (auto &entry : compounds) {
        entry.second.children.clear();
        if (entry.second.pending != 0) {
            const auto target = ecs::entity::from_u64(entry.first);
            const auto *body = read_counting<rigid_body>(target);
            if (body != nullptr && pending_mask(enabled_colliders(*world, target), body->motionType)
              != entry.second.pending) {
                change_owner(target);
            }
        }
    }
    // Read the final hierarchy, including plain grouping nodes with an edited parent field.
    // Sort by full handle, so deferred creation and archetype moves cannot reorder the parts.
    for (auto it = childColliders.begin(); it != childColliders.end();) {
        const auto target = ecs::entity::from_u64(it->first);
        auto &child = it->second;
        const auto previous = child.plan;
        const auto set = enabled_colliders(*world, target);
        const auto plan = plan_child_colliders(*world, target, set);
        const auto solids = set.matching(false);
        const auto signature = plan.joined ? collider_signature(with_set({}, solids)) : 0;
        if (previous.owner != plan.owner || previous.sensor != plan.sensor) {
            disconnect_sensor(child);
        }
        if (previous.joined && (!plan.joined || previous.owner != plan.owner)) {
            change_owner(previous.owner);
        }
        if (plan.joined) {
            compounds[plan.owner.to_u64()].children.push_back(target);
            if (previous != plan || child.signature != signature
              || (child.pending != 0 && pending_mask(solids, plan.motion) != child.pending)) {
                change_owner(plan.owner);
                if (plan.unscaled || plan.invalid) {
                    CONJURE_LOG_WARN(
                      LOG_PHYSICS,
                      "entity {}: child {} {} (INVALID_SHAPE_SCALE)",
                      plan.owner,
                      target,
                      plan.invalid ? "has non-finite geometry, ignored" : "has unsupported scale, built unscaled"
                    );
                }
            }
            const auto *surface = read_counting<physics_material>(target);
            const auto *owner = read_counting<physics_material>(plan.owner);
            const bool conflict = surface != nullptr && *surface != (owner != nullptr ? *owner : physics_material());
            if (conflict && (!child.surfaceWarning || previous.owner != plan.owner)) {
                CONJURE_LOG_WARN(LOG_PHYSICS, "child {} uses the physics material of body {}", target, plan.owner);
            }
            child.surfaceWarning = conflict;
        } else if (!plan.owner.is_null() && solids.any() && previous != plan) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "child {} stays separate from trigger body {} (TRIGGER_PARENT)",
              target,
              plan.owner
            );
        }

        // A mixed child keeps its trigger body. A solid-only child has no row or pull of
        // its own. The command buffer can still hold an interpolation add for a former body.
        if (plan.joined && !plan.sensor) {
            if (const auto *row = find_row(target)) {
                destroy_body(row->bodyId.GetIndex(), &deferred, true);
            } else if (is_pending(target)) {
                withdraw_pending(target);
                remove_interpolated(target, deferred);
            }
        } else if (previous.joined != plan.joined || (previous.joined && previous.sensor != plan.sensor)) {
            if (find_row(target) != nullptr) {
                mark_rebuild(target, record_dirty_flags::SHAPE);
            } else if (!is_entity_off(target) && (set.any() || read_counting<rigid_body>(target) != nullptr
              || read_counting<character_controller>(target) != nullptr)) {
                mark_pending_create(target);
            }
        }
        child.plan = plan;
        child.signature = signature;
        if (!set.any() || !world->has_raw(target, ids.parent)) {
            it = childColliders.erase(it);
        } else {
            ++it;
        }
    }
}

shape_build_result physics_world::state::body_shape(const shape_build_input &input, bool creating) {
    if (childColliders.empty() && compounds.empty()) {
        return build_shape(input, shapes);
    }
    const auto key = input.entity.to_u64();
    const auto child = childColliders.find(key);
    if (child != childColliders.end() && child->second.plan.joined) {
        // Only the child's sensors stay on a separate body.
        const auto triggers = enabled_colliders(*world, input.entity).matching(true);
        return build_shape(with_set(input, triggers), shapes);
    }
    const auto found = compounds.find(key);
    if (found == compounds.end()) {
        return build_shape(input, shapes);
    }
    auto &group = found->second;
    group.pieces.clear();
    if (group.children.empty()) {
        auto result = build_shape(input, shapes);
        // The final part was detached. The old shape can no longer stand in for this one.
        result.refused = false;
        return result;
    }
    group.pending = pending_mask(enabled_colliders(*world, input.entity), input.motion);
    auto result = build_shape(available(input, group.pending), shapes);
    group.jointScale = finite_vector(input.scale) && input.scale.x != 0.0f && input.scale.y != 0.0f
        && input.scale.z != 0.0f ? input.scale : math::vec3(1.0f);
    if (result.shape != nullptr) {
        if (result.shape->GetSubType() != JPH::EShapeSubType::Scaled) {
            group.jointScale = math::vec3(1.0f);
        }
        compound_piece own = {};
        own.entity = input.entity;
        own.shape = result.shape;
        group.pieces.push_back(own);
    }
    bool waiting = group.pending != 0;
    for (const auto entity : group.children) {
        auto &part = childColliders.find(entity.to_u64())->second;
        const auto &plan = part.plan;
        if (plan.invalid) {
            continue;
        }
        const auto solids = enabled_colliders(*world, entity).matching(false);
        auto leaf = with_set({entity, input.motion, plan.scale}, solids);
        part.sources = {};
        if (leaf.convex != nullptr) {
            part.sources.convexAsset = leaf.convex->mesh.id();
            part.sources.convexVersion = leaf.convex->mesh.version();
        }
        if (leaf.mesh != nullptr && leaf.motion != motion_type::DYNAMIC) {
            part.sources.meshAsset = leaf.mesh->mesh.id();
            part.sources.meshVersion = leaf.mesh->mesh.version();
        }
        part.pending = pending_mask(solids, input.motion);
        waiting |= part.pending != 0;
        const auto built = build_shape(available(leaf, part.pending), shapes);
        if (built.shape != nullptr) {
            group.pieces.push_back({entity, plan.position, plan.rotation, built.shape});
        }
    }
    result.hasCollider = true;
    result.isTrigger = false;
    result.pendingAsset = waiting && (creating || group.pieces.empty());
    result.refused = false;
    result.leafKey = 0;
    result.shape = nullptr;
    if (!waiting || !creating) {
        result.shape = assemble(input.entity, group.pieces);
    }
    if (result.shape == nullptr) {
        group.pieces.clear();
    }
    return result;
}

// Object activity and destruction can change between push and step. Use the already
// installed pieces, without rereading siblings or stepping a removed support once more.
void physics_world::state::retire_child(ecs::entity target, ecs::command_buffer &deferred) {
    const auto found = childColliders.find(target.to_u64());
    if (found == childColliders.end()) {
        return;
    }
    auto &child = found->second;
    disconnect_sensor(child);
    const auto plan = std::exchange(child.plan, child_collider_plan());
    if (!plan.joined) {
        return;
    }
    const auto group = compounds.find(plan.owner.to_u64());
    if (group == compounds.end()) {
        return;
    }
    std::erase(group->second.children, target);
    auto *row = find_row(plan.owner);
    if (row == nullptr) {
        return;
    }
    auto &pieces = group->second.pieces;
    if (std::erase_if(pieces, [target](const auto &piece) { return piece.entity == target; }) == 0) {
        return;
    }
    if (contactPhase == contact_phase::AFTER_STEP) {
        collect_events();
        contactPhase = contact_phase::COLLECTED_EARLY;
    }
    const auto shape = assemble(plan.owner, pieces);
    if (shape == nullptr) {
        destroy_body(row->bodyId.GetIndex(), &deferred, true);
        mark_pending_create(plan.owner);
        return;
    }
    const auto before = support_state_of(*row);
    if (!joints.empty()) {
        release_joints(row->entity, false);
    }
    physicsSystem->GetBodyInterface().SetShape(row->bodyId, shape.GetPtr(), false, JPH::EActivation::Activate);
    apply_mass_properties(*row, row->mirror);
    reset_platform(row->entity);
    note_support_change(before, support_state_of(*row));
    wake_resting_bodies();
}

void physics_world::state::disconnect_sensor(child_collider &child) {
    if (child.sensorId.IsInvalid()) {
        return;
    }
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    auto *sensor = locks.TryGetBody(child.sensorId);
    auto *owner = locks.TryGetBody(child.ownerId);
    if (sensor != nullptr && owner != nullptr) {
        connections->exclude(*sensor, *owner, false);
    }
    child.sensorId = {};
    child.ownerId = {};
}

void physics_world::state::disconnect_sensors(JPH::BodyID id) {
    for (auto &entry : childColliders) {
        auto &child = entry.second;
        if (child.sensorId == id || child.ownerId == id) {
            disconnect_sensor(child);
        }
    }
}

void physics_world::state::connect_sensors() {
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    for (auto &[key, child] : childColliders) {
        if (!child.plan.sensor || !child.sensorId.IsInvalid()) {
            continue;
        }
        const auto *sensor = find_row(ecs::entity::from_u64(key));
        const auto *owner = find_row(child.plan.owner);
        if (sensor == nullptr || !sensor->isTrigger || owner == nullptr) {
            continue;
        }
        if (connections == nullptr) {
            connections = jolt::make_jolt_ref<joint_filter>();
        }
        child.sensorId = sensor->bodyId;
        child.ownerId = owner->bodyId;
        connections->exclude(*locks.TryGetBody(child.sensorId), *locks.TryGetBody(child.ownerId), true);
    }
}

}
