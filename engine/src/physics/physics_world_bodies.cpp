#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/components.h"
#include "conjure/physics/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/log.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"

#include <Jolt/Geometry/AABox.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/AllowedDOFs.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Body/MotionQuality.h>
#include <Jolt/Physics/Body/MotionType.h>
#include <Jolt/Physics/EActivation.h>

#include <Jolt/Physics/Body/MassProperties.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

#include <algorithm>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace conjure::physics {

namespace {

    constexpr u32 HIERARCHY_WALK_LIMIT = 64;

    // Like the shape cache key, a build uses the version resident during this push. After a refusal or
    // while parked, track all named assets so that a new publish can make the same colliders buildable.
    [[nodiscard]] collider_assets collision_sources(
      const shape_build_input &input,
      const shape_build_result *built = nullptr
    ) noexcept {
        collider_assets sources = {};
        if (input.convex != nullptr) {
            sources.convexAsset = built != nullptr ? built->convexAsset : input.convex->mesh.id();
            sources.convexVersion = input.convex->mesh.version();
        }
        if (input.mesh != nullptr) {
            sources.meshAsset = built != nullptr ? built->meshAsset : input.mesh->mesh.id();
            sources.meshVersion = input.mesh->mesh.version();
        }
        return sources;
    }

    [[nodiscard]] JPH::EMotionType to_jolt(motion_type motion) noexcept {
        switch (motion) {
            case motion_type::STATIC:
                return JPH::EMotionType::Static;
            case motion_type::KINEMATIC:
                return JPH::EMotionType::Kinematic;
            case motion_type::DYNAMIC:
                return JPH::EMotionType::Dynamic;
        }
        return JPH::EMotionType::Static;
    }

    /// <summary>
    /// True for a static trigger (code sweep F408). To Jolt it is a kinematic sensor that stays active, so
    /// it goes on seeing a body that fell asleep inside it; a static sensor loses that contact (the comment
    /// on JPH::Body::SetIsSensor). To the engine it stays a static body in every other respect.
    /// </summary>
    [[nodiscard]] constexpr bool is_static_sensor(motion_type motion, bool isTrigger) noexcept {
        return motion == motion_type::STATIC && isTrigger;
    }

    /// <summary>
    /// The motion type Jolt holds for a body: the engine's, except for a static trigger (is_static_sensor).
    /// </summary>
    [[nodiscard]] JPH::EMotionType to_jolt(motion_type motion, bool isTrigger) noexcept {
        return is_static_sensor(motion, isTrigger) ? JPH::EMotionType::Kinematic : to_jolt(motion);
    }

    /// <summary>
    /// The degrees of freedom the lock flags leave; everything when they would leave none.
    /// </summary>
    [[nodiscard]] JPH::EAllowedDOFs allowed_dofs(
      rigid_body_flags flags,
      const ecs::world &world,
      ecs::entity entity,
      bool queryOnly
    ) {
        using JPH::EAllowedDOFs;
        JPH::uint8 bits = static_cast<JPH::uint8>(EAllowedDOFs::All);
        const auto clear = [&bits](EAllowedDOFs dof) {
            bits = static_cast<JPH::uint8>(bits & static_cast<JPH::uint8>(~static_cast<JPH::uint8>(dof)));
        };
        if (has_flag(flags, rigid_body_flags::LOCK_ROTATION) || has_flag(flags, rigid_body_flags::LOCK_ROTATION_X)) {
            clear(EAllowedDOFs::RotationX);
        }
        if (has_flag(flags, rigid_body_flags::LOCK_ROTATION) || has_flag(flags, rigid_body_flags::LOCK_ROTATION_Y)) {
            clear(EAllowedDOFs::RotationY);
        }
        if (has_flag(flags, rigid_body_flags::LOCK_ROTATION) || has_flag(flags, rigid_body_flags::LOCK_ROTATION_Z)) {
            clear(EAllowedDOFs::RotationZ);
        }
        if (has_flag(flags, rigid_body_flags::LOCK_TRANSLATION_X)) {
            clear(EAllowedDOFs::TranslationX);
        }
        if (has_flag(flags, rigid_body_flags::LOCK_TRANSLATION_Y)) {
            clear(EAllowedDOFs::TranslationY);
        }
        if (has_flag(flags, rigid_body_flags::LOCK_TRANSLATION_Z)) {
            clear(EAllowedDOFs::TranslationZ);
        }
        if (bits == static_cast<JPH::uint8>(EAllowedDOFs::None)) {
            if (!queryOnly) {
                CONJURE_LOG_WARN(
                  LOG_PHYSICS,
                  "entity {}: every degree of freedom locked; locks ignored",
                  scene::label_of(world, entity)
                );
            }
            return EAllowedDOFs::All;
        }
        return static_cast<EAllowedDOFs>(bits);
    }

    /// <summary>
    /// The lock flags among 'flags'.
    /// </summary>
    [[nodiscard]] constexpr rigid_body_flags lock_flags(rigid_body_flags flags) noexcept {
        return flags
          & (rigid_body_flags::LOCK_ROTATION | rigid_body_flags::LOCK_ROTATION_X | rigid_body_flags::LOCK_ROTATION_Y
            | rigid_body_flags::LOCK_ROTATION_Z | rigid_body_flags::LOCK_TRANSLATION_X
            | rigid_body_flags::LOCK_TRANSLATION_Y | rigid_body_flags::LOCK_TRANSLATION_Z);
    }

    /// <summary>
    /// Copies into a row's mirror the rigid_body fields a rebuild with the flags 'applied' gave Jolt, and no
    /// other (code sweep F058): the motion type and layer with MOTION or LAYER, mass, damping, gravity factor
    /// and velocity limit with PROPERTIES, the flags only with both (each reads some of them), the velocities
    /// and the sleep state never. apply_rebuilds runs before push_changed_components compares the rigid_body,
    /// and a rebuild that a collider or a physics_material asked for says nothing about the rest of it: a
    /// whole copy would make a velocity or motion type written in the same frame look applied.
    /// </summary>
    void mirror_applied_fields(rigid_body &mirror, const rigid_body &authored, record_dirty_flags applied) noexcept {
        const bool motion = has_flag(applied, record_dirty_flags::MOTION)
          || has_flag(applied, record_dirty_flags::LAYER);
        const bool properties = has_flag(applied, record_dirty_flags::PROPERTIES);
        if (motion) {
            mirror.motionType = authored.motionType;
            mirror.layer = authored.layer;
        }
        if (properties) {
            mirror.mass = authored.mass;
            mirror.linearDamping = authored.linearDamping;
            mirror.angularDamping = authored.angularDamping;
            mirror.gravityFactor = authored.gravityFactor;
            mirror.maxLinearVelocity = authored.maxLinearVelocity;
        }
        if (motion && properties) {
            mirror.flags = authored.flags;
        }
    }

    /// <summary>
    /// The rigid_body a collider-only entity behaves as: an implicit static body (P8) that never
    /// changes motion type, so a rebuild compares against STATIC instead of the DYNAMIC default.
    /// </summary>
    [[nodiscard]] rigid_body implicit_static_defaults() noexcept {
        rigid_body defaults = {};
        defaults.motionType = motion_type::STATIC;
        defaults.flags = rigid_body_flags::NONE;
        return defaults;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Observers

void physics_world::state::install_observers() {
    const auto added = [this](ecs::world &, ecs::entity target, ecs::component_id id, ecs::command_buffer &deferred) {
        on_component_added(target, id, deferred);
    };
    const auto removed = [this](ecs::world &, ecs::entity target, ecs::component_id id, ecs::command_buffer &deferred) {
        on_component_removed(target, id, deferred);
    };
    const ecs::component_id watched[] = {
        ids.rigidBody, ids.box, ids.sphere, ids.capsule, ids.convex, ids.mesh, ids.material,
        ids.character, ids.parent, ids.jointId, ids.platformId, ids.localTransform
    };
    for (const ecs::component_id id : watched) {
        observers.push_back(world->observe(id, ecs::component_event::ADDED, added));
        observers.push_back(world->observe(id, ecs::component_event::REMOVED, removed));
    }
    // A disabled component reports removal first, then the addition of its off tag.
    const auto jointOff = world->registry().info(ids.jointId).offTag;
    observers.push_back(world->observe(jointOff, ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          track_joint(target, true);
      }));
    const auto switchedOff = [this](
      ecs::world &,
      ecs::entity target,
      ecs::component_id,
      ecs::command_buffer &deferred
    ) {
        on_entity_switched_off(target, deferred);
    };
    const auto switchedOn = [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
        on_entity_switched_on(target);
    };
    for (const ecs::component_id tag : {ids.disabled, ids.inactive}) {
        observers.push_back(world->observe(tag, ecs::component_event::ADDED, switchedOff));
        observers.push_back(world->observe(tag, ecs::component_event::REMOVED, switchedOn));
    }
    observers.push_back(world->observe_destroyed([this](
      ecs::world &,
      ecs::entity target,
      ecs::command_buffer &deferred
    ) {
        on_entity_destroyed(target, deferred);
    }));
}

void physics_world::state::remove_observers() {
    for (const ecs::observer_id id : observers) {
        world->unobserve(id);
    }
    observers.clear();
}

void physics_world::state::on_component_added(ecs::entity target, ecs::component_id id, ecs::command_buffer &deferred) {
    if (!folderPaths.empty() && (id == ids.rigidBody || id == ids.parent || id == ids.character
      || id == ids.material || id == ids.localTransform || ids.is_collider(id))) {
        revisit_path(target);
    }
    if (id == ids.localTransform) {
        return;
    }
    track_child(target, id);
    if (id == ids.platformId) {
        track_platform(target, true);
        return;
    }
    if (id == ids.jointId) {
        track_joint(target);
        return;
    }
    body_record *row = find_row(target);
    if (id == ids.parent) {
        oneWay.hierarchy_changed();
        if (row != nullptr) {
            row->hasParent = true;
            listed_row_changed(*row);
        }
        return;
    }
    if (id == ids.material) {
        if (row != nullptr) {
            mark_rebuild(target, record_dirty_flags::PROPERTIES);
        }
        return;
    }
    if (row != nullptr) {
        if (id == ids.character && row->kind == record_kind::BODY) {
            // 2.3: the character wins over the rigid_body / colliders that already made a body, so
            // that body goes and the next push creates the character (and logs the conflict).
            destroy_body(static_cast<u32>(row - records.data()), nullptr, true);
            mark_pending_create(target);
            add_interpolated(target, deferred);
            return;
        }
        if (id == ids.rigidBody && row->kind == record_kind::CHARACTER) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "entity {}: rigid_body added to a character (CONFLICTING_BODY_COMPONENTS); the character wins",
              scene::label_of(*world, target)
            );
        }
        mark_rebuild(target, record_dirty_flags::SHAPE | record_dirty_flags::PROPERTIES | record_dirty_flags::MOTION);
        return;
    }
    if (is_entity_off(target)) {
        // It gets its body when it is on (on_entity_switched_on).
        return;
    }
    mark_pending_create(target);
    if (id == ids.character) {
        add_interpolated(target, deferred);
        return;
    }
    if (id == ids.rigidBody) {
        // Given now and not with the body: the push that makes a kinematic body that follows its transform
        // also writes that body's first poses, and a component queued by the same push would not be there
        // for them. The push takes it away again from an entity it finds no body for (#349: park, and
        // create_body and create_character where they return without one).
        const rigid_body *body = read_counting<rigid_body>(target);
        if (body != nullptr && body->motionType != motion_type::STATIC) {
            add_interpolated(target, deferred);
        }
    }
}

void physics_world::state::on_component_removed(
  ecs::entity target,
  ecs::component_id id,
  ecs::command_buffer &deferred
) {
    if (id == ids.platformId) {
        track_platform(target, false);
        return;
    }
    if (id == ids.jointId) {
        release_joints(target, true);
        return;
    }
    if (!folderPaths.empty() && (id == ids.rigidBody || id == ids.parent || id == ids.character
      || id == ids.material || id == ids.localTransform || ids.is_collider(id))) {
        revisit_path(target);
    }
    if (id == ids.localTransform) {
        return;
    }
    // Only what is on can go, or be switched off.
    if (id == ids.rigidBody) {
        if (!suspended.empty()) {
            suspended.erase(target);
        }
        forget_told_off(target, switched_off_part::RIGID_BODY);
    } else if (id == ids.character) {
        forget_told_off(target, switched_off_part::CHARACTER);
    }
    body_record *row = find_row(target);
    if (id == ids.parent) {
        oneWay.hierarchy_changed();
        if (row != nullptr) {
            listed_row_changed(*row);
            row->hasParent = false;
        }
        return;
    }
    if (id == ids.material) {
        if (row != nullptr) {
            mark_rebuild(target, record_dirty_flags::PROPERTIES);
        }
        return;
    }
    if (!childColliders.empty() && ids.is_collider(id)) {
        retire_child(target, deferred, id);
    }
    ecs::component_mask remaining = world->active_mask_of(target);
    remaining.clear(id);
    const bool bodyRemains = remaining.test(ids.rigidBody) || remaining.test(ids.character) || remaining.test(ids.box)
      || remaining.test(ids.sphere) || remaining.test(ids.capsule) || remaining.test(ids.convex)
      || remaining.test(ids.mesh);

    if (row == nullptr) {
        if (!bodyRemains && is_pending(target)) {
            withdraw_pending(target);
            remove_interpolated(target, deferred);
        } else if (bodyRemains && parked.contains(target)) {
            // What is left may make a body (a rigid_body that goes leaves a mesh_collider static): the next
            // flush tries again.
            mark_pending_create(target);
        }
        return;
    }
    if (id == ids.character && bodyRemains) {
        // The character goes; the remaining rigid_body / colliders become an ordinary body at the next
        // push. interpolated_transform stays for that body unless it is static; create_body takes it away
        // when the push makes no body.
        destroy_body(static_cast<u32>(row - records.data()), nullptr, true);
        mark_pending_create(target);
        const rigid_body *body = read_counting<rigid_body>(target);
        if (body == nullptr || body->motionType == motion_type::STATIC) {
            remove_interpolated(target, deferred);
        }
        return;
    }
    if (id == ids.character || !bodyRemains) {
        destroy_body(static_cast<u32>(row - records.data()), &deferred, true);
        return;
    }
    record_dirty_flags dirty = record_dirty_flags::SHAPE | record_dirty_flags::PROPERTIES | record_dirty_flags::MOTION;
    if (id == ids.rigidBody) {
        // A new component can arrive before the rebuild. An intervening object switch must not
        // save the old row's wake state or one-step speeds against that new component.
        dirty |= record_dirty_flags::RIGID_BODY_REMOVED;
    }
    mark_rebuild(target, dirty);
}

void physics_world::state::forget_told_off(ecs::entity target, switched_off_part part) noexcept {
    if (toldOff.empty()) {
        return;
    }
    if (const auto told = toldOff.find(target); told != toldOff.end()) {
        told->second &= ~(1u << static_cast<u32>(part));
    }
}

void physics_world::state::forget_told_entity_off(ecs::entity target) noexcept {
    if (!toldOff.empty() && !(world->has_raw(target, ids.disabled) && world->has_raw(target, ids.inactive))) {
        forget_told_off(target, switched_off_part::ENTITY);
    }
}

// A switch or loss of the last child shape can recreate the same rigid body. Its
// initial sleep flag and the velocities of a completed move must not replay.
void physics_world::state::suspend_motion(const body_record &row, bool piecesChanged) {
    if (row.kind != record_kind::BODY || row.motion == motion_type::STATIC
      || has_flag(row.dirty, record_dirty_flags::RIGID_BODY_REMOVED)) {
        return;
    }
    const auto *platform = piecesChanged && !platforms.empty() ? platform_of(row.entity) : nullptr;
    const bool saveSleep = has_flag(row.mirror.flags, rigid_body_flags::START_ASLEEP);
    if ((platform == nullptr && !row.showsMoveLinear && !row.showsMoveAngular && !saveSleep)
      || !world->is_component_enabled(row.entity, ids.rigidBody)) {
        return;
    }
    suspended_motion saved = {};
    saved.linear = row.mirror.linearVelocity;
    saved.angular = row.mirror.angularVelocity;
    saved.expireLinear = row.showsMoveLinear;
    saved.expireAngular = row.showsMoveAngular;
    // A new shape wakes its owner, just as SetShape does when the body survives.
    saved.wasAwake = piecesChanged || is_awake(row);
    if (platform != nullptr && platform->id == row.bodyId) {
        const auto *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row.bodyId);
        if (body != nullptr) {
            saved.platformId = row.bodyId;
            saved.platformCenter = jolt::from_jolt(body->GetShape()->GetCenterOfMass());
        }
    }
    suspended.insert_or_assign(row.entity, saved);
}

void physics_world::state::destroy_for_piece_change(const body_record &row, ecs::command_buffer *deferred) {
    suspend_motion(row, true);
    destroy_body(row.bodyId.GetIndex(), deferred, true);
}

void physics_world::state::on_entity_switched_off(ecs::entity target, ecs::command_buffer &deferred) {
    if (!folderPaths.empty()) {
        revisit_path(target);
    }
    if (!childColliders.empty()) {
        retire_child(target, deferred);
    }
    if (!joints.empty()) {
        suspend_joints(target);
    }
    // A pending prefab child can already have warned about its disabled parent. The delayed inactive
    // tag continues the same switch, so it must not rearm that warning.
    if (!toldOff.empty() && (!is_pending(target) || !has_disabled_parent(target))) {
        forget_told_entity_off(target);
    }
    const body_record *row = find_row(target);
    if (row != nullptr) {
        if (contactPhase == contact_phase::AFTER_STEP) {
            // Raw contacts have body IDs. Finish the step while both IDs still have rows, once even if
            // the switch takes a whole hierarchy away. Destruction below owes the next step an EXIT.
            collect_events();
            contactPhase = contact_phase::COLLECTED_EARLY;
        }
        suspend_motion(*row, false);
        destroy_body(static_cast<u32>(row - records.data()), &deferred, true);
        return;
    }
    if (is_pending(target)) {
        withdraw_pending(target);
        remove_interpolated(target, deferred);
    }
}

void physics_world::state::on_entity_switched_on(ecs::entity target) {
    if (!folderPaths.empty()) {
        revisit_path(target);
    }
    forget_told_entity_off(target);
    const ecs::component_mask mask = world->active_mask_of(target);
    if (mask.test(ids.rigidBody) || mask.test(ids.character) || mask.test(ids.box) || mask.test(ids.sphere)
      || mask.test(ids.capsule) || mask.test(ids.convex) || mask.test(ids.mesh)) {
        // Nothing gives it interpolated_transform here: until the push makes the body the entity is drawn at its
        // transform, where that body will be.
        mark_pending_create(target);
    }
}

void physics_world::state::on_entity_destroyed(ecs::entity target, ecs::command_buffer &deferred) {
    invalidPlacements.erase(target.to_u64());
    oneWay.entity_destroyed(target);
    if (!folderPaths.empty()) {
        revisit_path(target);
    }
    if (!childColliders.empty()) {
        retire_child(target, deferred);
        childColliders.erase(target.to_u64());
    }
    compounds.erase(target.to_u64());
    waitingOwners.erase(target.to_u64());
    if (!suspended.empty()) {
        suspended.erase(target);
    }
    if (!toldOff.empty()) {
        toldOff.erase(target);
    }
    body_record *row = find_row(target);
    if (row != nullptr) {
        // The entity dies right after this callback, so no interpolated_transform edit is queued.
        destroy_body(static_cast<u32>(row - records.data()), nullptr, true);
        return;
    }
    withdraw_pending(target);
}

void physics_world::state::mark_pending_create(ecs::entity target) {
    const auto found = rowOfEntity.find(target);
    if (found != rowOfEntity.end()) {
        if (found->second == WITHDRAWN_ROW) {
            // The pendingCreate entry is still there: it becomes live again.
            found->second = PENDING_ROW;
        } else if (found->second == PARKED_ROW) {
            // A parked entity has no pendingCreate entry.
            found->second = PENDING_ROW;
            parked.erase(target);
            pendingCreate.push_back(target);
        }
        return;
    }
    rowOfEntity.try_emplace(target, PENDING_ROW);
    pendingCreate.push_back(target);
}

void physics_world::state::withdraw_pending(ecs::entity target) {
    const auto found = rowOfEntity.find(target);
    if (found == rowOfEntity.end()) {
        return;
    }
    if (found->second == PENDING_ROW) {
        found->second = WITHDRAWN_ROW;
    } else if (found->second == PARKED_ROW) {
        // No pendingCreate entry for a flush to drop: the entity is forgotten here.
        rowOfEntity.erase(found);
        parked.erase(target);
    }
}

void physics_world::state::park(ecs::entity target, const shape_build_input &input, ecs::command_buffer &deferred) {
    parked_body record = {};
    record.colliderSignature = collider_signature(input);
    record.motion = input.motion;
    record.sources = collision_sources(input);
    parked.insert_or_assign(target, record);
    rowOfEntity.insert_or_assign(target, PARKED_ROW);
    // Queued without looking for the component, unlike remove_interpolated(): the add that gives it can still
    // wait in this buffer (a body created and replaced in one push), and the flush lets a later removal
    // cancel it. A removal of a component the entity does not carry does nothing.
    deferred.remove_raw(target, ids.interpolatedTransform);
}

void physics_world::state::retry_parked(ecs::entity target, const shape_build_input &colliders, motion_type motion) {
    const auto found = parked.find(target);
    if (found == parked.end()) {
        return;
    }
    if (found->second.motion == motion && found->second.colliderSignature == collider_signature(colliders)) {
        // The chunk was stamped for another row, or the same values were written again.
        return;
    }
    mark_pending_create(target);
}

void physics_world::state::mark_rebuild(ecs::entity target, record_dirty_flags flags) {
    body_record *row = find_row(target);
    if (row == nullptr) {
        return;
    }
    if (row->dirty == record_dirty_flags::NONE) {
        pendingRebuild.push_back(target);
    }
    row->dirty |= flags;
}

void physics_world::state::add_interpolated(ecs::entity target, ecs::command_buffer &deferred) {
    if (world->has_raw(target, ids.interpolatedTransform)) {
        return;
    }
    // Seeded with the current world pose: scene propagation renders an entity that carries the component
    // from it alone, so a default value would show the body at the origin until its first pull.
    const auto pose = collider_pose(*world, target);
    if (!pose) {
        return;
    }
    scene::interpolated_transform initial = {};
    initial.current = *pose;
    initial.previous = initial.current;
    deferred.add_raw(
      target,
      ids.interpolatedTransform,
      std::as_bytes(std::span<const scene::interpolated_transform>(&initial, 1))
    );
}

void physics_world::state::remove_interpolated(ecs::entity target, ecs::command_buffer &deferred) {
    if (!world->has_raw(target, ids.interpolatedTransform)) {
        return;
    }
    deferred.remove_raw(target, ids.interpolatedTransform);
}

void physics_world::state::queue_interpolated_removals(ecs::command_buffer &deferred) {
    // The entities physics gave the component (R47): live characters and non-static bodies, and every
    // pending entity with a rigid_body or character_controller (create_body would take it off a static
    // one anyway). A parked entity lost it when it was parked (#349), and may not carry one either. A live
    // static body keeps one its owner added.
    for (const body_record &row : records) {
        if (row.is_free() || !world->is_alive(row.entity)) {
            continue;
        }
        if (row.kind == record_kind::CHARACTER || row.motion != motion_type::STATIC) {
            remove_interpolated(row.entity, deferred);
        }
    }
    for (const ecs::entity target : pendingCreate) {
        if (!is_pending(target) || !world->is_alive(target)) {
            continue;
        }
        if (world->has_raw(target, ids.character) || world->has_raw(target, ids.rigidBody)) {
            remove_interpolated(target, deferred);
        }
    }
    for (const auto &entry : parked) {
        if (world->is_alive(entry.first) && world->has_raw(entry.first, ids.rigidBody)) {
            remove_interpolated(entry.first, deferred);
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Pending creation

void physics_world::state::flush_pending_creates(ecs::command_buffer &deferred) {
    if (pendingCreate.empty()) {
        return;
    }
    bodyLimitLoggedThisStep = false;
    stats.bodiesWithoutShape = 0;
    pendingScratch.clear();
    activateBatch.clear();
    sleepBatch.clear();

    for (const ecs::entity target : pendingCreate) {
        const auto marker = rowOfEntity.find(target);
        if (marker == rowOfEntity.end() || marker->second != PENDING_ROW) {
            // Withdrawn before this push (its body components went away) or already created.
            if (marker != rowOfEntity.end() && marker->second == WITHDRAWN_ROW) {
                rowOfEntity.erase(marker);
            }
            continue;
        }
        if (!world->is_alive(target)) {
            rowOfEntity.erase(marker);
            continue;
        }
        if (create_body(target, deferred)) {
            continue;
        }
        // Still in the list: waiting for an asset or refused by a limit. create_body parked the entity whose
        // components cannot make a body (it is tried again when they change) and dropped the one that no
        // longer asks for one.
        const auto left = rowOfEntity.find(target);
        if (left != rowOfEntity.end() && left->second == PENDING_ROW) {
            pendingScratch.push_back(target);
        }
    }
    pendingCreate.swap(pendingScratch);
    pendingScratch.clear();

    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    if (!activateBatch.empty()) {
        const JPH::BodyInterface::AddState added = bodies.AddBodiesPrepare(
          activateBatch.data(),
          static_cast<int>(activateBatch.size())
        );
        bodies.AddBodiesFinalize(
          activateBatch.data(),
          static_cast<int>(activateBatch.size()),
          added,
          JPH::EActivation::Activate
        );
        for (const JPH::BodyID &bodyId : activateBatch) {
            awake[bodyId.GetIndex()].store(1, std::memory_order_relaxed);
        }
    }
    if (!sleepBatch.empty()) {
        const JPH::BodyInterface::AddState added = bodies.AddBodiesPrepare(
          sleepBatch.data(),
          static_cast<int>(sleepBatch.size())
        );
        bodies.AddBodiesFinalize(
          sleepBatch.data(),
          static_cast<int>(sleepBatch.size()),
          added,
          JPH::EActivation::DontActivate
        );
    }
    addedSinceOptimise += static_cast<u32>(activateBatch.size() + sleepBatch.size());
    const u32 total = static_cast<u32>(physicsSystem->GetNumBodies());
    if (addedSinceOptimise > std::max<u32>(64, total / 20)) {
        physicsSystem->OptimizeBroadPhase();
        addedSinceOptimise = 0;
    }
    activateBatch.clear();
    sleepBatch.clear();
}

body_record &physics_world::state::claim_row(const JPH::BodyID &bodyId, ecs::entity target) {
    const u32 index = bodyId.GetIndex();
    if (index >= records.size()) {
        const usize grown = std::min<usize>(
          settings.maxBodies,
          ((static_cast<usize>(index) / ROW_BLOCK) + 1) * ROW_BLOCK
        );
        records.resize(std::max<usize>(grown, static_cast<usize>(index) + 1));
        // One entry at most for each row between two flushes, so noting a destroyed body never allocates.
        destroyedBodies.reserve(records.size());
        hierarchyRows.reserve(records.size());
    }
    body_record &row = records[index];
    CONJURE_ASSERT(row.is_free(), "physics_world: Jolt handed out the index of a live row");
    row = body_record();
    row.entity = target;
    row.bodyId = bodyId;
    oneWay.hierarchy_changed();
    if (!suspended.empty()) {
        suspended.erase(target);
    }
    rowOfEntity.insert_or_assign(target, index);
    if (target.index >= liveRowByEntityIndex.size()) {
        // Grown in blocks like the rows; body creation allocates in Jolt anyway.
        const usize grown = ((static_cast<usize>(target.index) / ROW_BLOCK) + 1) * ROW_BLOCK;
        liveRowByEntityIndex.resize(grown, NO_ROW);
    }
    liveRowByEntityIndex[target.index] = index;
    awake[index].store(0, std::memory_order_relaxed);
    ++liveRows;
    return row;
}

shape_build_input physics_world::state::gather_colliders(
  ecs::entity target,
  motion_type motion,
  const math::vec3 &scale
) const {
    shape_build_input input = {};
    input.queryOnly = queryOnly;
    input.world = world;
    input.entity = target;
    input.motion = motion;
    input.scale = scale;
    input.box = read_counting<box_collider>(target);
    input.sphere = read_counting<sphere_collider>(target);
    input.capsule = read_counting<capsule_collider>(target);
    input.convex = read_counting<convex_collider>(target);
    input.mesh = read_counting<mesh_collider>(target);
    return input;
}

u8 physics_world::state::resolve_layer(ecs::entity target, u8 requested) const {
    if (!settings.layers.name(requested).is_null()) {
        return requested;
    }
    if (!queryOnly) {
        CONJURE_LOG_WARN(
          LOG_PHYSICS,
          "entity {}: layer {} does not exist (UNKNOWN_LAYER); using layer 0",
          scene::label_of(*world, target),
          requested
        );
    }
    return 0;
}

std::optional<math::quat> collider_rotation(const math::quat &value) noexcept {
    const auto rotation = jolt::checked_rotation(value);
    if (!rotation) {
        return std::nullopt;
    }
    return jolt::from_jolt(*rotation);
}

std::optional<math::transform> collider_pose(const ecs::world &world, ecs::entity target) noexcept {
    math::transform pose = {};
    for (u32 depth = 0; depth <= HIERARCHY_WALK_LIMIT; ++depth) {
        const auto *local = world.get<scene::local_transform>(target);
        if (local != nullptr) {
            const auto rotation = collider_rotation(local->rotation);
            if (!rotation) {
                return std::nullopt;
            }
            math::transform step = local->to_transform();
            step.rotation = *rotation;
            pose = depth == 0 ? step : step * pose;
        }
        const auto *link = world.get<scene::parent>(target);
        if (link == nullptr || link->value.is_null() || !world.is_alive(link->value)) {
            break;
        }
        target = link->value;
    }
    return pose;
}

std::optional<math::transform> physics_world::state::compose_world_pose(ecs::entity target) {
    const auto pose = collider_pose(*world, target);
    if (!pose) {
        if (!queryOnly && invalidPlacements.insert(target.to_u64()).second) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS, "entity {}: placement ignored (INVALID_ROTATION)", scene::label_of(*world, target)
            );
        }
    } else if (!invalidPlacements.empty()) {
        invalidPlacements.erase(target.to_u64());
    }
    return pose;
}

bool physics_world::state::has_disabled_parent(ecs::entity target) const noexcept {
    const scene::parent *link = read<scene::parent>(target);
    u32 depth = 0;
    while (link != nullptr && !link->value.is_null() && depth < HIERARCHY_WALK_LIMIT) {
        const ecs::entity ancestor = link->value;
        if (!world->is_alive(ancestor)) {
            break;
        }
        if (is_entity_off(ancestor)) {
            return true;
        }
        link = read<scene::parent>(ancestor);
        ++depth;
    }
    return false;
}

bool physics_world::state::create_body(ecs::entity target, ecs::command_buffer &deferred) {
    if (!is_entity_off(target) && has_disabled_parent(target)) {
        // It is about to get its tag, which withdraws it. It stays in the list until then, for a parent that is
        // enabled again first: that brings no event for the entity.
        remove_interpolated(target, deferred);
        return false;
    }
    const auto placement = compose_world_pose(target);
    if (!placement) {
        ++stats.bodiesWithoutShape;
        remove_interpolated(target, deferred);
        return false;
    }
    const math::transform &pose = *placement;
    const character_controller *controller = read_counting<character_controller>(target);
    const rigid_body *body = read_counting<rigid_body>(target);
    if (controller != nullptr) {
        if (!queryOnly && body != nullptr) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "entity {}: rigid_body and character_controller together (CONFLICTING_BODY_COMPONENTS); "
              "the character wins",
              scene::label_of(*world, target)
            );
        }
        return create_character(target, *controller, pose, deferred);
    }

    const motion_type motion = body == nullptr ? motion_type::STATIC : body->motionType;
    const shape_build_input input = gather_colliders(target, motion, pose.scale);
    const shape_build_result built = body_shape(input, true);
    if (!built.hasCollider) {
        if (body == nullptr) {
            // Nothing defines a body any more, or the entity is off: the pending entry is dropped, and what its
            // rigid_body or character_controller brought goes with it, or the entity would be drawn from a pose
            // that nothing writes again.
            remove_interpolated(target, deferred);
            rowOfEntity.erase(target);
            return false;
        }
        // A rigid_body waiting for its first collider: the collider's ADDED observer brings it back.
        park(target, input, deferred);
        return false;
    }
    if (built.pendingAsset) {
        // A collider references an asset that is not loaded yet: nothing was built or logged, the entity
        // stays in the list and the next flush looks again.
        ++stats.bodiesWithoutShape;
        // Whatever motion type it asks for: a rigid_body that arrived DYNAMIC brought the component, and
        // a switch to STATIC before the first push did not take it back.
        remove_interpolated(target, deferred);
        return false;
    }
    if (built.shape == nullptr) {
        // No collider made a shape, and build_shape said why. Building again would end the same way and
        // log the same warnings every push (code sweep F061), so the entity is parked until its colliders,
        // its motion type or an asset they name change.
        park(target, input, deferred);
        return false;
    }

    const rigid_body defaults = implicit_static_defaults();
    const rigid_body &authored = body == nullptr ? defaults : *body;
    const u8 layer = resolve_layer(target, authored.layer);
    const physics_material *material = read_counting<physics_material>(target);
    const physics_material surface = material == nullptr ? physics_material() : *material;

    // A static trigger is a kinematic body to Jolt but keeps the static object layer: the layer table never
    // pairs two static layers (jolt_layers.cpp), so it meets neither static geometry nor another static
    // trigger, and queries with includeStatic off go on skipping it.
    const bool staticSensor = is_static_sensor(motion, built.isTrigger);
    JPH::BodyCreationSettings creation(
      built.shape.GetPtr(),
      jolt::to_jolt(pose.position),
      jolt::to_jolt(pose.rotation),
      to_jolt(motion, built.isTrigger),
      jolt::object_layer(layer, motion)
    );
    creation.mUserData = target.to_u64();
    creation.mLinearDamping = std::max(authored.linearDamping, 0.0f);
    creation.mAngularDamping = std::max(authored.angularDamping, 0.0f);
    creation.mGravityFactor = authored.gravityFactor;
    creation.mMaxLinearVelocity = std::max(authored.maxLinearVelocity, 0.0f);
    creation.mMotionQuality = has_flag(authored.flags, rigid_body_flags::CONTINUOUS_COLLISION)
      ? JPH::EMotionQuality::LinearCast
      : JPH::EMotionQuality::Discrete;
    creation.mAllowSleeping = has_flag(authored.flags, rigid_body_flags::ALLOW_SLEEPING);
    creation.mIsSensor = built.isTrigger;
    creation.mFriction = surface.friction;
    creation.mRestitution = surface.restitution;
    creation.mAllowedDOFs = allowed_dofs(authored.flags, *world, target, queryOnly);
    creation.mApplyGyroscopicForce = has_flag(authored.flags, rigid_body_flags::USE_GYROSCOPIC_FORCE);
    // A STATIC body has no velocity, whatever its component still carries (#358). Jolt would keep one for
    // the day the body is made to move, and it would move a static trigger, a kinematic body, by it at once.
    const bool takesVelocity = motion != motion_type::STATIC;
    creation.mLinearVelocity = takesVelocity ? jolt::to_jolt(authored.linearVelocity) : JPH::Vec3::sZero();
    creation.mAngularVelocity = takesVelocity ? jolt::to_jolt(authored.angularVelocity) : JPH::Vec3::sZero();
    const suspended_motion *riderMotion = nullptr;
    bool resumeAwake = false;
    bool expireLinear = false;
    bool expireAngular = false;
    if (!suspended.empty()) {
        const auto saved = suspended.find(target);
        if (saved != suspended.end()) {
            const suspended_motion &previous = saved->second;
            if (!previous.platformId.IsInvalid()) {
                riderMotion = &previous;
            }
            const bool linearEdited = authored.linearVelocity != previous.linear;
            const bool angularEdited = authored.angularVelocity != previous.angular;
            resumeAwake = previous.wasAwake || linearEdited || angularEdited;
            // As in expire_kinematic_moves, release to DYNAMIC keeps the move's velocity. Leave the
            // mirror at the value still in the component until the pull publishes the stopped velocity.
            if (motion == motion_type::KINEMATIC) {
                expireLinear = previous.expireLinear && !linearEdited;
                expireAngular = previous.expireAngular && !angularEdited;
                if (expireLinear) {
                    creation.mLinearVelocity = JPH::Vec3::sZero();
                }
                if (expireAngular) {
                    creation.mAngularVelocity = JPH::Vec3::sZero();
                }
            }
        }
    }
    // The kinematic trigger of the engine also reports static geometry. A static trigger does not: the flag
    // stays off and its layer keeps it from static bodies.
    creation.mCollideKinematicVsNonDynamic = built.isTrigger && motion == motion_type::KINEMATIC;
    // A body authored through rigid_body may change its motion type later; implicit statics never do.
    creation.mAllowDynamicOrKinematic = body != nullptr;
    // Jolt builds motion properties, which need a mass, for every body a rigid_body authors (static ones
    // included) and for every static trigger (a kinematic body). The static trigger made of colliders alone
    // does not reach the last branch today: implicit_static_defaults() carries the default mass of 1 kg, so
    // the first one takes it. The term stays so that a default without a mass would not hand Jolt a
    // kinematic body whose shape (a mesh_collider) has none either.
    const bool hasMotionProperties = body != nullptr || staticSensor;
    if (authored.mass > 0.0f) {
        creation.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        creation.mMassPropertiesOverride.mMass = authored.mass;
    } else if (!hasMotionProperties || built.shape->GetMassProperties().mMass > 0.0f) {
        creation.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateMassAndInertia;
    } else {
        // A shape without a volume (a mesh_collider) derives no mass: 1 kg. Its zero inertia makes Jolt
        // fall back to the inertia of a unit sphere.
        creation.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        creation.mMassPropertiesOverride.mMass = 1.0f;
    }

    JPH::Body *created = physicsSystem->GetBodyInterface().CreateBody(creation);
    if (created == nullptr) {
        ++stats.bodiesWithoutShape;
        if (!queryOnly && !bodyLimitLoggedThisStep) {
            bodyLimitLoggedThisStep = true;
            CONJURE_LOG_ERROR(
              LOG_PHYSICS,
              "body limit reached (BODY_LIMIT_REACHED, maxBodies = {}); entity {} stays pending",
              settings.maxBodies,
              scene::label_of(*world, target)
            );
        }
        remove_interpolated(target, deferred);
        return false;
    }

    if (!platforms.empty()) {
        if (auto *platform = platform_of(target); platform != nullptr) {
            if (riderMotion != nullptr && platform->id == riderMotion->platformId) {
                // The riders still have the previous step's motion. Keep its rotation and velocities,
                // adjusting the lever arm as in shift_platform_center. A step without the body clears id.
                const auto shift = created->GetShape()->GetCenterOfMass() - jolt::to_jolt(riderMotion->platformCenter);
                platform->linear += platform->angular.Cross(platform->rotation * shift);
            } else {
                // Only changes after initial creation should reach the loads.
                platform->linear = created->GetLinearVelocity();
                platform->angular = created->GetAngularVelocity();
                platform->rotation = created->GetRotation();
            }
            platform->id = created->GetID();
        }
    }
    // Claiming the row consumes the suspended motion.
    body_record &row = claim_row(created->GetID(), target);
    row.kind = record_kind::BODY;
    row.motion = motion;
    row.layer = layer;
    row.isTrigger = built.isTrigger;
    oneWay.install(row.bodyId, built.surfaces);
    row.hasParent = world->has_raw(target, ids.parent);
    row.movesWithTransform = motion == motion_type::KINEMATIC
      && has_flag(authored.flags, rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM);
    row.implicitStatic = body == nullptr;
    row.shapeKey = built.leafKey;
    row.colliderSignature = collider_signature(input);
    row.surface = surface;
    row.mirror = authored;
    row.showsMoveLinear = expireLinear;
    row.showsMoveAngular = expireAngular;
    if (motion == motion_type::STATIC) {
        // The velocity a STATIC rigid_body was authored with is none the body has (#358).
        note_frozen_velocity(row);
    }
    row.lastPulled = pose;
    row.lastScale = pose.scale;
    row.sources = collision_sources(input, &built);
    row.staticSensor = staticSensor;
    if (staticSensor) {
        ++staticSensors;
    }
    listed_row_changed(row);

    // A static trigger is added active (START_ASLEEP means nothing on a static body): only an active sensor
    // sees sleeping bodies.
    const bool startAsleep = !staticSensor
      && (motion == motion_type::STATIC || (!resumeAwake && has_flag(authored.flags, rigid_body_flags::START_ASLEEP)));
    if (startAsleep) {
        sleepBatch.push_back(row.bodyId);
    } else {
        activateBatch.push_back(row.bodyId);
    }
    // A static body never carries interpolated_transform (3.3 step 6), also when the component was queued
    // while the entity was pending as a dynamic body (the default rigid_body, later switched to STATIC or
    // removed so that the colliders make an implicit static body). A moving body gets it back here when the
    // entity lost it while it had no body (#349).
    if (motion == motion_type::STATIC) {
        remove_interpolated(target, deferred);
    } else {
        add_interpolated(target, deferred);
    }
    return true;
}

void physics_world::state::destroy_body(u32 rowIndex, ecs::command_buffer *deferred, bool worldLivesOn) {
    body_record &row = records[rowIndex];
    if (row.is_free()) {
        return;
    }
    if (!sensorsByOwner.empty()) {
        disconnect_sensors(row);
    }
    if (!joints.empty()) {
        release_joints(row.entity, false);
    }
    if (worldLivesOn) {
        // What sleeps on this body has to fall (#348). Read here, while Jolt still has the body.
        note_support_gone(support_state_of(row));
        synthesise_exits(row);
    } else if (row.activePairCount > 0 && !activePairs.empty()) {
        // Its pairs end without an event. Only a body that is part of pairs pays for the look at the table
        // (code sweep F416).
        pairScratch.clear();
        const u32 bodyValue = row.bodyId.GetIndexAndSequenceNumber();
        for (const auto &pair : activePairs) {
            const u32 bodyA = static_cast<u32>(pair.first >> 32);
            const u32 bodyB = static_cast<u32>(pair.first & 0xFFFFFFFFu);
            if (bodyA == bodyValue || bodyB == bodyValue) {
                pairScratch.push_back(pair.first);
            }
        }
        for (const u64 key : pairScratch) {
            untrack_pair(key);
        }
        pairScratch.clear();
    }

    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    if (!oneWay.empty()) {
        oneWay.forget(row.bodyId);
    }
    if (row.kind == record_kind::CHARACTER) {
        // The character destroys its inner body in its destructor.
        row.character = nullptr;
        if (characterCount > 0) {
            --characterCount;
        }
    } else {
        if (bodies.IsAdded(row.bodyId)) {
            bodies.RemoveBody(row.bodyId);
        }
        bodies.DestroyBody(row.bodyId);
    }
    if (row.staticSensor && staticSensors > 0) {
        --staticSensors;
    }

    const ecs::entity target = row.entity;
    rowOfEntity.erase(target);
    if (target.index < liveRowByEntityIndex.size() && liveRowByEntityIndex[target.index] == rowIndex) {
        liveRowByEntityIndex[target.index] = NO_ROW;
    }
    awake[rowIndex].store(0, std::memory_order_relaxed);
    // A pendingRebuild entry for this entity stays in the list: the row is the truth (dirty is reset
    // here), so apply_rebuilds skips it, or rebuilds the entity's next body only if that one is dirty.
    listed_row_changed(row);
    row = body_record();
    --liveRows;

    if (deferred != nullptr && world->is_alive(target)) {
        remove_interpolated(target, *deferred);
    }
    if (worldLivesOn && !pushRunning) {
        // An entity destroyed or stripped of its body components between two pushes: nothing else comes by
        // before the next step.
        wake_resting_bodies();
    }
}

support_state physics_world::state::support_state_of(const body_record &row) const noexcept {
    support_state result = {};
    if (row.is_free()) {
        return result;
    }
    result.body = row.bodyId;
    // Without a lock: only the owner thread changes a body outside PhysicsSystem::Update, and it is here.
    const JPH::Body *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row.bodyId);
    if (body == nullptr || !body->IsInBroadPhase()) {
        return result;
    }
    result.bounds = body->GetWorldSpaceBounds();
    result.position = body->GetPosition();
    result.rotation = body->GetRotation();
    result.shape = body->GetShape();
    result.layer = jolt::physics_layer_of(body->GetObjectLayer());
    result.solid = !body->IsSensor();
    return result;
}

void physics_world::state::note_support_gone(const support_state &before) {
    if (before.solid) {
        supportChanges.push_back(support_change{before.bounds, before.layer, before.body});
    }
}

void physics_world::state::note_support_change(const support_state &before, const support_state &after) {
    if (!before.solid && !after.solid) {
        return;
    }
    const bool asItWas = before.solid == after.solid && before.layer == after.layer && before.shape == after.shape
      && before.position == after.position && before.rotation == after.rotation;
    if (asItWas) {
        return;
    }
    if (before.solid && after.solid && before.layer == after.layer && before.bounds.Overlaps(after.bounds)) {
        // A short move or a resize in place, the usual case: one look at the broad phase covers both.
        support_change both = {before.bounds, before.layer, before.body};
        both.bounds.Encapsulate(after.bounds);
        supportChanges.push_back(both);
        return;
    }
    if (before.solid) {
        supportChanges.push_back(support_change{before.bounds, before.layer, before.body});
    }
    if (after.solid) {
        supportChanges.push_back(support_change{after.bounds, after.layer, after.body});
    }
}

void physics_world::state::note_kinematic_start(body_record &row, f32 linearSpeed, f32 angularSpeed) {
    if (row.kind != record_kind::BODY || row.motion != motion_type::KINEMATIC) {
        return;
    }
    // Jolt lets a body sleep once its test points have stayed within pointVelocitySleepThreshold *
    // timeBeforeSleepSeconds of where they were for timeBeforeSleepSeconds. A point that moves in a line
    // widens that sphere at half its speed, so from twice the threshold on it is out of it in time.
    const f32 calmSpeed = 2.0f * settings.pointVelocitySleepThreshold;
    support_state space = {};
    bool spaceRead = false;
    bool starts = false;
    if (linearSpeed >= 0.0f) {
        const bool moving = linearSpeed > calmSpeed;
        starts = moving && !row.movingLinear;
        row.movingLinear = moving;
    }
    if (angularSpeed >= 0.0f) {
        bool moving = false;
        if (angularSpeed > 0.0f) {
            // A turn moves a point by its distance from the body's origin. The farthest corner of the bounds
            // stands for every point something can rest on, so a body that starts to turn is noted for all
            // of them.
            space = support_state_of(row);
            spaceRead = true;
            if (space.shape != nullptr) {
                const JPH::Vec3 origin = JPH::Vec3(space.position);
                const JPH::Vec3 farthest =
                  JPH::Vec3::sMax((space.bounds.mMin - origin).Abs(), (space.bounds.mMax - origin).Abs());
                moving = angularSpeed * farthest.Length() > calmSpeed;
            }
        }
        starts = starts || (moving && !row.movingAngular);
        row.movingAngular = moving;
    }
    if (starts) {
        note_support_gone(spaceRead ? space : support_state_of(row));
    }
}

void physics_world::state::wake_body(const JPH::BodyID &bodyId) {
    physicsSystem->GetBodyInterface().ActivateBodies(&bodyId, 1);
}

void physics_world::state::wake_dynamic_bodies(physics_layer_mask layers) {
    // A row sits at its body's index, so the rows in their order are the bodies in the order of their ids.
    wakeScratch.clear();
    for (const body_record &row : records) {
        if (!row.is_free() && row.kind == record_kind::BODY && row.motion == motion_type::DYNAMIC
          && layers.includes(row.layer)) {
            wakeScratch.push_back(row.bodyId);
        }
    }
    if (!wakeScratch.empty()) {
        physicsSystem->GetBodyInterface().ActivateBodies(wakeScratch.data(), static_cast<int>(wakeScratch.size()));
    }
    wakeScratch.clear();
}

void physics_world::state::wake_resting_bodies() {
    if (supportChanges.empty()) {
        return;
    }
    // The bodies come straight from the rows: a row sits at its body's index and knows its motion type and
    // layer, so no body is locked to tell which hits matter.
    class resting_collector final : public JPH::CollideShapeBodyCollector {
        private:
            const state &mState;                 // no default: bound in the constructor
            std::vector<JPH::BodyID> &mFound;    // no default: bound in the constructor

        public:
            u8 layer = 0;               // of the body that changed
            JPH::BodyID changed = {};   // the body that changed: not woken for its own change

        public:
            resting_collector(const state &owner, std::vector<JPH::BodyID> &found) noexcept :
                mState(owner),
                mFound(found) {}

        public:
            void AddHit(const JPH::BodyID &bodyId) override {
                if (bodyId == changed) {
                    // It lies in the space its own change noted. What changed it woke it where that was
                    // needed, and a sleep() queued behind the change in the same push has to hold.
                    return;
                }
                const body_record *row = mState.row_of_body(bodyId.GetIndexAndSequenceNumber());
                // A kinematic body stays where it is whatever goes from under it, and a trigger rests on
                // nothing. A body that is awake is taken like one that sleeps: it may be calm and awake only
                // through what it rests on (a plate that may not sleep, a neighbour that moves), with a sleep
                // timer that ran out long ago. Jolt would put it to sleep in the first step after its support
                // is gone, a few millimetres lower. Waking it starts that timer anew.
                if (row == nullptr || row->kind != record_kind::BODY || row->motion != motion_type::DYNAMIC
                  || row->isTrigger || !mState.settings.layers.collides(row->layer, layer)) {
                    return;
                }
                mFound.push_back(bodyId);
            }
    };

    // Two bodies rest on each other when Jolt sees them touch: closer than the speculative contact distance,
    // or sunk into each other by the penetration it allows.
    const JPH::Vec3 reach = JPH::Vec3::sReplicate(settings.speculativeContactDistance + settings.penetrationSlop);
    const JPH::BroadPhaseQuery &broadPhase = physicsSystem->GetBroadPhaseQuery();
    // A body that can sleep is never in the layer of the static bodies.
    const JPH::SpecifiedBroadPhaseLayerFilter movingBodies(jolt::BROAD_PHASE_MOVING);
    const JPH::ObjectLayerFilter everyLayer = {};
    wakeScratch.clear();
    resting_collector collector(*this, wakeScratch);
    for (const support_change &change : supportChanges) {
        JPH::AABox reached = change.bounds;
        reached.ExpandBy(reach);
        collector.layer = change.layer;
        collector.changed = change.changed;
        broadPhase.CollideAABox(reached, collector, movingBodies, everyLayer);
    }
    supportChanges.clear();
    activate_wake_list();
}

void physics_world::state::wake_after_separation(std::span<const u64> pairs) {
    // #361. An island left behind with its sleep timer already up can fall a few millimetres
    // and sleep in this very update. BodyManager::ActivateBodies restarts even an awake timer.
    const f32 calmSpeed = 2.0f * settings.pointVelocitySleepThreshold;
    const JPH::Vec3 down = jolt::to_jolt(gravity);
    if (down.IsNearZero(0.0f)) {
        return;
    }
    const auto departing = [&](const JPH::Body &support, const JPH::Body &load) {
        if (!support.IsActive() || !load.GetAllowSleeping()) {
            return false;
        }
        // There is no old normal. Use the closest point of the support's oriented bounds:
        // the world bounds of a turning beam can still contain the load as its end drops.
        const JPH::Quat rotation = support.GetRotation();
        const JPH::Vec3 delta(load.GetCenterOfMassPosition() - support.GetCenterOfMassPosition());
        const JPH::Vec3 local = rotation.Conjugated() * delta;
        const JPH::Vec3 nearest = support.GetShape()->GetLocalBounds().GetClosestPoint(local);
        // A load can be inside an open frame's bounds after its ledge has left.
        // No separation direction exists there. Test speed at the load instead.
        if (!compounds.empty() && nearest == local && compounds.contains(support.GetUserData())) {
            const auto atLoad = support.GetPointVelocityCOM(delta);
            return atLoad.LengthSq() > calmSpeed * calmSpeed
              && (atLoad - load.GetLinearVelocity()).LengthSq() > calmSpeed * calmSpeed;
        }
        const JPH::Vec3 arm = rotation * nearest;
        const JPH::Vec3 offset = arm - delta;
        // A load with reversed gravity rests on a ceiling. At zero factor keep the world's
        // orientation so a weightless load can still respond to a departing support.
        const JPH::Vec3 loadDown = load.GetMotionProperties()->GetGravityFactor() < 0.0f ? -down : down;
        if (offset.Dot(loadDown) < 0.0f) {
            return false;
        }
        // An edge level with the load can depart sideways. Check separation from the load's
        // centre as well as the speed of this point, so motion together cannot restart sleep.
        const JPH::Vec3 speed = support.GetPointVelocityCOM(arm);
        const JPH::Vec3 relative = speed - load.GetLinearVelocity();
        return speed.LengthSq() > calmSpeed * calmSpeed && relative.Dot(offset) > calmSpeed * offset.Length();
    };
    const JPH::BodyLockInterfaceNoLock &bodies = physicsSystem->GetBodyLockInterfaceNoLock();
    wakeScratch.clear();
    for (const u64 pair : pairs) {
        const body_record *a = row_of_body(static_cast<u32>(pair >> 32));
        const body_record *b = row_of_body(static_cast<u32>(pair));
        if (a == nullptr || b == nullptr || a->kind != record_kind::BODY || b->kind != record_kind::BODY
          || a->motion != motion_type::DYNAMIC || b->motion != motion_type::DYNAMIC || a->isTrigger || b->isTrigger) {
            continue;
        }
        // Sleeping together also ends a contact. A changed sub-shape can leave another
        // contact in the final cache. Neither is a reason to wake the pair.
        if ((!is_awake(*a) && !is_awake(*b)) || physicsSystem->WereBodiesInContact(a->bodyId, b->bodyId)) {
            continue;
        }
        const JPH::Body *first = bodies.TryGetBody(a->bodyId);
        const JPH::Body *second = bodies.TryGetBody(b->bodyId);
        if (first == nullptr || second == nullptr) {
            continue;
        }
        if (departing(*first, *second)) {
            wakeScratch.push_back(b->bodyId);
        } else if (departing(*second, *first)) {
            wakeScratch.push_back(a->bodyId);
        }
    }
    // Finish reading the whole batch first so each decision sees the same sleep states.
    activate_wake_list();
}

void physics_world::state::activate_wake_list() {
    if (wakeScratch.empty()) {
        return;
    }
    // By body id (P16): the order in which bodies wake is their order in Jolt's list of active bodies,
    // which the solver follows. A body two changes reach is in the list twice. ActivateBodies also starts
    // the sleep timer of a body that is awake anew.
    std::sort(wakeScratch.begin(), wakeScratch.end(), [](const JPH::BodyID &a, const JPH::BodyID &b) {
        return a.GetIndexAndSequenceNumber() < b.GetIndexAndSequenceNumber();
    });
    wakeScratch.erase(std::unique(wakeScratch.begin(), wakeScratch.end()), wakeScratch.end());
    physicsSystem->GetBodyInterface().ActivateBodies(wakeScratch.data(), static_cast<int>(wakeScratch.size()));
    wakeScratch.clear();
}

void physics_world::state::destroy_all_bodies() {
    // No pair outlives this, and none gets an event: emptied first, the table costs the loop nothing.
    activePairs.clear();
    destroyedBodies.clear();
    for (usize index = 0; index < records.size(); ++index) {
        if (!records[index].is_free()) {
            destroy_body(static_cast<u32>(index), nullptr, false);
        }
    }
    records.clear();
    rowOfEntity.clear();
    parked.clear();
    suspended.clear();
    liveRowByEntityIndex.clear();
    pendingCreate.clear();
    pendingRebuild.clear();
    hierarchyRows.clear();
    characterRows.clear();
    rowListsStale = false;
    contactsUntracked = false;
    contactsPromoting = false;
    contactSweepDue = false;
    characterCount = 0;
    staticSensors = 0;
    liveRows = 0;
}


/*===========================================================================*/
/*===========================================================================*/
// Rebuilds and property sync

void physics_world::state::apply_body_properties(body_record &row, const rigid_body &body) {
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    const physics_material *material = read_counting<physics_material>(row.entity);
    const physics_material surface = material == nullptr ? physics_material() : *material;
    bodies.SetFriction(row.bodyId, surface.friction);
    bodies.SetRestitution(row.bodyId, surface.restitution);
    row.surface = surface;
    if (row.motion == motion_type::STATIC) {
        return;
    }
    if (row.motion == motion_type::DYNAMIC
      && (body.gravityFactor != row.mirror.gravityFactor || lock_flags(body.flags) != lock_flags(row.mirror.flags))) {
        // What holds a body where it rests can be one of its own properties: a gravity factor of 0, or a
        // locked axis. Jolt wakes nobody for a property, so the body would stay asleep in the air when that
        // property changes (#348). The mirror still holds what the body had; before the body lock below.
        wake_body(row.bodyId);
    }
    bodies.SetGravityFactor(row.bodyId, body.gravityFactor);
    bodies.SetMotionQuality(
      row.bodyId,
      has_flag(
        body.flags,
        rigid_body_flags::CONTINUOUS_COLLISION
      ) ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete
    );
    const JPH::BodyLockWrite lock(physicsSystem->GetBodyLockInterface(), row.bodyId);
    if (!lock.Succeeded()) {
        return;
    }
    JPH::Body &joltBody = lock.GetBody();
    JPH::MotionProperties *motion = joltBody.GetMotionPropertiesUnchecked();
    if (motion == nullptr) {
        return;
    }
    motion->SetLinearDamping(std::max(body.linearDamping, 0.0f));
    motion->SetAngularDamping(std::max(body.angularDamping, 0.0f));
    motion->SetMaxLinearVelocity(std::max(body.maxLinearVelocity, 0.0f));
    joltBody.SetAllowSleeping(has_flag(body.flags, rigid_body_flags::ALLOW_SLEEPING));
    joltBody.SetApplyGyroscopicForce(has_flag(body.flags, rigid_body_flags::USE_GYROSCOPIC_FORCE));
    // Mass and the lock flags (allowed degrees of freedom) live in the same Jolt call; the body is
    // locked already, so the shared helper's lock would be a second one on this thread.
    JPH::MassProperties massProperties = joltBody.GetShape()->GetMassProperties();
    if (body.mass > 0.0f) {
        massProperties.ScaleToMass(body.mass);
    }
    if (massProperties.mMass > 0.0f) {
        motion->SetMassProperties(allowed_dofs(body.flags, *world, row.entity, queryOnly), massProperties);
    }
}

void physics_world::state::apply_mass_properties(body_record &row, const rigid_body &body) {
    if (row.motion == motion_type::STATIC) {
        return;
    }
    const JPH::BodyLockWrite lock(physicsSystem->GetBodyLockInterface(), row.bodyId);
    if (!lock.Succeeded()) {
        return;
    }
    JPH::Body &joltBody = lock.GetBody();
    JPH::MotionProperties *motion = joltBody.GetMotionPropertiesUnchecked();
    if (motion == nullptr) {
        return;
    }
    // The derivation of BodyCreationSettings::GetMassProperties: the shape's own mass and inertia,
    // scaled to the authored mass when one is given (CalculateInertia), else taken as is (mass 0). A
    // shape without a volume (a kinematic mesh) reports no mass and keeps what it has.
    JPH::MassProperties massProperties = joltBody.GetShape()->GetMassProperties();
    if (body.mass > 0.0f) {
        massProperties.ScaleToMass(body.mass);
    }
    if (massProperties.mMass > 0.0f) {
        motion->SetMassProperties(allowed_dofs(body.flags, *world, row.entity, queryOnly), massProperties);
    }
}

void physics_world::state::apply_motion_type(body_record &row, const rigid_body &body, ecs::command_buffer &deferred) {
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    const motion_type previous = row.motion;
    const u8 layer = resolve_layer(row.entity, body.layer);
    if (previous != body.motionType) {
        if (row.implicitStatic) {
            // A collider-only body was created without motion properties; it must be rebuilt.
            const u32 index = static_cast<u32>(&row - records.data());
            const ecs::entity target = row.entity;
            // The replacement is never static (an implicit static is STATIC and the motion changed), so
            // interpolated_transform stays; create_body adds it when missing.
            destroy_body(index, nullptr, true);
            mark_pending_create(target);
            // Called from push_changed_components, this runs after the push's first flush of pending
            // creations; push_transforms flushes again so that no fixed step runs without the body.
            replacedInPush = true;
            return;
        }
        row.motion = body.motionType;
        // Whatever the body's velocity was for, it is no kinematic move: the next one is a start (#348).
        row.movingLinear = false;
        row.movingAngular = false;
        if (body.motionType == motion_type::STATIC) {
            remove_interpolated(row.entity, deferred);
        } else if (previous == motion_type::STATIC) {
            add_interpolated(row.entity, deferred);
            row.firstPull = true;
        }
    }
    // A body that changes layer is gone for the layers that no longer collide with it, and new to the ones
    // that now do (#348). A new motion type alone changes nothing around the body.
    const support_state before = support_state_of(row);
    // A row that reaches this line was authored through rigid_body or kept its motion type, so its body can
    // take whatever the row asks of it and the call cannot fail (see sync_jolt_motion).
    const bool synced = sync_jolt_motion(row);
    CONJURE_ASSERT(synced, "physics_world: a body with a rigid_body has no motion properties");
    CONJURE_UNUSED(synced);
    bodies.SetObjectLayer(row.bodyId, jolt::object_layer(layer, row.motion));
    const bool layerChanged = layer != row.layer;
    row.layer = layer;
    if (layerChanged && row.motion == motion_type::DYNAMIC) {
        // The body itself may no longer collide with what it sleeps on, and has to wake to fall. The note
        // below is for the bodies around it: it finds the body itself only when its new layer collides with
        // itself.
        wake_body(row.bodyId);
    }
    note_support_change(before, support_state_of(row));
    listed_row_changed(row);
    row.movesWithTransform = row.motion == motion_type::KINEMATIC
      && has_flag(body.flags, rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM);
    listed_row_changed(row);
}

void physics_world::state::refresh_row_lists() {
    if (!rowListsStale) {
        return;
    }
    rowListsStale = false;
    hierarchyRows.clear();
    characterRows.clear();
    for (usize index = 0; index < records.size(); ++index) {
        const body_record &row = records[index];
        if (follows_hierarchy(row)) {
            hierarchyRows.push_back(static_cast<u32>(index));
        }
        if (is_character_row(row)) {
            characterRows.push_back(static_cast<u32>(index));
        }
    }
}

bool physics_world::state::sync_jolt_motion(body_record &row) {
    const bool staticSensor = is_static_sensor(row.motion, row.isTrigger);
    const JPH::EMotionType wanted = to_jolt(row.motion, row.isTrigger);
    JPH::EMotionType current = JPH::EMotionType::Static;
    {
        const JPH::BodyLockWrite lock(physicsSystem->GetBodyLockInterface(), row.bodyId);
        if (!lock.Succeeded()) {
            return true;
        }
        JPH::Body &joltBody = lock.GetBody();
        if (wanted != JPH::EMotionType::Static && !joltBody.CanBeKinematicOrDynamic()) {
            return false;
        }
        current = joltBody.GetMotionType();
        joltBody.SetIsSensor(row.isTrigger);
        joltBody.SetCollideKinematicVsNonDynamic(row.isTrigger && row.motion == motion_type::KINEMATIC);
    }
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    // SetMotionType puts a body that becomes static to sleep itself. A body that starts to move wakes, and a
    // static trigger is active always; a body that keeps its motion type keeps its sleep state.
    const bool activate = staticSensor || (wanted != current && wanted != JPH::EMotionType::Static);
    bodies.SetMotionType(
      row.bodyId,
      wanted,
      activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate
    );
    if (staticSensor && !row.staticSensor) {
        // Jolt moves a kinematic body by its velocity, and the body may have been moving until now.
        bodies.SetLinearAndAngularVelocity(row.bodyId, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    }
    if (staticSensor != row.staticSensor) {
        staticSensors = staticSensor ? staticSensors + 1 : staticSensors - 1;
        row.staticSensor = staticSensor;
    }
    return true;
}

void physics_world::state::apply_rebuilds(ecs::command_buffer &deferred) {
    if (pendingRebuild.empty()) {
        return;
    }
    pendingScratch.assign(pendingRebuild.begin(), pendingRebuild.end());
    pendingRebuild.clear();

    for (const ecs::entity target : pendingScratch) {
        body_record *row = find_row(target);
        if (row == nullptr || !world->is_alive(target)) {
            continue;
        }
        const record_dirty_flags dirty = row->dirty;
        if (dirty == record_dirty_flags::NONE) {
            // The entry outlived the body it was made for (destroy_body resets the row).
            continue;
        }
        row->dirty = record_dirty_flags::NONE;

        if (row->kind == record_kind::CHARACTER) {
            const character_controller *controller = read_counting<character_controller>(target);
            if (controller != nullptr) {
                rebuild_character(*row, *controller);
            }
            continue;
        }

        const rigid_body *body = read_counting<rigid_body>(target);
        const rigid_body defaults = implicit_static_defaults();
        const rigid_body &authored = body == nullptr ? defaults : *body;
        if (body == nullptr && !row->implicitStatic) {
            // The rigid_body went away but colliders remain: the body becomes an implicit static one.
            const u32 index = static_cast<u32>(row - records.data());
            destroy_body(index, &deferred, true);
            mark_pending_create(target);
            continue;
        }
        // A body that turns DYNAMIC takes its new shape first, every other body its motion type first (code
        // sweep F412): a mesh_collider is left out of a DYNAMIC body's shape, and Jolt must never hold a
        // dynamic body with a mesh in its shape.
        const bool motionDirty = has_flag(dirty, record_dirty_flags::MOTION)
          || has_flag(dirty, record_dirty_flags::LAYER);
        const bool shapeFirst = motionDirty && has_flag(dirty, record_dirty_flags::SHAPE) && !row->implicitStatic
          && authored.motionType == motion_type::DYNAMIC && row->motion != motion_type::DYNAMIC;
        if (motionDirty && !shapeFirst) {
            apply_motion_type(*row, authored, deferred);
            row = find_row(target);
            if (row == nullptr) {
                continue;
            }
        }
        if (has_flag(dirty, record_dirty_flags::SHAPE)) {
            const math::transform pose = compose_world_pose(target).value_or(row->lastPulled);
            const motion_type shapeMotion = shapeFirst ? authored.motionType : row->motion;
            const shape_build_input input = gather_colliders(target, shapeMotion, pose.scale);
            const shape_build_result built = body_shape(input, false);
            // Whatever the build made of them, these colliders have been read: a build that failed keeps the
            // body's shape and is not tried again until a collider changes.
            row->colliderSignature = collider_signature(input);
            if (built.shape == nullptr && !built.pendingAsset) {
                // The same for the scale (code sweep F061): the push compares it every time it looks at the
                // row, and a build that fails at this scale would be run and logged again each time.
                row->lastScale = pose.scale;
                // And for the assets: the ones the colliders name now are the ones whose reload can make
                // the build succeed, as for a parked entity (park()). The row would otherwise go on naming
                // the assets of the shape it keeps, and the reload of the right one would pass it by.
                row->sources = collision_sources(input);
            }
            // No collider has anything to build: the asset of a convex or mesh collider was cleared, or the
            // colliders that made the shape were removed and a mesh_collider on a DYNAMIC body is all that is
            // left. That is an authored state, not a failed build, so the body does not keep the shape of
            // colliders it no longer has (code sweep F058). A shape Jolt refused is the other case: the body
            // keeps the one it has, and the WARN says why.
            const bool nothingToBuild = built.shape == nullptr && !built.pendingAsset && !built.refused;
            const bool lostParts = !compounds.empty() && compounds.contains(target.to_u64());
            if (!built.hasCollider || (built.shape == nullptr && (shapeFirst || nothingToBuild || lostParts))) {
                // Nor can the body keep a shape that was built for another motion type. Either way it goes, as
                // it would not have been created: with an asset still loading the entity waits in the pending
                // list, otherwise it is parked until its colliders, its motion type or an asset they name
                // change (code sweep F061). Its contacts end with EXIT.
                if (lostParts) {
                    destroy_for_piece_change(*row, &deferred);
                } else {
                    destroy_body(row->bodyId.GetIndex(), &deferred, true);
                }
                if (built.hasCollider && !built.pendingAsset) {
                    park(target, input, deferred);
                } else if (body != nullptr || built.pendingAsset) {
                    mark_pending_create(target);
                }
                continue;
            }
            if (built.pendingAsset) {
                // The body keeps its current shape until every asset is loaded; the next push retries. The
                // row's dirty flags were reset above and pendingScratch is the list walked here, so the entry
                // lands in the next push's pendingRebuild.
                mark_rebuild(target, record_dirty_flags::SHAPE);
            }
            if (built.shape != nullptr) {
                // What rests on the body as it is, and what sleeps where it will be (#348). Read before the
                // row and Jolt change; a body that is replaced below is noted by destroy_body.
                const support_state before = support_state_of(*row);
                // The sensor flags and, for a static body that became or stopped being a trigger, the motion
                // type Jolt holds (code sweep F408).
                const bool triggerChanged = row->isTrigger != built.isTrigger;
                row->isTrigger = built.isTrigger;
                if (!sync_jolt_motion(*row)) {
                    // An implicit static body was created without motion properties and cannot turn into the
                    // kinematic sensor of a static trigger: it is replaced, and the flush that follows in
                    // this push creates the trigger. Its contacts end with EXIT and start anew.
                    const u32 index = static_cast<u32>(row - records.data());
                    destroy_body(index, nullptr, true);
                    mark_pending_create(target);
                    continue;
                }
                JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
                // Mass properties follow separately: SetShape alone would either keep the stale inertia
                // (false) or discard the authored mass (true).
                if (!joints.empty()) {
                    update_joint_shape(*row, *built.shape);
                }
                if (lostParts && !platforms.empty()) {
                    shift_platform_center(target, before, *built.shape);
                }
                oneWay.before_reshape(row->bodyId);
                bodies.SetShape(row->bodyId, built.shape.GetPtr(), false, JPH::EActivation::Activate);
                if (oneWay.has_faces(row->bodyId) || !built.surfaces.empty()) {
                    // A face edit can reuse the very same leaf. SetShape and the ordinary support diff
                    // then have nothing to wake, even if the old top has just become passable.
                    if (before.shape == built.shape.GetPtr()) {
                        note_support_gone(before);
                        if (row->motion != motion_type::STATIC) {
                            bodies.ActivateBody(row->bodyId);
                        }
                    }
                    oneWay.install(row->bodyId, built.surfaces);
                    bodies.InvalidateContactCache(row->bodyId);
                }
                if (triggerChanged) {
                    contacts.note_trigger_change();
                }
                if (triggerChanged && row->motion != motion_type::STATIC) {
                    // SetShape does nothing, waking included, when it is handed the shape the body has, and a
                    // single collider at the origin comes out of the shape cache as that very shape. A body
                    // that became a trigger has to wake to fall through what it rested on and to see what is
                    // inside it, and one that stopped being a trigger to be pushed out of it (code sweep F058).
                    // A static body is never awake; a static trigger was woken by sync_jolt_motion.
                    bodies.ActivateBody(row->bodyId);
                }
                if (shapeFirst) {
                    // Not an implicit static body, so the row stays.
                    apply_motion_type(*row, authored, deferred);
                }
                apply_mass_properties(*row, authored);
                row->shapeKey = built.leafKey;
                row->lastScale = pose.scale;
                row->sources = collision_sources(input, &built);
                note_support_change(before, support_state_of(*row));
            }
        }
        if (has_flag(dirty, record_dirty_flags::PROPERTIES)) {
            apply_body_properties(*row, authored);
        }
        mirror_applied_fields(row->mirror, authored, dirty);
        if (row->motion == motion_type::STATIC) {
            // A rebuild that made the body STATIC took its velocity, as a motion type written alone does (#358).
            note_frozen_velocity(*row);
        }
    }
    pendingScratch.clear();
}
}
