#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/components.h"
#include "conjure/physics/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/math/transform.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"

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
#include <set>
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

    // An unfinished load delays creation. A failed slot or a publication of the wrong type never can.
    [[nodiscard]] part_load load_state(const collider_set &set, motion_type motion) noexcept {
        part_load load = {};
        const auto classify = [&load](assets::asset_state state, u8 bit) {
            if (state == assets::asset_state::FAILED || state == assets::asset_state::LOADED) {
                load.failed |= bit;
            } else {
                load.pending |= bit;
            }
        };
        if (set.convex != nullptr && !set.convex->mesh.id().is_null() && set.convex->mesh.get() == nullptr) {
            classify(set.convex->mesh.state(), 1);
        }
        if (set.mesh != nullptr && motion != motion_type::DYNAMIC
          && plan_collider_body({.mesh = set.mesh}, motion, math::vec3(1.0f)).pending) {
            classify(set.mesh->mesh.state(), 2);
        }
        return load;
    }

    void watch_load(std::set<u64> &waiting, u64 key, part_load load) {
        if (load == part_load()) {
            waiting.erase(key);
        } else {
            waiting.insert(key);
        }
    }

    [[nodiscard]] shape_build_input available(shape_build_input input, part_load load) noexcept {
        const auto pending = load.pending | load.failed;
        if ((pending & 1) != 0) {
            input.convex = nullptr;
        }
        if ((pending & 2) != 0) {
            input.mesh = nullptr;
        }
        return input;
    }

    // Reuse even a refused leaf until one of its build inputs changes. A moving sibling must not cause
    // the same refusal to be logged every fixed step.
    [[nodiscard]] const shape_build_result &build_piece(
      const shape_build_input &input,
      part_geometry &geometry,
      shape_cache &cache
    ) {
        const u64 signature = collider_signature(input);
        const u32 convex = input.convex == nullptr ? 0 : input.convex->mesh.version();
        const u32 mesh = input.mesh == nullptr ? 0 : input.mesh->mesh.version();
        if (!geometry.valid || geometry.signature != signature || geometry.scale != input.scale
          || geometry.motion != input.motion || geometry.convexVersion != convex || geometry.meshVersion != mesh) {
            geometry.built = build_shape(input, cache);
            geometry.scale = input.scale;
            geometry.signature = signature;
            geometry.motion = input.motion;
            geometry.convexVersion = convex;
            geometry.meshVersion = mesh;
            geometry.valid = !geometry.built.pendingAsset;
        }
        return geometry.built;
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
                math::transform local = (*it)->to_transform();
                const auto rotation = collider_rotation(local.rotation);
                if (!rotation) {
                    plan.rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
                    plan.invalid = true;
                    return;
                }
                local.rotation = *rotation;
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
            plan.position = math::vec3(0.0f);
            plan.rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
            plan.scale = math::vec3(1.0f);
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
            plan.rotation = collider_rotation(plan.rotation).value_or(math::quat(1.0f, 0.0f, 0.0f, 0.0f));
            return;
        }
        const auto placement = math::transform::from_matrix(matrix);
        plan.rotation = placement.rotation;
        plan.scale = placement.scale;
    }

    // The child compound is outside any compound of colliders on that child.
    std::vector<one_way_surface> joined_surfaces(
      const JPH::Shape &shape,
      std::span<const compound_piece> pieces
    ) {
        std::vector<one_way_surface> result = {};
        const auto *compound = pieces.size() > 1 ? static_cast<const JPH::CompoundShape *>(&shape) : nullptr;
        for (u32 i = 0; i < pieces.size(); ++i) {
            const auto &piece = pieces[compound != nullptr ? compound->GetCompoundUserData(i) : 0];
            for (auto surface : piece.surfaces) {
                surface.normal = piece.rotation * surface.normal;
                surface.point = piece.position + piece.rotation * surface.point;
                surface.position = piece.position + piece.rotation * surface.position;
                surface.rotation = piece.rotation * surface.rotation;
                if (compound != nullptr) {
                    surface.prepend(compound->GetSubShapeIDFromIndex(static_cast<int>(i), {}));
                }
                result.push_back(surface);
            }
        }
        return result;
    }

    // One top-level entry per contributing object, even when the object has several colliders.
    // Its index stays with the entry if the acceleration structure changes the traversal order.
    [[nodiscard]] JPH::RefConst<JPH::Shape> assemble(
      const ecs::world &world,
      ecs::entity owner,
      std::span<const compound_piece> pieces,
      bool queryOnly
    ) {
        if (pieces.empty()) {
            return {};
        }
        const auto bits = static_cast<u32>(std::bit_width(pieces.size() - 1));
        JPH::StaticCompoundShapeSettings compound = {};
        for (usize i = 0; i < pieces.size(); ++i) {
            const auto &piece = pieces[i];
            if (bits >= 31 || piece.shape->GetSubShapeIDBitsRecursive() + bits > JPH::SubShapeID::MaxBits) {
                if (!queryOnly) {
                    CONJURE_LOG_WARN(
                      LOG_PHYSICS,
                      "entity {}: too many subshapes for child {}",
                      scene::label_of(world, owner),
                      scene::label_of(world, piece.entity)
                    );
                }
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
            if (!queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: child compound failed: {}",
                  scene::label_of(world, owner),
                  result.GetError().c_str()
                );
            }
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

// The same reverse path tracks dormant and joined parts, including scale above the owner.
// Keep the old parent edges until every affected user has been unlinked.
void physics_world::state::watch_folder_path(ecs::entity target) {
    if (!folderLinks) {
        ecs::query_desc desc = {};
        desc.with.set(ids.parent);
        desc.changed.set(ids.parent);
        folderLinks.emplace(*world, desc);
    }
    auto cursor = target;
    for (usize depth = 0; depth <= MAX_PART_DEPTH && world->is_alive(cursor); ++depth) {
        auto &node = folderPaths[cursor.to_u64()];
        if (node.users.contains(target.to_u64())) {
            break;
        }
        // A newly joined part may share a path that was dormant when its scale changed.
        const auto *parent = read<scene::parent>(cursor);
        const auto *local = read<scene::local_transform>(cursor);
        const auto *body = read_counting<rigid_body>(cursor);
        node.parent = parent != nullptr ? parent->value : ecs::NULL_ENTITY;
        node.local = local != nullptr ? local->to_transform() : math::transform();
        node.motion = body != nullptr ? body->motionType : motion_type::STATIC;
        node.users.insert(target.to_u64());
        if (node.parent.is_null()) {
            break;
        }
        cursor = node.parent;
    }
}

void physics_world::state::revisit_path(ecs::entity target) {
    // Unlink each affected child along its old path. The next push resolves its final path once.
    for (;;) {
        const auto found = folderPaths.find(target.to_u64());
        if (found == folderPaths.end()) {
            return;
        }
        const auto child = *found->second.users.begin();
        queue_child(child, childColliders[child]);
        auto cursor = child;
        for (usize depth = 0; depth <= MAX_PART_DEPTH; ++depth) {
            const auto link = folderPaths.find(cursor);
            if (link == folderPaths.end() || link->second.users.erase(child) == 0) {
                break;
            }
            cursor = link->second.parent.to_u64();
            if (link->second.users.empty()) {
                folderPaths.erase(link);
            }
        }
    }
}

void physics_world::state::check_folder_links(u64 since) {
    auto desc = folderLinks->desc();
    desc.sinceVersion = since;
    folderLinks->reset(desc);
    folderLinks->for_each_chunk([this](ecs::chunk_view &chunk) {
        const auto parents = chunk.get<const scene::parent>();
        const auto entities = chunk.entities();
        for (usize i = 0; i < parents.size(); ++i) {
            const auto watched = folderPaths.find(entities[i].to_u64());
            if (watched != folderPaths.end() && watched->second.parent != parents[i].value) {
                revisit_path(entities[i]);
            }
        }
    });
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
    const auto key = target.to_u64();
    queue_child(key, childColliders[key]);
}

void physics_world::state::queue_child(u64 key, child_collider &child) {
    if (!child.dirty) {
        child.dirty = true;
        changedChildren.push_back(key);
    }
}

// A pull stamps local_transform and rigid_body on every moving owner. Ignore the owner's
// translation, rotation, and velocity. Its geometry depends on scale and motion type.
void physics_world::state::check_part_changes(u64 since) {
    if (!partChanges) {
        ecs::query_desc desc = {};
        for (const auto id : {ids.box, ids.sphere, ids.capsule, ids.convex, ids.mesh,
          ids.material, ids.rigidBody, ids.localTransform}) {
            desc.changed.set(id);
        }
        partChanges.emplace(*world, desc);
    }
    auto desc = partChanges->desc();
    desc.sinceVersion = since;
    partChanges->reset(desc);
    partChanges->for_each_chunk([this, since](ecs::chunk_view &chunk) {
        const bool surface = chunk.column_version(ids.material) > since;
        const bool collider = chunk.column_version(ids.box) > since || chunk.column_version(ids.sphere) > since
          || chunk.column_version(ids.capsule) > since || chunk.column_version(ids.convex) > since
          || chunk.column_version(ids.mesh) > since;
        const auto poses = chunk.get_optional<const scene::local_transform>();
        const auto bodies = chunk.get_optional<const rigid_body>();
        const auto entities = chunk.entities();
        for (usize i = 0; i < entities.size(); ++i) {
            const auto found = folderPaths.find(entities[i].to_u64());
            if (found == folderPaths.end()) {
                continue;
            }
            auto &node = found->second;
            const bool motion = !bodies.empty() && node.motion != bodies[i].motionType;
            const bool placement = !poses.empty() && (node.local.scale != poses[i].scale || (bodies.empty()
              && (poses[i].position != node.local.position || poses[i].rotation != node.local.rotation)));
            if (!placement && !motion && !collider && !surface) {
                continue;
            }
            if (placement) {
                node.local = poses[i].to_transform();
            }
            if (motion) {
                node.motion = bodies[i].motionType;
            }
            for (const auto key : node.users) {
                const auto part = childColliders.find(key);
                if (part != childColliders.end()) {
                    queue_child(key, part->second);
                }
            }
        }
    });
}

void physics_world::state::remove_part(ecs::entity owner, u64 key) {
    waitingParts.erase(key);
    oneWay.hierarchy_changed();
    const auto entry = compounds.find(owner.to_u64());
    if (entry != compounds.end() && entry->second.children.erase(key) != 0 && entry->second.children.empty()) {
        emptyGroups.push_back(entry->first);
    }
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

void physics_world::state::resolve_children(ecs::command_buffer &deferred, u64 since) {
    if (!folderPaths.empty() && !childColliders.empty()) {
        check_part_changes(since);
    }
    // Publication does not stamp an ECS column. Poll only omitted or pending assets.
    for (const auto key : waitingOwners) {
        const auto target = ecs::entity::from_u64(key);
        const auto *body = read_counting<rigid_body>(target);
        if (body != nullptr && load_state(enabled_colliders(*world, target), body->motionType)
          != compounds.find(key)->second.load) {
            change_owner(target);
        }
    }
    for (const auto key : waitingParts) {
        auto &child = childColliders.find(key)->second;
        const auto solids = enabled_colliders(*world, ecs::entity::from_u64(key)).matching(false);
        if (load_state(solids, child.plan.motion) != child.load) {
            queue_child(key, child);
        }
    }
    // Process edits in full handle order, independent of their chunk or observer order.
    std::sort(changedChildren.begin(), changedChildren.end());
    for (const auto key : changedChildren) {
        const auto it = childColliders.find(key);
        if (it == childColliders.end()) {
            continue;   // Destroyed between the edit and the push.
        }
        const auto target = ecs::entity::from_u64(key);
        auto &child = it->second;
        child.dirty = false;
        const auto previous = child.plan;
        const auto set = enabled_colliders(*world, target);
        const auto plan = plan_child_colliders(*world, target, set);
        const auto solids = set.matching(false);
        const auto signature = plan.joined ? collider_signature(with_set({}, solids)) : 0;
        if (previous.owner != plan.owner || previous.sensor != plan.sensor) {
            disconnect_sensor(target.to_u64(), child);
        }
        if (!platforms.empty() && previous.joined && plan.joined && previous.owner != plan.owner) {
            reset_platform(previous.owner);
            reset_platform(plan.owner);
        }
        if (previous.joined && (!plan.joined || previous.owner != plan.owner)) {
            remove_part(previous.owner, key);
            change_owner(previous.owner);
        }
        if (plan.joined) {
            if (!previous.joined || previous.owner != plan.owner) {
                compounds[plan.owner.to_u64()].children.insert(key);
                oneWay.hierarchy_changed();
            }
            if (previous != plan || child.signature != signature
              || (child.load != part_load() && load_state(solids, plan.motion) != child.load)) {
                change_owner(plan.owner);
            }
            if (previous.owner != plan.owner) {
                child.surfaceWarning = false;
                child.shearWarning = false;
                child.invalidWarning = false;
                child.failedWarning = 0;
            }
            const auto *surface = read_counting<physics_material>(target);
            const auto *owner = read_counting<physics_material>(plan.owner);
            const bool conflict = surface != nullptr && *surface != (owner != nullptr ? *owner : physics_material());
            if (!queryOnly && conflict && !child.surfaceWarning) {
                CONJURE_LOG_WARN(LOG_PHYSICS, "child {} uses the physics material of body {}", target, plan.owner);
            }
            child.surfaceWarning = conflict;
        } else if (!queryOnly && !plan.owner.is_null() && solids.any() && previous != plan) {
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
        if (previous.joined && !plan.joined) {
            child.geometry = {};
        }
        child.plan = plan;
        child.signature = signature;
        if (plan.sensor && child.sensorId.IsInvalid()) {
            waitingSensors.insert(key);
        } else if (!plan.sensor) {
            waitingSensors.erase(key);
        }
        if (set.any() && world->has_raw(target, ids.parent)) {
            watch_folder_path(target);
        }
        if (plan.owner.is_null()) {
            childColliders.erase(it);
        }
    }
    changedChildren.clear();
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
    group.retired = 0;
    if (creating && group.children.empty()) {
        return build_shape(input, shapes);
    }
    // Resolve waiting inputs before building or warning about any piece. Remember failed IDs too,
    // so a later successful publication restores a previously omitted collider.
    group.load = load_state({.convex = input.convex, .mesh = input.mesh}, input.motion);
    watch_load(waitingOwners, key, group.load);
    bool waiting = group.load.pending != 0;
    for (const auto childKey : group.children) {
        const auto entity = ecs::entity::from_u64(childKey);
        auto &part = childColliders.find(childKey)->second;
        const auto solids = enabled_colliders(*world, entity).matching(false);
        part.sources = {};
        if (solids.convex != nullptr) {
            part.sources.convexAsset = solids.convex->mesh.id();
            part.sources.convexVersion = solids.convex->mesh.version();
        }
        if (solids.mesh != nullptr && input.motion != motion_type::DYNAMIC) {
            part.sources.meshAsset = solids.mesh->mesh.id();
            part.sources.meshVersion = solids.mesh->mesh.version();
        }
        part.load = part.plan.invalid ? part_load() : load_state(solids, input.motion);
        watch_load(waitingParts, childKey, part.load);
        waiting |= part.load.pending != 0;
    }
    if (creating && waiting) {
        return {.hasCollider = true, .pendingAsset = true};
    }
    if (!queryOnly && group.load.failed != 0 && group.failedWarning != group.load.failed) {
        CONJURE_LOG_WARN(LOG_PHYSICS, "body {}: skipped unavailable collision asset",
          scene::label_of(*world, input.entity));
    }
    group.failedWarning = group.load.failed;
    auto result = build_piece(available(input, group.load), group.geometry, shapes);
    // Keep the omitted sources on the row even after the compound record goes away.
    const auto omitted = group.load.pending | group.load.failed;
    if ((omitted & 1) != 0) {
        result.convexAsset = input.convex->mesh.id();
    }
    if ((omitted & 2) != 0) {
        result.meshAsset = input.mesh->mesh.id();
    }
    if (group.children.empty()) {
        // The last child left a live assembly. Keep the ready owner geometry, but
        // never use the old compound as a fallback for a refused replacement.
        result.refused = false;
        if (waiting && result.shape == nullptr) {
            result.pendingAsset = true;
            result.hasCollider = true;
        }
        return result;
    }
    group.jointScale = finite_vector(input.scale) && input.scale.x != 0.0f && input.scale.y != 0.0f
        && input.scale.z != 0.0f ? input.scale : math::vec3(1.0f);
    if (result.shape != nullptr) {
        if (result.shape->GetSubType() != JPH::EShapeSubType::Scaled) {
            group.jointScale = math::vec3(1.0f);
        }
        compound_piece own = {};
        own.entity = input.entity;
        own.shape = result.shape;
        own.surfaces = std::move(result.surfaces);
        group.pieces.push_back(std::move(own));
    }
    for (const auto childKey : group.children) {
        const auto entity = ecs::entity::from_u64(childKey);
        auto &part = childColliders.find(childKey)->second;
        const auto &plan = part.plan;
        if (!queryOnly && ((plan.unscaled && !part.shearWarning) || (plan.invalid && !part.invalidWarning))) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "entity {}: child {} {} (INVALID_SHAPE_SCALE)",
              scene::label_of(*world, plan.owner),
              scene::label_of(*world, entity),
              plan.invalid ? "has invalid geometry, ignored" : "has unsupported scale, built unscaled"
            );
        }
        part.shearWarning = plan.unscaled;
        part.invalidWarning = plan.invalid;
        if (!queryOnly && part.load.failed != 0 && part.failedWarning != part.load.failed) {
            CONJURE_LOG_WARN(LOG_PHYSICS, "body {}: child {} skipped unavailable collision asset",
              scene::label_of(*world, plan.owner), scene::label_of(*world, entity));
        }
        part.failedWarning = part.load.failed;
        if (plan.invalid) {
            continue;
        }
        const auto solids = enabled_colliders(*world, entity).matching(false);
        auto leaf = with_set(input, solids);
        leaf.entity = entity;
        leaf.scale = plan.scale;
        const auto &built = build_piece(available(leaf, part.load), part.geometry, shapes);
        if (built.shape != nullptr) {
            group.pieces.push_back({entity, plan.position, plan.rotation, built.shape, false, built.surfaces});
        }
    }
    result.hasCollider = true;
    result.isTrigger = false;
    result.pendingAsset = waiting && group.pieces.empty();
    result.refused = false;
    result.leafKey = 0;
    result.shape = assemble(*world, input.entity, group.pieces, queryOnly);
    if (result.shape != nullptr) {
        result.surfaces = joined_surfaces(*result.shape, group.pieces);
    } else {
        group.pieces.clear();
    }
    return result;
}

// Keep the installed subshape indices valid for read-only queries. Removed pieces are
// invisible immediately. A push or step replaces the shape once for all the removals.
void physics_world::state::retire_child(
  ecs::entity target, ecs::command_buffer &deferred, ecs::component_id removed
) {
    const auto found = childColliders.find(target.to_u64());
    if (found == childColliders.end()) {
        return;
    }
    auto &child = found->second;
    const auto plan = child.plan;
    if (removed.is_valid()) {
        if (!plan.joined) {
            return;
        }
        // The observer can still see the component being removed.
        auto set = enabled_colliders(*world, target);
        if (removed == ids.box) {
            set.box = nullptr;
        } else if (removed == ids.sphere) {
            set.sphere = nullptr;
        } else if (removed == ids.capsule) {
            set.capsule = nullptr;
        } else if (removed == ids.convex) {
            set.convex = nullptr;
        } else if (removed == ids.mesh) {
            set.mesh = nullptr;
        }
        if (set.matching(false).any()) {
            return;
        }
        child.plan.joined = false;
        child.plan.sensor = set.matching(true).any();
    } else {
        child.plan = {};
    }
    if (!child.plan.sensor) {
        waitingSensors.erase(target.to_u64());
        disconnect_sensor(target.to_u64(), child);
    }
    if (!plan.joined) {
        return;
    }
    remove_part(plan.owner, target.to_u64());
    const auto entry = compounds.find(plan.owner.to_u64());
    auto *row = find_row(plan.owner);
    if (entry == compounds.end() || row == nullptr) {
        return;
    }
    auto &group = entry->second;
    // Child pieces follow the optional owner in handle order, as in resolve_children.
    auto &pieces = group.pieces;
    auto first = pieces.begin();
    if (first != pieces.end() && first->entity == plan.owner) {
        ++first;
    }
    const auto part = std::lower_bound(first, pieces.end(), target.to_u64(), [](const auto &piece, u64 key) {
        return piece.entity.to_u64() < key;
    });
    if (part == pieces.end() || part->entity != target || part->retired) {
        return;
    }
    if (contactPhase == contact_phase::AFTER_STEP) {
        collect_events();
        contactPhase = contact_phase::COLLECTED_EARLY;
    }
    part->retired = true;
    ++group.retired;
    if (group.retired == pieces.size()) {
        retiredGroups.erase(plan.owner.to_u64());
        destroy_for_piece_change(*row, &deferred);
        mark_pending_create(plan.owner);
        return;
    }
    retiredGroups.insert(plan.owner.to_u64());
}

void physics_world::state::flush_retired() {
    for (const auto key : retiredGroups) {
        auto *row = find_row(ecs::entity::from_u64(key));
        const auto entry = compounds.find(key);
        if (row == nullptr || entry == compounds.end()) {
            continue;
        }
        auto &group = entry->second;
        std::erase_if(group.pieces, [](const auto &piece) { return piece.retired; });
        group.retired = 0;
        const auto shape = assemble(*world, row->entity, group.pieces, queryOnly);
        if (shape == nullptr) {
            destroy_for_piece_change(*row, nullptr);
            mark_pending_create(ecs::entity::from_u64(key));
            continue;
        }
        const auto before = support_state_of(*row);
        if (!joints.empty()) {
            update_joint_shape(*row, *shape);
        }
        if (!platforms.empty()) {
            shift_platform_center(row->entity, before, *shape);
        }
        oneWay.before_reshape(row->bodyId);
        physicsSystem->GetBodyInterface().SetShape(row->bodyId, shape.GetPtr(), false, JPH::EActivation::Activate);
        oneWay.install(row->bodyId, joined_surfaces(*shape, group.pieces));
        apply_mass_properties(*row, row->mirror);
        note_support_change(before, support_state_of(*row));
    }
    retiredGroups.clear();
    wake_resting_bodies();
}

void physics_world::state::disconnect_sensor(u64 key, child_collider &child) {
    if (child.sensorId.IsInvalid()) {
        return;
    }
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    auto *sensor = locks.TryGetBody(child.sensorId);
    auto *owner = locks.TryGetBody(child.ownerId);
    if (sensor != nullptr && owner != nullptr) {
        connections->exclude(*sensor, *owner, false);
    }
    sensorsByOwner.erase({child.ownerId.GetIndexAndSequenceNumber(), key});
    child.sensorId = {};
    child.ownerId = {};
    if (child.plan.sensor) {
        waitingSensors.insert(key);
    }
}

void physics_world::state::disconnect_sensors(const body_record &row) {
    const auto key = row.entity.to_u64();
    const auto sensor = childColliders.find(key);
    if (sensor != childColliders.end() && sensor->second.sensorId == row.bodyId) {
        disconnect_sensor(key, sensor->second);
    }
    const u32 owner = row.bodyId.GetIndexAndSequenceNumber();
    auto it = sensorsByOwner.lower_bound({owner, 0});
    while (it != sensorsByOwner.end() && it->first == owner) {
        // Disconnect erases this pair, so take the next one first.
        const auto child = childColliders.find(it->second);
        ++it;
        disconnect_sensor(child->first, child->second);
    }
}

void physics_world::state::connect_sensors() {
    const auto &locks = physicsSystem->GetBodyLockInterfaceNoLock();
    for (auto it = waitingSensors.begin(); it != waitingSensors.end();) {
        const auto key = *it;
        auto &child = childColliders.find(key)->second;
        const auto *sensor = find_row(ecs::entity::from_u64(key));
        const auto *owner = find_row(child.plan.owner);
        if (sensor == nullptr || !sensor->isTrigger || owner == nullptr) {
            ++it;
            continue;
        }
        it = waitingSensors.erase(it);
        if (connections == nullptr) {
            connections = jolt::make_jolt_ref<joint_filter>();
        }
        sensorsByOwner.emplace(owner->bodyId.GetIndexAndSequenceNumber(), key);
        child.sensorId = sensor->bodyId;
        child.ownerId = owner->bodyId;
        connections->exclude(*locks.TryGetBody(child.sensorId), *locks.TryGetBody(child.ownerId), true);
    }
}

}
