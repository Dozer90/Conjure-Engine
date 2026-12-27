#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/components.h"
#include "conjure/physics/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/log.h"
#include "conjure/ecs/chunk_view.h"
#include "conjure/ecs/query.h"
#include "conjure/ecs/system.h"
#include "conjure/scene/components.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/MassProperties.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/EActivation.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <span>
#include <utility>

namespace conjure::physics {

namespace {

    /// <summary>
    /// The owner has finished creating and reshaping bodies and the step has not started, so the push can
    /// read the dynamic body without a lock. The point of application stays in world coordinates.
    /// </summary>
    [[nodiscard]] bool scale_body_command(
      const JPH::BodyLockInterfaceNoLock &bodies,
      const body_record &row,
      math::vec3 &value
    ) noexcept {
        f32 mass = row.mirror.mass;
        if (mass == 0.0f) {
            const JPH::Body *body = bodies.TryGetBody(row.bodyId);
            if (body == nullptr || !body->IsDynamic()) {
                return false;
            }
            // With all translations locked Jolt's inverse mass is zero, but a force off centre can still spin it.
            const f32 inverseMass = body->GetMotionProperties()->GetInverseMass();
            mass = inverseMass == 0.0f ? body->GetShape()->GetMassProperties().mMass : 1.0f / inverseMass;
        }
        if (!(mass > 0.0f) || !std::isfinite(mass)) {
            return false;
        }
        value *= mass;
        return is_finite(value);
    }

    [[nodiscard]] bool velocities_differ(const rigid_body &a, const rigid_body &b) noexcept {
        return a.linearVelocity != b.linearVelocity || a.angularVelocity != b.angularVelocity;
    }

    [[nodiscard]] bool properties_differ(const rigid_body &a, const rigid_body &b) noexcept {
        return a.mass != b.mass || a.linearDamping != b.linearDamping || a.angularDamping != b.angularDamping
          || a.gravityFactor != b.gravityFactor || a.maxLinearVelocity != b.maxLinearVelocity;
    }

    /// <summary>
    /// Takes into a row's mirror what the pull wrote into the component, and nothing else: a field a system
    /// wrote after the push has to differ from the mirror still when the next push compares the two (#349).
    /// </summary>
    void mirror_pulled_fields(body_record &row, const rigid_body &pulled) noexcept {
        rigid_body &mirror = row.mirror;
        mirror.linearVelocity = pulled.linearVelocity;
        mirror.angularVelocity = pulled.angularVelocity;
        mirror.isSleeping = pulled.isSleeping;
        row.showsMoveLinear = row.moveExpiresLinear;
        row.showsMoveAngular = row.moveExpiresAngular;
    }

    /// <summary>
    /// Whether a body that follows its transform has another velocity than its component shows (#358). The
    /// pull asks before it writes, so a body that stands still stamps no chunk. The component is asked, not
    /// the row's mirror: teleport and the velocity setters change the body and the mirror together, and the
    /// component alone would go on showing the velocity of the last move.
    /// </summary>
    [[nodiscard]] bool carried_velocity_differs(const JPH::Body &carried, const rigid_body &shown) noexcept {
        return jolt::from_jolt(carried.GetLinearVelocity()) != shown.linearVelocity
          || jolt::from_jolt(carried.GetAngularVelocity()) != shown.angularVelocity;
    }

    /// <summary>
    /// Writes the velocity of a body that follows its transform into its component and its row's mirror, and
    /// nothing else: its poses are the push's, and it has no sleep state to show.
    /// </summary>
    void show_carried_velocity(const JPH::Body &carried, rigid_body &shown, rigid_body &mirror) noexcept {
        shown.linearVelocity = jolt::from_jolt(carried.GetLinearVelocity());
        shown.angularVelocity = jolt::from_jolt(carried.GetAngularVelocity());
        mirror.linearVelocity = shown.linearVelocity;
        mirror.angularVelocity = shown.angularVelocity;
    }

    /// <summary>
    /// What a pose composed from local_transform changed against the pose of the last pull. The two parts are
    /// told apart because a character that was only turned keeps what its ground carries it with (teleport_row).
    /// </summary>
    struct pose_change {
        bool position = false;
        bool rotation = false;

        [[nodiscard]] bool any() const noexcept {
            return position || rotation;
        }
    };

    [[nodiscard]] pose_change pose_difference(
      const math::transform &a,
      const math::transform &b,
      f32 positionEpsilon,
      f32 rotationEpsilon
    ) noexcept {
        pose_change change = {};
        change.position = !math::nearly_equal(a.position, b.position, positionEpsilon);
        change.rotation = !math::same_rotation(a.rotation, b.rotation, rotationEpsilon);
        return change;
    }

    // Only a rounded input has two representations. Keep the authored one across an unchanged pull,
    // including the round trip through the parent. Ordinary simulated rotations still copy bit for bit.
    void store_rotation(math::quat &local, const math::quat &simulated) noexcept {
        // For every awake body in every step: one that doesn't turn ends here, and the check is inline.
        if (local == simulated) {
            return;
        }
        const auto corrected = jolt::checked_rotation(local);
        if (!corrected) {
            return;
        }
        const math::quat turn = jolt::from_jolt(*corrected);
        if (turn != local && math::same_rotation(turn, simulated, 1.0e-6f)) {
            return;
        }
        local = simulated;
    }

    [[nodiscard]] f32 max_abs_component(const math::vec3 &value) noexcept {
        return std::max(std::abs(value.x), std::max(std::abs(value.y), std::abs(value.z)));
    }

    /// <summary>
    /// The speed in m/s that takes a point from 'from' to 'to' in 'seconds'.
    /// </summary>
    [[nodiscard]] f32 linear_pace(const math::vec3 &from, const math::vec3 &to, f32 seconds) noexcept {
        return seconds > 0.0f ? glm::length(to - from) / seconds : 0.0f;
    }

    /// <summary>
    /// The turn rate in rad/s that takes a body from the rotation 'from' to 'to' in 'seconds'. Taken as
    /// 2 sin(angle / 2), the length of the vector part of the rotation between the two: that is the angle
    /// itself for the small turn of one step, 0 for two equal rotations where the arc cosine of their dot
    /// product is all rounding, and it costs no trigonometry. A wide turn comes out up to a third low, which
    /// is still far above any rate it is compared with.
    /// </summary>
    [[nodiscard]] f32 angular_pace(const math::quat &from, const math::quat &to, f32 seconds) noexcept {
        if (!(seconds > 0.0f)) {
            return 0.0f;
        }
        const math::quat between = glm::conjugate(from) * to;
        return 2.0f * glm::length(math::vec3(between.x, between.y, between.z)) / seconds;
    }

    [[nodiscard]] u64 microseconds_since(u64 startTicks) noexcept {
        return static_cast<u64>(core::ticks_to_seconds(core::ticks_now() - startTicks) * 1.0e6);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// physics_world: step pipeline entry points

void physics_world::push_transforms(f32 fixedDeltaTime, ecs::command_buffer *deferred) {
    state &s = *mState;
    CONJURE_ASSERT(s.is_owner_thread(), "physics_world::push_transforms is owner-thread only");
    if (!s.is_owner_thread() || s.world == nullptr) {
        return;
    }
    const u64 start = core::ticks_now();
    // The row tables change below (creation, rebuilds, destruction through the flush), so queries
    // from other threads are refused until the end (STEP_IN_PROGRESS).
    s.busy.store(true, std::memory_order_release);
    s.pushRunning = true;

    // R6: the previous step's span dies here.
    s.contactPhase = contact_phase::IDLE;
    s.events.clear();
    s.eventKeys.clear();
    s.stats.contactEvents = 0;
    s.contacts.clear();

    ecs::command_buffer &buffer = deferred != nullptr ? *deferred : *s.ownDeferred;
    // A non-const access stamps its chunk with the world version current at that moment and the changed
    // filter keeps chunks stamped strictly after 'since'. The version only moves on structural changes and
    // scheduler runs, so the push bumps it itself: writes made after this point (the pull's own among them,
    // which the pose diff ignores) carry a version above the one remembered.
    const u64 since = s.sinceVersion;
    s.sinceVersion = s.world->version();
    s.world->bump_version();
    s.oneWay.check_parents(*s.world, s.ids.parent, since);
    const auto update_ignored = [&](JPH::PhysicsSystem *wake) {
        if (s.oneWay.paths_dirty()) {
            const contact_parts parts{
                s.compounds, s.childColliders, s.physicsSystem->GetBodyLockInterfaceNoLock(), s.records
            };
            s.oneWay.purge_ignored(s.world, wake, &parts);
        }
    };
    // Only existing rows can have old contacts. Apply queued Sleep after any wake.
    update_ignored(s.physicsSystem.get());
    // Collider and physics_material edits are found first, so the rebuilds below apply them in this push.
    if (!s.folderPaths.empty()) {
        s.check_folder_links(since);
    }
    if (!s.changedChildren.empty() || !s.childColliders.empty() || !s.compounds.empty()) {
        if (!s.retiredGroups.empty()) {
            for (const auto owner : s.retiredGroups) {
                s.change_owner(ecs::entity::from_u64(owner));
            }
            s.retiredGroups.clear();
        }
        s.resolve_children(buffer, since);
    }
    s.push_collider_changes(since);
    // Rebuilds go before the creations: one that replaces a body (a rigid_body removed so the colliders make
    // an implicit static body, an implicit static body given a rigid_body, an implicit static body whose
    // colliders became triggers (it has no motion properties, P21), a shape left without colliders) queues
    // the replacement for creation, which the flush below then creates in this same push.
    s.apply_rebuilds(buffer);
    s.flush_pending_creates(buffer);
    s.replacedInPush = false;
    s.push_changed_components(buffer, since);
    if (s.replacedInPush) {
        // A motion change pushed through the component can replace an implicit static body after the
        // flush above; its replacement is created here so that no fixed step runs without it.
        s.replacedInPush = false;
        s.flush_pending_creates(buffer);
    }
    // The last push's kinematic moves end here: after the component pass, which kept the velocities written
    // into rigid_body since, and before the commands, so a velocity or a new move queued since wins.
    s.expire_kinematic_moves();
    s.push_hierarchy_rows(fixedDeltaTime);
    s.apply_commands(fixedDeltaTime);
    s.settle_ended_moves();
    if (!s.waitingSensors.empty()) {
        s.connect_sensors();
    }
    // Keep the last group through rebuild so the owner can retain its usable shapes.
    for (const auto key : s.emptyGroups) {
        const auto entry = s.compounds.find(key);
        if (entry != s.compounds.end() && entry->second.children.empty()) {
            s.waitingOwners.erase(key);
            s.compounds.erase(entry);
        }
    }
    s.emptyGroups.clear();
    if (!s.joints.empty()) {
        s.push_joints();
    }

    if (deferred == nullptr && !s.ownDeferred->empty() && !s.world->is_locked()) {
        const ecs::flush_report report = s.world->flush(*s.ownDeferred);
        CONJURE_UNUSED(report);
    }
    // Every body this push took away, moved, reshaped, made a trigger or put on another layer is as the step
    // will see it, and a kinematic body that starts to move has its velocity: what rests on the space such
    // a body left or leaves, or in the space it took, is woken now, once (#348).
    s.wake_resting_bodies();
    // A second push can precede the next step. Record new rows now without treating them as moves.
    update_ignored(nullptr);
    s.pushRunning = false;
    s.busy.store(false, std::memory_order_release);
    s.stats.pushMicroseconds = microseconds_since(start);
}

void physics_world::step(f32 fixedDeltaTime) {
    step(fixedDeltaTime, 0);
}

void physics_world::step(f32 fixedDeltaTime, u64 stepEnd) {
    state &s = *mState;
    CONJURE_ASSERT(s.is_owner_thread(), "physics_world::step is owner-thread only");
    if (!s.is_owner_thread() || fixedDeltaTime <= 0.0f) {
        return;
    }
    const u64 start = core::ticks_now();
    if (!s.retiredGroups.empty()) {
        s.flush_retired();
    }
    s.contacts.ensure_slots(s.jobSystem.contact_slot_count());
    // After a step that lost the start of a contact, the listener hands over the pairs that go on without
    // being in the table, as long as the table can take them (code sweep F063).
    s.contactStepEnd = stepEnd == 0 ? s.contactStepEnd + 1 : stepEnd;
    s.flush_destroyed_pairs();
    const bool tableFull = s.activePairs.size() >= s.pairTableCapacity;
    s.contactsPromoting = s.contactsUntracked && !tableFull;
    untracked_pairs untracked = untracked_pairs::AS_RECORDED;
    if (tableFull) {
        untracked = untracked_pairs::SKIP;
    } else if (s.contactsPromoting) {
        untracked = untracked_pairs::PROMOTE;
    }
    s.contacts.begin_step(untracked);
    s.busy.store(true, std::memory_order_release);

    const contact_parts parts{
        s.compounds, s.childColliders, s.physicsSystem->GetBodyLockInterfaceNoLock(), s.records
    };
    s.oneWay.purge_ignored(s.world, nullptr, &parts);
    if (!s.oneWay.empty()) {
        s.oneWay.begin_step(
          *s.physicsSystem, parts, fixedDeltaTime, s.settings.collisionSteps, s.contacts.slot_count()
        );
        s.contacts.bind_platforms(&s.oneWay);
    }
    if (!s.platforms.empty()) {
        s.gather_riders();
    }
    if (s.world != nullptr) {
        s.step_characters(fixedDeltaTime);
    }
    const bool staged = !s.platforms.empty() && s.carry_riders(fixedDeltaTime);
    if (s.characterCount != 0) {
        s.contacts.bind_characters(s.records);
    }
    JPH::EPhysicsUpdateError error = JPH::EPhysicsUpdateError::None;
    s.jobSystem.run_parallel([&]() {
        error = s.physicsSystem->Update(
          fixedDeltaTime,
          static_cast<int>(s.settings.collisionSteps),
          s.tempAllocator.get(),
          &s.jobSystem
        );
    });

    s.contacts.bind_characters({});
    if (!s.oneWay.empty()) {
        s.contacts.bind_platforms(nullptr);
        s.oneWay.end_step(*s.physicsSystem);
    }
    if (staged) {
        s.finish_platform_characters();
    }
    const std::span<const u64> removed = s.contacts.take_removed_pairs();
    if (!removed.empty()) {
        s.wake_after_separation(removed);
    }
    s.busy.store(false, std::memory_order_release);
    if (error != JPH::EPhysicsUpdateError::None) {
        ++s.stats.updateErrors;
        if (s.updateErrorWarnings.should_log()) {
            const JPH::uint32 bits = static_cast<JPH::uint32>(error);
            const auto flagged = [bits](JPH::EPhysicsUpdateError flag) {
                return (bits & static_cast<JPH::uint32>(flag)) != 0;
            };
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "PhysicsSystem::Update reported{}{}{}; raise maxContactConstraints / maxBodyPairs",
              flagged(JPH::EPhysicsUpdateError::ManifoldCacheFull) ? " ManifoldCacheFull" : "",
              flagged(JPH::EPhysicsUpdateError::BodyPairCacheFull) ? " BodyPairCacheFull" : "",
              flagged(JPH::EPhysicsUpdateError::ContactConstraintsFull) ? " ContactConstraintsFull" : ""
            );
        }
    }
    s.report_scratch_overflow();
    s.contactPhase = contact_phase::AFTER_STEP;
    s.stats.stepMicroseconds = microseconds_since(start);
}

void physics_world::pull_transforms(ecs::system_context *context) {
    state &s = *mState;
    if (s.world == nullptr) {
        return;
    }
    const u64 start = core::ticks_now();
    // Rows are written from the chunk pass (worker threads) and the serial tail: no query meanwhile.
    s.busy.store(true, std::memory_order_release);
    if (context != nullptr) {
        // The persistent query fans out through the system's parallel_for_chunks (P15): a view built
        // per run would allocate its match list every step. The query is only the match list here: the
        // dispatching system_context builds every chunk view with itself as the validating context, so
        // the Debug write validation of 01_ecs.md 3.5 checks the chunk writes against this system's
        // declaration without the query being bound to it.
        context->parallel_for_chunks(*s.pullQuery, [&s](ecs::chunk_view &chunk, ecs::command_buffer &) {
            s.pull_chunk(chunk);
        });
    } else {
        s.pullQuery->for_each_chunk([&s](ecs::chunk_view &chunk) {
            s.pull_chunk(chunk);
        });
    }
    s.pull_parented_rows();
    s.clear_frozen_velocities();
    s.pull_characters();
    s.busy.store(false, std::memory_order_release);
    s.stats.pullMicroseconds = microseconds_since(start);
}


/*===========================================================================*/
/*===========================================================================*/
// state: push

void physics_world::state::push_collider_changes(u64 since) {
    for (std::optional<ecs::query> &changes : colliderChangeQueries) {
        ecs::query_desc desc = changes->desc();
        desc.sinceVersion = since;
        changes->reset(desc);
        changes->for_each_chunk([&](ecs::chunk_view &chunk) {
            const bool shapeEdited = chunk.column_version(ids.box) > since || chunk.column_version(ids.sphere) > since
              || chunk.column_version(ids.capsule) > since || chunk.column_version(ids.convex) > since
              || chunk.column_version(ids.mesh) > since;
            const bool surfaceEdited = chunk.column_version(ids.material) > since;
            // A body with a rigid_body and a character follow their transform in push_changed_components.
            const bool followsHere = !chunk.has(ids.rigidBody) && !chunk.has(ids.character);
            // A parked entity has no row: it is tried again when its colliders or its motion type are no
            // longer the ones it was parked with (code sweep F061).
            const bool retriesHere = !parked.empty()
              && (shapeEdited || chunk.column_version(ids.rigidBody) > since);
            // A mesh_collider is left out of a DYNAMIC body's shape, so for a body that has one a change of
            // motion type to or from DYNAMIC is a change of shape too (code sweep F412). It is found here,
            // before apply_rebuilds, so that the shape and the motion type change in the same push.
            const bool meshMotionHere = chunk.has(ids.mesh) && chunk.has(ids.rigidBody)
              && chunk.column_version(ids.rigidBody) > since;
            if (!shapeEdited && !surfaceEdited && !followsHere && !retriesHere && !meshMotionHere) {
                // Only local_transform or rigid_body was stamped, which the pull does to every awake body's
                // chunk.
                return;
            }
            const std::span<const ecs::entity> entities = chunk.entities();
            const std::span<const box_collider> boxes = chunk.get_optional<const box_collider>();
            const std::span<const sphere_collider> spheres = chunk.get_optional<const sphere_collider>();
            const std::span<const capsule_collider> capsules = chunk.get_optional<const capsule_collider>();
            const std::span<const convex_collider> convexes = chunk.get_optional<const convex_collider>();
            const std::span<const mesh_collider> meshes = chunk.get_optional<const mesh_collider>();
            const std::span<const physics_material> materials = chunk.get_optional<const physics_material>();
            const std::span<const rigid_body> bodies = chunk.get_optional<const rigid_body>();
            const auto collidersOf = [&](u32 index) {
                shape_build_input colliders = {};
                colliders.box = boxes.empty() ? nullptr : &boxes[index];
                colliders.sphere = spheres.empty() ? nullptr : &spheres[index];
                colliders.capsule = capsules.empty() ? nullptr : &capsules[index];
                colliders.convex = convexes.empty() ? nullptr : &convexes[index];
                colliders.mesh = meshes.empty() ? nullptr : &meshes[index];
                return colliders;
            };
            const u32 count = chunk.count();
            for (u32 index = 0; index < count; ++index) {
                body_record *row = find_row(entities[index]);
                if (row == nullptr) {
                    // An entity waiting in pendingCreate is built from its components by the flush.
                    if (retriesHere) {
                        const motion_type motion = bodies.empty() ? motion_type::STATIC : bodies[index].motionType;
                        retry_parked(entities[index], collidersOf(index), motion);
                    }
                    continue;
                }
                if (row->kind != record_kind::BODY) {
                    // The capsule ignores colliders. Sliding reads its material in push_changed_components.
                    continue;
                }
                if (shapeEdited && collider_signature(collidersOf(index)) != row->colliderSignature) {
                    mark_rebuild(row->entity, record_dirty_flags::SHAPE);
                }
                if (meshMotionHere) {
                    const motion_type wanted = bodies[index].motionType;
                    const bool becomesDynamic = wanted == motion_type::DYNAMIC;
                    const bool isDynamic = row->motion == motion_type::DYNAMIC;
                    if (becomesDynamic != isDynamic && !row->implicitStatic) {
                        mark_rebuild(
                          row->entity,
                          record_dirty_flags::MOTION | record_dirty_flags::PROPERTIES | record_dirty_flags::SHAPE
                        );
                    }
                }
                if (surfaceEdited) {
                    const physics_material surface = materials.empty() ? physics_material() : materials[index];
                    if (surface != row->surface) {
                        mark_rebuild(row->entity, record_dirty_flags::PROPERTIES);
                    }
                }
                if (followsHere && !row->hasParent) {
                    follow_root_transform(*row);
                }
            }
        });
    }
}

void physics_world::state::follow_root_transform(body_record &row) {
    const math::transform pose = compose_world_pose(row.entity).value_or(row.lastPulled);
    const pose_change change = pose_difference(pose, row.lastPulled, TELEPORT_EPSILON, TELEPORT_EPSILON);
    if (!row.awaitingPull && change.any()) {
        teleport_row(row, pose, change.position);
    }
    if (!math::nearly_equal(pose.scale, row.lastScale, 1.0e-6f)) {
        mark_rebuild(row.entity, record_dirty_flags::SHAPE);
    }
}

void physics_world::state::push_changed_components(ecs::command_buffer &deferred, u64 since) {
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();

    const auto visitBody = [&](ecs::entity target, const rigid_body &body) {
        body_record *row = find_row(target);
        if (row == nullptr || row->kind != record_kind::BODY) {
            return;
        }
        if (body != row->mirror) {
            record_dirty_flags dirty = record_dirty_flags::NONE;
            if (body.motionType != row->mirror.motionType || body.flags != row->mirror.flags) {
                dirty |= record_dirty_flags::MOTION | record_dirty_flags::PROPERTIES;
            }
            if (body.layer != row->mirror.layer) {
                dirty |= record_dirty_flags::LAYER;
            }
            if (properties_differ(body, row->mirror)) {
                dirty |= record_dirty_flags::PROPERTIES;
            }
            if (has_flag(dirty, record_dirty_flags::MOTION) || has_flag(dirty, record_dirty_flags::LAYER)) {
                // Before the velocities: one written together with a change from STATIC is for the body the
                // row becomes, and a STATIC row takes none (#349).
                apply_motion_type(*row, body, deferred);
                row = find_row(target);
                if (row == nullptr) {
                    return;
                }
            }
            if (has_flag(dirty, record_dirty_flags::PROPERTIES)) {
                // Mass, damping, lock flags, the speed limit and gyroscopic force reach Jolt here, no shape
                // rebuild. Before the velocities too: Jolt cuts a velocity down to what the body's locks and
                // speed limit allow at the moment it is set, so one written together with the lock or the
                // limit that stood in its way has to find the body as that write leaves it (#349).
                apply_body_properties(*row, body);
            }
            if (velocities_differ(body, row->mirror) && row->motion != motion_type::STATIC) {
                // A velocity written into the component is the caller's: the move it follows no longer ends it.
                if (body.linearVelocity != row->mirror.linearVelocity) {
                    row->moveExpiresLinear = false;
                    row->showsMoveLinear = false;
                }
                if (body.angularVelocity != row->mirror.angularVelocity) {
                    row->moveExpiresAngular = false;
                    row->showsMoveAngular = false;
                }
                if (!row->movesWithTransform) {
                    // A kinematic body started with a velocity leaves what rests on it behind like one that
                    // is moved (#348). One that follows its transform is moved to it below, whatever is
                    // written here.
                    note_kinematic_start(*row, glm::length(body.linearVelocity), glm::length(body.angularVelocity));
                }
                bodies.SetLinearAndAngularVelocity(
                  row->bodyId,
                  jolt::to_jolt(body.linearVelocity),
                  jolt::to_jolt(body.angularVelocity)
                );
            }
            row->mirror = body;
            if (row->motion == motion_type::STATIC) {
                // The body became STATIC and lost its velocity, or one was written to it that it cannot
                // take: the component has to show zero again (#358).
                note_frozen_velocity(*row);
            }
        }

        if (row->movesWithTransform || row->hasParent) {
            // Kinematic rows that follow their transform and parented rows are re-posed by
            // push_hierarchy_rows every step.
            return;
        }
        follow_root_transform(*row);
    };
    ecs::query_desc bodyDesc = bodyChangeQuery->desc();
    bodyDesc.sinceVersion = since;
    bodyChangeQuery->reset(bodyDesc);
    bodyChangeQuery->for_each_chunk([&](ecs::chunk_view &chunk) {
        const std::span<const ecs::entity> entities = chunk.entities();
        const std::span<const rigid_body> column = chunk.get<const rigid_body>();
        const u32 count = chunk.count();
        for (u32 index = 0; index < count; ++index) {
            visitBody(entities[index], column[index]);
        }
    });

    // Characters teleported or reshaped through their components.
    const auto visitCharacter = [&](ecs::entity target, const character_controller &controller) {
        body_record *row = find_row(target);
        if (row == nullptr || row->kind != record_kind::CHARACTER || row->character == nullptr) {
            return;
        }
        if (controller.rideMovingGround && controller.slideOnMovingGround) {
            // Push already reads materials. Keep the character step independent of that column.
            const auto *material = read_counting<physics_material>(target);
            row->surface = material == nullptr ? physics_material{} : *material;
        }
        if (controller.radius != row->characterMirror.radius || controller.height != row->characterMirror.height
          || controller.layer != row->characterMirror.layer || controller.padding != row->characterMirror.padding
          || controller.maxSlopeAngleRadians != row->characterMirror.maxSlopeAngleRadians
          || controller.stepHeight != row->characterMirror.stepHeight || controller.mass != row->characterMirror.mass
          || controller.maxStrength != row->characterMirror.maxStrength
          || controller.flags != row->characterMirror.flags) {
            mark_rebuild(target, record_dirty_flags::SHAPE);
        }
        if (row->hasParent) {
            return;   // push_hierarchy_rows
        }
        const math::transform pose = compose_world_pose(target).value_or(row->lastPulled);
        const pose_change change = pose_difference(pose, row->lastPulled, TELEPORT_EPSILON, TELEPORT_EPSILON);
        if (!row->awaitingPull && change.any()) {
            teleport_row(*row, pose, change.position);
        }
        // The capsule is not scaled, so a new scale needs no rebuild: the pull writes it into the render pose.
        row->lastScale = pose.scale;
    };
    ecs::query_desc characterDesc = characterChangeQuery->desc();
    characterDesc.sinceVersion = since;
    characterChangeQuery->reset(characterDesc);
    characterChangeQuery->for_each_chunk([&](ecs::chunk_view &chunk) {
        const std::span<const ecs::entity> entities = chunk.entities();
        const std::span<const character_controller> column = chunk.get<const character_controller>();
        const u32 count = chunk.count();
        for (u32 index = 0; index < count; ++index) {
            visitCharacter(entities[index], column[index]);
        }
    });
}

void physics_world::state::report_scratch_overflow() {
    const u64 requests = tempAllocator->heap_requests();
    if (requests == scratchHeapRequestsSeen) {
        return;
    }
    const u64 added = requests - scratchHeapRequestsSeen;
    scratchHeapRequestsSeen = requests;
    const u64 total = static_cast<u64>(stats.tempAllocatorOverflows) + added;
    stats.tempAllocatorOverflows = static_cast<u32>(std::min<u64>(total, std::numeric_limits<u32>::max()));
    if (scratchWarnings.should_log()) {
        CONJURE_LOG_WARN(
          LOG_PHYSICS,
          "a step needed more scratch memory than tempAllocatorBytes ({} bytes): {} request(s) came from the "
          "heap; the most in use at once so far is {} bytes. Raise physics_settings::tempAllocatorBytes",
          tempAllocator->block_bytes(),
          added,
          tempAllocator->peak_bytes()
        );
    }
}

void physics_world::state::push_hierarchy_rows(f32 fixedDeltaTime) {
    refresh_row_lists();
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    for (const u32 rowIndex : hierarchyRows) {
        body_record &row = records[rowIndex];
        if (row.is_free()) {
            continue;
        }
        if (row.kind == record_kind::BODY && row.movesWithTransform) {
            const math::transform pose = compose_world_pose(row.entity).value_or(row.lastPulled);
            // The push in which the plate starts to move tells the wake pass, while the plate is still where
            // the bodies on it rest (#348). lastPulled is the pose the last push moved it to.
            note_kinematic_start(
              row,
              linear_pace(row.lastPulled.position, pose.position, fixedDeltaTime),
              angular_pace(row.lastPulled.rotation, pose.rotation, fixedDeltaTime)
            );
            if (!platforms.empty()) {
                const auto *body = physicsSystem->GetBodyLockInterfaceNoLock().TryGetBody(row.bodyId);
                if (body != nullptr) {
                    // A transform leap beyond the body's bounds has neither a take-off nor a braking impulse.
                    const auto &bounds = body->GetWorldSpaceBounds();
                    auto destination = bounds;
                    destination.Translate(jolt::to_jolt(pose.position - row.lastPulled.position));
                    if (!bounds.Overlaps(destination)) {
                        reset_platform(row.entity, 2);
                    }
                }
            }
            bodies.MoveKinematic(
              row.bodyId,
              jolt::to_jolt(pose.position),
              jolt::to_jolt(pose.rotation),
              fixedDeltaTime
            );
            row.lastPulled = pose;
            // The pull writes no pose for this row, so the render pose follows the transform here: like a pulled
            // body, the body reaches 'current' at the end of the step. firstPull is only cleared once the
            // component exists (it can still sit in a deferred buffer at the first push), so the next push
            // does not interpolate from a stale pose.
            scene::interpolated_transform *interpolated = write<scene::interpolated_transform>(row.entity);
            if (interpolated != nullptr) {
                interpolated->previous = row.firstPull ? pose : interpolated->current;
                interpolated->current = pose;
                row.firstPull = false;
            }
            if (!math::nearly_equal(pose.scale, row.lastScale, 1.0e-6f)) {
                mark_rebuild(row.entity, record_dirty_flags::SHAPE);
            }
            continue;
        }
        if (!row.hasParent) {
            continue;
        }
        // The changed filter of push_changed_components only sees the row's own columns, so a parented
        // body or character is composed every push: an ancestor moved by gameplay or by its own body
        // would otherwise never reach Jolt. Only the rows of hierarchyRows are walked (code sweep F417).
        const math::transform pose = compose_world_pose(row.entity).value_or(row.lastPulled);
        // The pose is the pull's local = parentWorld^-1 * world recomposed, whose rounding grows with the
        // coordinates on either side of the round trip (|local| covers a far parent with a child near the
        // origin): far from the origin it exceeds the absolute tolerance and would teleport the row every push.
        const scene::local_transform *local = read<scene::local_transform>(row.entity);
        const f32 magnitude = std::max(
          std::max(max_abs_component(pose.position), max_abs_component(row.lastPulled.position)),
          local != nullptr ? max_abs_component(local->position) : 0.0f
        );
        const f32 positionEpsilon = std::max(TELEPORT_EPSILON, magnitude * TELEPORT_RELATIVE_EPSILON);
        const pose_change change = pose_difference(pose, row.lastPulled, positionEpsilon, TELEPORT_EPSILON);
        if (!row.awaitingPull && change.any()) {
            teleport_row(row, pose, change.position);
        }
        if (row.kind == record_kind::CHARACTER) {
            // As in push_changed_components: the capsule is not scaled, the render pose follows the scale.
            row.lastScale = pose.scale;
        } else if (!math::nearly_equal(pose.scale, row.lastScale, 1.0e-6f)) {
            mark_rebuild(row.entity, record_dirty_flags::SHAPE);
        }
    }
}

void physics_world::state::teleport_row(body_record &row, const math::transform &pose, bool positionChanged) {
    if (row.kind == record_kind::CHARACTER) {
        if (row.character == nullptr) {
            return;
        }
        if (positionChanged) {
            reposition_character(row, pose.position, pose.rotation);
        } else {
            // Turned on the spot, which is how gameplay turns a character (the engine never does): it stands
            // where it stood, so its ground state still holds and the ground goes on carrying it.
            const JPH::Quat rotation = jolt::to_jolt(pose.rotation);
            // A tilt can take the head out from under a crate. Allow about a quarter of a degree per step
            // so rounding in RotateAxisY during pure yaw never starts a support query. A slower tilt keeps
            // the contact, and the inner capsule keeps the crate awake while it rests there.
            if (row.character->GetRotation().RotateAxisY().Dot(rotation.RotateAxisY()) < 0.99999f) {
                note_support_gone(support_state_of(row));
            }
            row.character->SetRotation(rotation);
        }
    } else {
        if (positionChanged) {
            oneWay.teleported(row.bodyId, physicsSystem->GetBodyInterface());
        }
        // The body takes itself from under what sleeps on it, and may land in what sleeps elsewhere (#348).
        if (!platforms.empty()) {
            reset_platform(row.entity);
        }
        const support_state before = support_state_of(row);
        physicsSystem->GetBodyInterface().SetPositionAndRotation(
          row.bodyId,
          jolt::to_jolt(pose.position),
          jolt::to_jolt(pose.rotation),
          row.motion == motion_type::STATIC ? JPH::EActivation::DontActivate : JPH::EActivation::Activate
        );
        note_support_change(before, support_state_of(row));
        if (!joints.empty() && row.motion == motion_type::STATIC) {
            wake_joint_partners(row.entity);
        }
    }
    row.lastPulled.position = pose.position;
    row.lastPulled.rotation = pose.rotation;
    scene::interpolated_transform *interpolated = write<scene::interpolated_transform>(row.entity);
    if (interpolated != nullptr) {
        interpolated->previous.position = pose.position;
        interpolated->previous.rotation = pose.rotation;
        interpolated->current.position = pose.position;
        interpolated->current.rotation = pose.rotation;
    }
}

void physics_world::state::reposition_character(
  body_record &row,
  const math::vec3 &position,
  const math::quat &rotation
) {
    const support_state before = support_state_of(row);
    if (!platforms.empty()) {
        reset_platform(row.entity);
    }
    oneWay.teleported(row.bodyId, physicsSystem->GetBodyInterface());
    row.character->SetPosition(jolt::to_jolt(position));
    row.character->SetRotation(jolt::to_jolt(rotation));
    note_support_change(before, support_state_of(row));
    // The character keeps the ground state of the place it left until its next update, so the step that
    // follows must not carry it with that ground's velocity, and what it carried so far ends here (code sweep
    // F421). Only the horizontal carrying ends: the vertical rule of that step still reads the stale ground.
    // Jolt still holds the velocity of the last step with the carried share in it: taken out now, a pull
    // that runs before the next step goes on reading the character's own velocity.
    row.character->SetLinearVelocity(row.character->GetLinearVelocity() - jolt::to_jolt(row.carriedVelocity));
    row.carriedVelocity = math::vec3(0.0f);
    row.skipGroundCarry = true;
}

void physics_world::state::write_local_pose(ecs::entity target, const math::transform &worldPose) {
    scene::local_transform *local = write<scene::local_transform>(target);
    if (local == nullptr) {
        return;
    }
    const scene::parent *link = read<scene::parent>(target);
    if (link == nullptr || link->value.is_null() || !world->is_alive(link->value)) {
        local->position = worldPose.position;
        store_rotation(local->rotation, worldPose.rotation);
        return;
    }
    const auto parentWorld = collider_pose(*world, link->value);
    if (!parentWorld) {
        return;
    }
    const math::transform relative = parentWorld->inverse() * worldPose;
    local->position = relative.position;
    store_rotation(local->rotation, relative.rotation);
}

void physics_world::state::apply_commands(f32 fixedDeltaTime) {
    if (commands.empty()) {
        return;
    }
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    commandsScratch.clear();
    const math::vec3 gravityBefore = gravity;
    for (body_command &command : commands) {
        if (command.type == body_command::kind::SET_GRAVITY) {
            gravity = command.vectorA;
            physicsSystem->SetGravity(jolt::to_jolt(gravity));
            continue;
        }
        body_record *row = find_row(command.target);
        if (row == nullptr) {
            if (is_pending(command.target) && !command.kept) {
                body_command carried = command;
                carried.kept = true;
                commandsScratch.push_back(carried);
            } else {
                ++stats.droppedCommands;
            }
            continue;
        }
        // queue() refused what cannot apply when the body existed, by the kind its components described.
        // What still arrives here mismatched was accepted for an entity that was pending at the call, or
        // the components changed again between the call and this push: the late, counted drop.
        if (!command_applies(command.type, target_of_row(*row))) {
            ++stats.droppedCommands;
            continue;
        }
        if (row->kind == record_kind::CHARACTER) {
            apply_character_command(*row, command);
            continue;
        }
        if (command.scaleByMass
          && !scale_body_command(physicsSystem->GetBodyLockInterfaceNoLock(), *row, command.vectorA)) {
            ++stats.droppedCommands;
            continue;
        }
        const JPH::BodyID id = row->bodyId;
        switch (command.type) {
            case body_command::kind::ADD_FORCE:
                bodies.AddForce(id, jolt::to_jolt(command.vectorA));
                break;
            case body_command::kind::ADD_FORCE_AT:
                bodies.AddForce(id, jolt::to_jolt(command.vectorA), jolt::to_jolt(command.vectorB));
                break;
            case body_command::kind::ADD_IMPULSE:
                bodies.AddImpulse(id, jolt::to_jolt(command.vectorA));
                break;
            case body_command::kind::ADD_IMPULSE_AT:
                bodies.AddImpulse(id, jolt::to_jolt(command.vectorA), jolt::to_jolt(command.vectorB));
                break;
            case body_command::kind::ADD_TORQUE:
                bodies.AddTorque(id, jolt::to_jolt(command.vectorA));
                break;
            case body_command::kind::ADD_ANGULAR_IMPULSE:
                bodies.AddAngularImpulse(id, jolt::to_jolt(command.vectorA));
                break;
            case body_command::kind::SET_LINEAR_VELOCITY:
                if (!row->movesWithTransform) {
                    note_kinematic_start(*row, glm::length(command.vectorA), -1.0f);   // as in visitBody (#348)
                }
                bodies.SetLinearVelocity(id, jolt::to_jolt(command.vectorA));
                // A native command changes Jolt alone. While the component still shows a one-step
                // move, keep its published value for the switch observer until the pull replaces it.
                if (!row->showsMoveLinear) {
                    row->mirror.linearVelocity = command.vectorA;
                }
                row->moveExpiresLinear = false;   // queued after a move: the caller's velocity stays
                break;
            case body_command::kind::SET_ANGULAR_VELOCITY:
                if (!row->movesWithTransform) {
                    note_kinematic_start(*row, -1.0f, glm::length(command.vectorA));
                }
                bodies.SetAngularVelocity(id, jolt::to_jolt(command.vectorA));
                if (!row->showsMoveAngular) {
                    row->mirror.angularVelocity = command.vectorA;
                }
                row->moveExpiresAngular = false;
                break;
            case body_command::kind::TELEPORT: {
                if (!platforms.empty()) {
                    reset_platform(row->entity);
                }
                oneWay.teleported(id, bodies);
                const support_state before = support_state_of(*row);   // as in teleport_row (#348)
                bodies.SetPositionAndRotation(
                  id,
                  jolt::to_jolt(command.vectorA),
                  jolt::to_jolt(command.rotation),
                  row->motion == motion_type::STATIC ? JPH::EActivation::DontActivate : JPH::EActivation::Activate
                );
                note_support_change(before, support_state_of(*row));
                if (!joints.empty() && row->motion == motion_type::STATIC) {
                    wake_joint_partners(row->entity);
                }
                if (row->motion != motion_type::STATIC) {
                    bodies.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                    // As for a velocity command, the pull has yet to publish the stop.
                    if (!row->showsMoveLinear) {
                        row->mirror.linearVelocity = math::vec3(0.0f);
                    }
                    if (!row->showsMoveAngular) {
                        row->mirror.angularVelocity = math::vec3(0.0f);
                    }
                    row->movingLinear = false;
                    row->movingAngular = false;
                }
                row->lastPulled.position = command.vectorA;
                row->lastPulled.rotation = command.rotation;
                scene::interpolated_transform *interpolated = write<scene::interpolated_transform>(row->entity);
                if (interpolated != nullptr) {
                    interpolated->previous = row->lastPulled;
                    interpolated->current = row->lastPulled;
                }
                if (row->motion == motion_type::STATIC || row->movesWithTransform) {
                    // The pull writes no pose for this row (3.7), so the transform is written now; the next
                    // push then compares later edits of it against the teleported pose.
                    write_local_pose(row->entity, row->lastPulled);
                } else {
                    row->awaitingPull = true;
                    row->firstPull = true;
                }
                break;
            }
            case body_command::kind::MOVE_KINEMATIC:
                // The push in which the body starts to move tells the wake pass, as for a plate that follows
                // its transform (#348). lastPulled is where the last pull found the body.
                note_kinematic_start(
                  *row,
                  linear_pace(row->lastPulled.position, command.vectorA, fixedDeltaTime),
                  angular_pace(row->lastPulled.rotation, command.rotation, fixedDeltaTime)
                );
                // Plain kinematic rows only (command_applies): the pull writes the reached pose back.
                bodies.MoveKinematic(
                  id,
                  jolt::to_jolt(command.vectorA),
                  jolt::to_jolt(command.rotation),
                  fixedDeltaTime
                );
                row->awaitingPull = true;
                // The velocity Jolt set lasts this step only: the next push zeroes it (L-hands-1).
                if (!row->moveExpiresLinear && !row->moveExpiresAngular) {
                    kinematicMoves.push_back(row->entity);
                }
                row->moveExpiresLinear = true;
                row->moveExpiresAngular = true;
                break;
            case body_command::kind::ACTIVATE:
                if (row->motion != motion_type::STATIC) {
                    bodies.ActivateBody(id);
                    awake[id.GetIndex()].store(1, std::memory_order_relaxed);
                }
                break;
            case body_command::kind::DEACTIVATE:
                if (row->motion != motion_type::STATIC) {
                    bodies.DeactivateBody(id);
                    awake[id.GetIndex()].store(0, std::memory_order_relaxed);
                    // Jolt takes the velocity of a body it puts to sleep.
                    row->movingLinear = false;
                    row->movingAngular = false;
                }
                break;
            case body_command::kind::CHARACTER_MOVE:
            case body_command::kind::SET_GRAVITY:
                // Neither reaches a body row: command_applies drops the first, the loop head takes the second.
                break;
        }
    }
    if (gravity != gravityBefore) {
        // Jolt wakes nobody for a new gravity, so what sleeps would stay where the old one put it. Asked
        // once, of the gravity that all of the push's commands leave: two systems that set it in turn and
        // end on the old value change nothing between two steps, and would keep every body awake.
        wake_dynamic_bodies();
    }
    commands.swap(commandsScratch);
    commandsScratch.clear();
}

void physics_world::state::expire_kinematic_moves() {
    if (kinematicMoves.empty()) {
        return;
    }
    JPH::BodyInterface &bodies = physicsSystem->GetBodyInterface();
    for (const ecs::entity target : kinematicMoves) {
        // A row destroyed since the move was reset (destroy_body), and a reused row starts with clear flags.
        body_record *row = find_row(target);
        if (row == nullptr || row->kind != record_kind::BODY) {
            continue;
        }
        // The pull writes the zero into rigid_body after the next step; the mirror keeps the moved velocity the
        // last pull wrote, so the component, which still holds it, does not read as a change to push back. A body
        // made dynamic since the move is no longer moved: it keeps the velocity its component showed at release.
        if (row->motion == motion_type::KINEMATIC) {
            if (row->moveExpiresLinear) {
                bodies.SetLinearVelocity(row->bodyId, JPH::Vec3::sZero());
            }
            if (row->moveExpiresAngular) {
                bodies.SetAngularVelocity(row->bodyId, JPH::Vec3::sZero());
            }
        }
        row->moveExpiresLinear = false;
        row->moveExpiresAngular = false;
    }
    // The rows keep the moving flags of the move that ended: a move or a velocity that follows in this push
    // is no start when it goes on at that pace. settle_ended_moves clears them for the bodies that stop.
    endedMoves.clear();
    endedMoves.swap(kinematicMoves);
}

void physics_world::state::settle_ended_moves() {
    if (endedMoves.empty()) {
        return;
    }
    // Without a lock, as in support_state_of: the owner thread, outside PhysicsSystem::Update.
    const JPH::BodyInterface &bodies = physicsSystem->GetBodyInterfaceNoLock();
    for (const ecs::entity target : endedMoves) {
        body_record *row = find_row(target);
        if (row == nullptr || row->kind != record_kind::BODY || row->motion != motion_type::KINEMATIC) {
            continue;
        }
        // A half that no new move took over (its moveExpires flag is clear) was zeroed when the move ended.
        // If it is zero still, nothing set a velocity since and the body stands still in that half; a
        // velocity set since has put its own pace into the flag.
        if (!row->moveExpiresLinear && bodies.GetLinearVelocity(row->bodyId) == JPH::Vec3::sZero()) {
            row->movingLinear = false;
        }
        if (!row->moveExpiresAngular && bodies.GetAngularVelocity(row->bodyId) == JPH::Vec3::sZero()) {
            row->movingAngular = false;
        }
    }
    endedMoves.clear();
}

void physics_world::state::apply_character_command(body_record &row, const body_command &command) {
    switch (command.type) {
        case body_command::kind::CHARACTER_MOVE:
            // Kept in the row: the push declares character_controller as a read.
            row.stepVelocity = command.vectorA;
            row.hasDesiredVelocity = true;
            return;
        case body_command::kind::TELEPORT:
            if (row.character == nullptr) {
                ++stats.droppedCommands;
                return;
            }
            reposition_character(row, command.vectorA, command.rotation);
            row.lastPulled.position = command.vectorA;
            row.lastPulled.rotation = command.rotation;
            row.awaitingPull = true;
            row.firstPull = true;
            return;
        case body_command::kind::ACTIVATE:
        case body_command::kind::DEACTIVATE:
            // A character never sleeps: wake and sleep succeed and change nothing, as on a static body.
            return;
        case body_command::kind::ADD_FORCE:
        case body_command::kind::ADD_FORCE_AT:
        case body_command::kind::ADD_IMPULSE:
        case body_command::kind::ADD_IMPULSE_AT:
        case body_command::kind::ADD_TORQUE:
        case body_command::kind::ADD_ANGULAR_IMPULSE:
        case body_command::kind::SET_LINEAR_VELOCITY:
        case body_command::kind::SET_ANGULAR_VELOCITY:
        case body_command::kind::MOVE_KINEMATIC:
        case body_command::kind::SET_GRAVITY:
            // Not for characters: command_applies dropped these before the call.
            return;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// state: pull

void physics_world::state::pull_chunk(ecs::chunk_view &chunk) {
    const std::span<const ecs::entity> entities = chunk.entities();
    const u32 count = chunk.count();
    // No step runs during the pull, so the bodies are read without locks (3.7): one body lookup per row
    // instead of one per BodyInterface call.
    const JPH::BodyLockInterfaceNoLock &joltBodies = physicsSystem->GetBodyLockInterfaceNoLock();

    // The non-const spans are acquired at the first row that needs writing: acquiring one stamps the
    // chunk, so a chunk whose bodies all sleep is left untouched without a second pass over the rows
    // (every row resolves its record once). The poses have their own first row: a body that follows its
    // transform is only shown its velocity, and is compared through the const span, which stamps nothing.
    std::span<rigid_body> bodies = {};
    std::span<const rigid_body> shown = {};
    std::span<scene::interpolated_transform> interpolated = {};
    std::span<scene::local_transform> locals = {};
    for (u32 index = 0; index < count; ++index) {
        body_record *row = find_row(entities[index]);
        if (row == nullptr || row->kind != record_kind::BODY || row->motion == motion_type::STATIC
          || row->hasParent) {
            continue;
        }
        if (row->movesWithTransform) {
            // The push moves this body and writes its poses. What is left for the pull is the velocity the
            // move gave it, which the body keeps when it is let go (#358).
            const JPH::Body *carried = joltBodies.TryGetBody(row->bodyId);
            if (carried == nullptr) {
                continue;
            }
            if (shown.empty()) {
                shown = chunk.get<const rigid_body>();
            }
            if (carried_velocity_differs(*carried, shown[index])) {
                if (bodies.empty()) {
                    bodies = chunk.get<rigid_body>();
                }
                show_carried_velocity(*carried, bodies[index], row->mirror);
            }
            continue;
        }
        const bool awakeNow = is_awake(*row);
        if (!awakeNow && row->mirror.isSleeping && !row->firstPull && !row->awaitingPull) {
            continue;
        }
        const JPH::Body *joltBody = joltBodies.TryGetBody(row->bodyId);
        if (joltBody == nullptr) {
            continue;
        }
        if (bodies.empty()) {
            bodies = chunk.get<rigid_body>();
        }
        if (interpolated.empty()) {
            interpolated = chunk.get<scene::interpolated_transform>();
            locals = chunk.get<scene::local_transform>();
        }
        math::transform current = {};
        current.position = jolt::from_jolt(joltBody->GetPosition());
        current.rotation = jolt::from_jolt(joltBody->GetRotation());
        current.scale = locals[index].scale;

        // A row pulled while not awake is seen asleep for the first time (or is a first pull of a sleeping
        // body): its render pose must stand still, not keep blending between its last two poses.
        interpolated[index].previous = (row->firstPull || !awakeNow) ? current : interpolated[index].current;
        interpolated[index].current = current;
        row->firstPull = false;
        row->awaitingPull = false;
        row->lastPulled = current;

        rigid_body &body = bodies[index];
        body.linearVelocity = jolt::from_jolt(joltBody->GetLinearVelocity());
        body.angularVelocity = jolt::from_jolt(joltBody->GetAngularVelocity());
        body.isSleeping = !awakeNow;
        mirror_pulled_fields(*row, body);

        locals[index].position = current.position;
        store_rotation(locals[index].rotation, current.rotation);
    }
}

void physics_world::state::pull_parented_rows() {
    refresh_row_lists();
    const JPH::BodyLockInterfaceNoLock &joltBodies = physicsSystem->GetBodyLockInterfaceNoLock();
    for (const u32 rowIndex : hierarchyRows) {
        body_record &row = records[rowIndex];
        if (row.is_free() || row.kind != record_kind::BODY || !row.hasParent
          || row.motion == motion_type::STATIC) {
            continue;
        }
        if (row.movesWithTransform) {
            // As in pull_chunk: only the velocity of its last move (#358).
            const JPH::Body *carried = joltBodies.TryGetBody(row.bodyId);
            const rigid_body *shownNow = carried != nullptr ? read_counting<rigid_body>(row.entity) : nullptr;
            if (shownNow != nullptr && carried_velocity_differs(*carried, *shownNow)) {
                rigid_body *shown = write<rigid_body>(row.entity);
                if (shown != nullptr) {
                    show_carried_velocity(*carried, *shown, row.mirror);
                }
            }
            continue;
        }
        const bool awakeNow = is_awake(row);
        if (!awakeNow && row.mirror.isSleeping && !row.firstPull && !row.awaitingPull) {
            continue;
        }
        const JPH::Body *joltBody = joltBodies.TryGetBody(row.bodyId);
        if (joltBody == nullptr) {
            continue;
        }
        // Null too for a rigid_body that a system switched off since the push: its entity stays where it is, and
        // the next push replaces the body.
        rigid_body *body = write_counting<rigid_body>(row.entity);
        if (body == nullptr || !world->has_raw(row.entity, ids.localTransform)) {
            continue;
        }
        math::transform current = {};
        current.position = jolt::from_jolt(joltBody->GetPosition());
        current.rotation = jolt::from_jolt(joltBody->GetRotation());
        current.scale = row.lastScale;

        scene::interpolated_transform *interpolated = write<scene::interpolated_transform>(row.entity);
        if (interpolated != nullptr) {
            interpolated->previous = (row.firstPull || !awakeNow) ? current : interpolated->current;
            interpolated->current = current;
        }
        row.firstPull = false;
        row.awaitingPull = false;
        row.lastPulled = current;

        body->linearVelocity = jolt::from_jolt(joltBody->GetLinearVelocity());
        body->angularVelocity = jolt::from_jolt(joltBody->GetAngularVelocity());
        body->isSleeping = !awakeNow;
        mirror_pulled_fields(row, *body);
        write_local_pose(row.entity, current);
    }
}

void physics_world::state::note_frozen_velocity(body_record &row) {
    const math::vec3 none = math::vec3(0.0f);
    if (row.mirror.linearVelocity == none && row.mirror.angularVelocity == none) {
        return;
    }
    row.mirror.linearVelocity = none;
    row.mirror.angularVelocity = none;
    if (!row.showsLostVelocity) {
        row.showsLostVelocity = true;
        frozenVelocities.push_back(row.entity);
    }
}

void physics_world::state::clear_frozen_velocities() {
    for (const ecs::entity target : frozenVelocities) {
        body_record *row = find_row(target);
        if (row == nullptr || !row->showsLostVelocity) {
            // The body is gone, or the entity has a new one that was not noted.
            continue;
        }
        row->showsLostVelocity = false;
        if (row->kind != record_kind::BODY || row->motion != motion_type::STATIC) {
            continue;
        }
        const math::vec3 none = math::vec3(0.0f);
        const rigid_body *shown = read_counting<rigid_body>(target);
        if (shown == nullptr || (shown->linearVelocity == none && shown->angularVelocity == none)) {
            // Nothing to take back: writing would only stamp the chunk.
            continue;
        }
        rigid_body *body = write<rigid_body>(target);
        if (body != nullptr) {
            body->linearVelocity = none;
            body->angularVelocity = none;
        }
    }
    frozenVelocities.clear();
}
}
