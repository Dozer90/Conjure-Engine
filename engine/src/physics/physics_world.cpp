#include "conjure/physics/physics_world.h"

#include "physics/jolt_conversions.h"
#include "physics/physics_world_internal.h"

#include "conjure/physics/components.h"
#include "conjure/physics/log_category.h"
#include "conjure/physics/physics_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/scene/components.h"
#include "conjure/scene/entity_label.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/BodyType.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <format>
#include <optional>
#include <utility>

namespace conjure::physics {

namespace {

    // What the job bridge is built with (code sweep F418).
    struct world_job_limits {
        u32 maxConcurrency = 1;   // the most jobs of a kind Jolt may build for one step, on any thread count
        u32 poolJobs = 0;         // the pool's first size
    };

    /// <summary>
    /// Fits the job settings to what one PhysicsSystem::Update can hold. It keeps every job it builds until
    /// it returns, and Jolt's own arrays end at jolt_job_system::MAX_JOBS. A maxJobs above that limit and a
    /// collisionSteps above jolt_job_system::MAX_COLLISION_STEPS are lowered to it, each with a WARN. Below
    /// that the steps stay as the game set them: with many steps on many threads Jolt is told to build fewer
    /// jobs of a kind instead, which changes how a step is split and not what it computes. That limit
    /// depends on the steps alone: 'threads' are the threads there are now, and they decide only the WARN
    /// and the pool's first size, which has room for every job an update builds on them, so that growing it
    /// inside a step stays a rare fallback.
    /// </summary>
    [[nodiscard]] world_job_limits fit_world_jobs_to_jolt(physics_settings &settings, u32 threads) {
        if (settings.maxJobs > jolt_job_system::MAX_JOBS) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "physics_settings::maxJobs {} is above Jolt's limit; {} is used",
              settings.maxJobs,
              jolt_job_system::MAX_JOBS
            );
            settings.maxJobs = jolt_job_system::MAX_JOBS;
        }
        if (settings.collisionSteps > jolt_job_system::MAX_COLLISION_STEPS) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "physics_settings::collisionSteps {} needs more jobs than one update can hold; {} is used",
              settings.collisionSteps,
              jolt_job_system::MAX_COLLISION_STEPS
            );
            settings.collisionSteps = jolt_job_system::MAX_COLLISION_STEPS;
        }
        world_job_limits limits = {};
        // Not the limit for the threads there are now: a job system may start its workers after the world is
        // built, and the bridge reports the smaller of this and the threads of the moment.
        limits.maxConcurrency =
          jolt_job_system::concurrency_for(settings.collisionSteps, jolt_job_system::MAX_CONCURRENCY);
        const u32 available = std::min(threads, jolt_job_system::MAX_CONCURRENCY);
        const u32 concurrency = std::min(available, limits.maxConcurrency);
        if (concurrency < available) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "physics_settings::collisionSteps {} on {} threads: a step is split into at most {} job(s) of a "
              "kind instead of {}, so that the jobs of one update fit Jolt's limit",
              settings.collisionSteps,
              threads,
              concurrency,
              available
            );
        }
        limits.poolJobs = std::max(settings.maxJobs, jolt_job_system::built_jobs(settings.collisionSteps, concurrency));
        return limits;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// physics_component_ids

bool physics_component_ids::is_complete() const noexcept {
    return rigidBody.is_valid() && box.is_valid() && sphere.is_valid() && capsule.is_valid() && convex.is_valid()
      && mesh.is_valid() && material.is_valid() && character.is_valid() && parent.is_valid()
      && localTransform.is_valid() && interpolatedTransform.is_valid() && disabled.is_valid() && inactive.is_valid()
      && jointId.is_valid() && platformId.is_valid();
}

bool physics_component_ids::is_collider(ecs::component_id id) const noexcept {
    return id == box || id == sphere || id == capsule || id == convex || id == mesh;
}

bool physics_component_ids::is_body_defining(ecs::component_id id) const noexcept {
    return id == rigidBody || id == character || is_collider(id);
}


/*===========================================================================*/
/*===========================================================================*/
// state

physics_world::state::state(const physics_settings &requested, core::jobs::job_system &engineJobs) :
    settings(requested),
    jobs(&engineJobs),
    ownerThread(std::this_thread::get_id()) {
    const core::result<void> valid = settings.validate();
    if (!valid.has_value()) {
        // The contract asks callers to validate first; clamping keeps the world usable (6).
        CONJURE_LOG_ERROR(
          LOG_PHYSICS,
          "physics_settings invalid ({}); defaults substituted",
          valid.get_error().to_string()
        );
        physics_settings fallback = {};
        fallback.layers = settings.layers.validate().has_value() ? settings.layers : physics_layer_table();
        settings = fallback;
    }
    gravity = settings.gravity;

    const world_job_limits jobLimits = fit_world_jobs_to_jolt(settings, jobs->worker_count() + 1);
    jobSystem.init(jobLimits.poolJobs, settings.maxBarriers, *jobs);
    jobSystem.set_max_concurrency(jobLimits.maxConcurrency);
    tempAllocator = std::make_unique<jolt_temp_allocator>(settings.tempAllocatorBytes);
    layerTables = std::make_unique<jolt::layer_tables>(settings.layers);
    physicsSystem = std::make_unique<JPH::PhysicsSystem>();
    physicsSystem->Init(
      settings.maxBodies,
      settings.numBodyMutexes,
      settings.maxBodyPairs,
      settings.maxContactConstraints,
      layerTables->broad_phase(),
      layerTables->object_vs_broad_phase(),
      layerTables->pair_filter()
    );
    physicsSystem->SetGravity(jolt::to_jolt(gravity));

    JPH::PhysicsSettings joltSettings = {};
    joltSettings.mDeterministicSimulation = settings.deterministic;
    joltSettings.mAllowSleeping = settings.allowSleeping;
    joltSettings.mTimeBeforeSleep = settings.timeBeforeSleepSeconds;
    joltSettings.mPointVelocitySleepThreshold = settings.pointVelocitySleepThreshold;
    joltSettings.mNumVelocitySteps = settings.numVelocitySteps;
    joltSettings.mNumPositionSteps = settings.numPositionSteps;
    joltSettings.mSpeculativeContactDistance = settings.speculativeContactDistance;
    joltSettings.mPenetrationSlop = settings.penetrationSlop;
    physicsSystem->SetPhysicsSettings(joltSettings);

    awake = std::make_unique<std::atomic<u8>[]>(settings.maxBodies);
    activation.bind(awake.get(), settings.maxBodies);
    const u32 removalCapacity = settings.allowSleeping ? settings.maxContactConstraints : 0u;
    contacts.init(
      jobSystem.contact_slot_count(),
      settings.maxContactEventsPerStep,
      settings.estimateContactImpulses,
      removalCapacity
    );
    contacts.bind_pairs(&activePairs);
    physicsSystem->SetContactListener(&contacts);
    physicsSystem->SetBodyActivationListener(&activation);

    // P15: every container is sized once; liveRowByEntityIndex is the exception (sized by entity index,
    // grown by claim_row: physics_world_internal.h).
    const usize initialRows = std::min<usize>(settings.maxBodies, ROW_BLOCK);
    records.reserve(initialRows);
    rowOfEntity.reserve(std::max<usize>(initialRows, 64));
    pendingCreate.reserve(initialRows);
    pendingScratch.reserve(initialRows);
    pendingRebuild.reserve(initialRows);
    commands.reserve(settings.maxQueuedCommands);
    commandsScratch.reserve(settings.maxQueuedCommands);
    kinematicMoves.reserve(settings.maxQueuedCommands);
    endedMoves.reserve(settings.maxQueuedCommands);
    frozenVelocities.reserve(initialRows);
    activateBatch.reserve(initialRows);
    sleepBatch.reserve(initialRows);
    supportChanges.reserve(initialRows);
    // At most one load per ended contact, even before duplicate wake IDs are removed (#361).
    wakeScratch.reserve(std::max<usize>(initialRows, removalCapacity));
    shapes.reserve(256);
    // The pairs whose ENTER was reported and whose EXIT is still owed (code sweep F063): the larger of the two
    // settings a project sizes its contacts by. maxContactEventsPerStep limits what one step reports, not
    // what is remembered. Neither is a bound on what Jolt tracks: its body pairs share one store with its
    // contact manifolds, so it holds pairs past maxBodyPairs without an error. A pair the table has no room
    // for waits, with a WARN.
    pairTableCapacity = std::max(settings.maxBodyPairs, settings.maxContactEventsPerStep);
    activePairs.reserve(pairTableCapacity);
    events.reserve(settings.maxContactEventsPerStep);
    stayEventIndices.reserve(settings.maxContactEventsPerStep);
    eventKeys.reserve(settings.maxContactEventsPerStep);
    eventScratch.reserve(settings.maxContactEventsPerStep);
    rawMerged.reserve(settings.maxContactEventsPerStep);
    sortKeys.reserve(settings.maxContactEventsPerStep);
    sortScratchKeys.reserve(settings.maxContactEventsPerStep);
    sortValues.reserve(settings.maxContactEventsPerStep);
    sortScratchValues.reserve(settings.maxContactEventsPerStep);
    pairScratch.reserve(pairTableCapacity);
    // Every pair of the table can end with the destruction of a body, and none of those exits may be lost.
    pendingExits.reserve(pairTableCapacity);
    pendingExitKeys.reserve(pairTableCapacity);
    destroyedBodies.reserve(initialRows);
    hierarchyRows.reserve(initialRows);
    characterRows.reserve(settings.maxCharacters);
}

physics_world::state::~state() {
    physicsSystem->SetContactListener(nullptr);
    physicsSystem->SetBodyActivationListener(nullptr);
    // Shapes die after the bodies that reference them; the Jolt system goes before the runtime guard.
    records.clear();
    shapes.clear();
    physicsSystem.reset();
    layerTables.reset();
    tempAllocator.reset();
}

bool physics_world::state::is_owner_thread() const noexcept {
    return std::this_thread::get_id() == ownerThread;
}

// A live row is found through the dense entity-index table (one load and the generation check the
// row's entity provides) rather than the hash map: the pull resolves every body this way each step.
// Pending markers have no row, so they are correctly absent here.

const body_record *physics_world::state::find_row(ecs::entity target) const noexcept {
    if (target.index >= liveRowByEntityIndex.size()) {
        return nullptr;
    }
    const u32 rowIndex = liveRowByEntityIndex[target.index];
    if (rowIndex == NO_ROW || records[rowIndex].entity != target) {
        return nullptr;
    }
    return &records[rowIndex];
}

body_record *physics_world::state::find_row(ecs::entity target) noexcept {
    if (target.index >= liveRowByEntityIndex.size()) {
        return nullptr;
    }
    const u32 rowIndex = liveRowByEntityIndex[target.index];
    if (rowIndex == NO_ROW || records[rowIndex].entity != target) {
        return nullptr;
    }
    return &records[rowIndex];
}

bool physics_world::state::is_pending(ecs::entity target) const noexcept {
    const auto found = rowOfEntity.find(target);
    return found != rowOfEntity.end() && (found->second == PENDING_ROW || found->second == PARKED_ROW);
}

body_record *physics_world::state::row_of_body(u32 bodyIdValue) noexcept {
    const JPH::BodyID bodyId(bodyIdValue);
    const u32 index = bodyId.GetIndex();
    if (index >= records.size()) {
        return nullptr;
    }
    body_record &row = records[index];
    if (row.is_free() || row.bodyId != bodyId) {
        return nullptr;
    }
    return &row;
}

const body_record *physics_world::state::row_of_body(u32 bodyIdValue) const noexcept {
    const JPH::BodyID bodyId(bodyIdValue);
    const u32 index = bodyId.GetIndex();
    if (index >= records.size()) {
        return nullptr;
    }
    const body_record &row = records[index];
    if (row.is_free() || row.bodyId != bodyId) {
        return nullptr;
    }
    return &row;
}

bool physics_world::state::is_awake(const body_record &row) const noexcept {
    const u32 index = row.bodyId.GetIndex();
    if (index >= settings.maxBodies) {
        return false;
    }
    return awake[index].load(std::memory_order_relaxed) != 0;
}

command_target physics_world::state::target_of_components(ecs::entity target) const noexcept {
    if (read_counting<character_controller>(target) != nullptr) {
        // The character wins over a rigid_body on the same entity (CONFLICTING_BODY_COMPONENTS).
        return command_target::CHARACTER;
    }
    const rigid_body *body = read_counting<rigid_body>(target);
    if (body == nullptr) {
        return command_target::STATIC_BODY;
    }
    switch (body->motionType) {
        case motion_type::DYNAMIC:
            return command_target::DYNAMIC_BODY;
        case motion_type::KINEMATIC:
            return has_flag(body->flags, rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM)
              ? command_target::KINEMATIC_BODY_FOLLOWING_TRANSFORM
              : command_target::KINEMATIC_BODY;
        case motion_type::STATIC:
            break;
    }
    return command_target::STATIC_BODY;
}

command_target physics_world::state::target_of_row(const body_record &row) noexcept {
    if (row.kind == record_kind::CHARACTER) {
        return command_target::CHARACTER;
    }
    switch (row.motion) {
        case motion_type::DYNAMIC:
            return command_target::DYNAMIC_BODY;
        case motion_type::KINEMATIC:
            return row.movesWithTransform
              ? command_target::KINEMATIC_BODY_FOLLOWING_TRANSFORM
              : command_target::KINEMATIC_BODY;
        case motion_type::STATIC:
            break;
    }
    return command_target::STATIC_BODY;
}

core::result<void> physics_world::state::check_command_target(const body_command &command) const {
    if (command.type == body_command::kind::SET_GRAVITY) {
        return core::result<void>::success();
    }
    // character_move keeps the code it always reported for a target that is not a character.
    const bool characterMove = command.type == body_command::kind::CHARACTER_MOVE;
    if (find_row(command.target) == nullptr) {
        if (is_pending(command.target)) {
            // No body yet, so no kind to refuse by: the push that creates it applies or drops the command.
            return core::result<void>::success();
        }
        if (characterMove) {
            return core::make_error(physics_error::NOT_A_CHARACTER, "entity {} has no character",
              scene::label_of(*world, command.target));
        }
        return core::make_error(physics_error::NO_BODY, "entity {} has no body",
          scene::label_of(*world, command.target));
    }
    const command_target kind = target_of_components(command.target);
    if (command_applies(command.type, kind)) {
        return core::result<void>::success();
    }
    if (characterMove) {
        return core::make_error(physics_error::NOT_A_CHARACTER, "entity {} is not a character",
          scene::label_of(*world, command.target));
    }
    return core::make_error(
      physics_error::WRONG_BODY_KIND,
      "{} does not apply to entity {}, which is {}",
      command_name(command),
      scene::label_of(*world, command.target),
      command_target_name(kind)
    );
}

core::result<void> physics_world::state::queue(body_command command) {
    if (!is_owner_thread()) {
        CONJURE_ASSERT(false, "physics_world: body commands are owner-thread only");
        return core::make_error(physics_error::WRONG_THREAD, "body commands are owner-thread only");
    }
    // A NaN or infinity reaching Jolt poisons the body (and, through contacts, its neighbours) for good.
    if (!is_finite(command.vectorA) || !is_finite(command.vectorB) || !is_finite(command.rotation)) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("non-finite value in a body command for entity {}", scene::label_of(*world, command.target))
        );
    }
    if (command.type == body_command::kind::TELEPORT || command.type == body_command::kind::MOVE_KINEMATIC) {
        const auto rotation = collider_rotation(command.rotation);
        if (!rotation) {
            return core::error(core::error_code::INVALID_ARGUMENT, "A body rotation must have a direction.");
        }
        command.rotation = *rotation;
    }
    const core::result<void> accepted = check_command_target(command);
    if (!accepted.has_value()) {
        return accepted;
    }
    if (commands.size() >= settings.maxQueuedCommands) {
        ++stats.droppedCommands;
        if (commandQueueWarnings.should_log()) {
            CONJURE_LOG_WARN(
              LOG_PHYSICS,
              "command queue full ({} commands); raise physics_settings::maxQueuedCommands",
              settings.maxQueuedCommands
            );
        }
        return core::make_error(physics_error::COMMAND_QUEUE_FULL, "{} commands queued", commands.size());
    }
    commands.push_back(command);
    return core::result<void>::success();
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

physics_world::physics_world(const physics_settings &settings, core::jobs::job_system &jobs) :
    mState(std::make_unique<state>(settings, jobs)) {}

physics_world::~physics_world() {
    if (mState->world != nullptr) {
        detach();
    } else if (mState->liveRows != 0) {
        // A query snapshot has bodies, but no scene to detach from.
        mState->destroy_all_bodies();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// ECS binding

core::result<void> physics_world::attach(ecs::world &target) {
    if (!mState->is_owner_thread()) {
        CONJURE_ASSERT(false, "physics_world::attach is owner-thread only");
        return core::make_error(physics_error::WRONG_THREAD, "attach is owner-thread only");
    }
    if (mState->world != nullptr) {
        return core::make_error(physics_error::ALREADY_ATTACHED, "physics_world is already attached");
    }
    const ecs::component_registry &registry = target.registry();
    physics_component_ids ids = {};
    ids.rigidBody = registry.id_of<rigid_body>();
    ids.box = registry.id_of<box_collider>();
    ids.sphere = registry.id_of<sphere_collider>();
    ids.capsule = registry.id_of<capsule_collider>();
    ids.convex = registry.id_of<convex_collider>();
    ids.mesh = registry.id_of<mesh_collider>();
    ids.material = registry.id_of<physics_material>();
    ids.character = registry.id_of<character_controller>();
    ids.parent = registry.id_of<scene::parent>();
    ids.localTransform = registry.id_of<scene::local_transform>();
    ids.interpolatedTransform = registry.id_of<scene::interpolated_transform>();
    ids.disabled = registry.id_of<scene::disabled>();
    ids.inactive = registry.id_of<scene::inactive>();
    ids.jointId = registry.id_of<joint>();
    ids.platformId = registry.id_of<moving_platform>();
    if (!ids.is_complete()) {
        return core::error(
          core::error_code::INVALID_STATE,
          "register the physics and scene components before physics_world::attach"
        );
    }

    mState->world = &target;
    mState->ids = ids;
    mState->ownDeferred = std::make_unique<ecs::command_buffer>(target);
    mState->sinceVersion = target.version();
    ecs::query_desc pullDesc = {};
    pullDesc.with.set(ids.rigidBody);
    pullDesc.with.set(ids.interpolatedTransform);
    pullDesc.with.set(ids.localTransform);
    mState->pullQuery.emplace(target, pullDesc);
    ecs::query_desc bodyDesc = {};
    bodyDesc.with.set(ids.rigidBody);
    bodyDesc.with.set(ids.localTransform);
    bodyDesc.changed.set(ids.rigidBody);
    bodyDesc.changed.set(ids.localTransform);
    mState->bodyChangeQuery.emplace(target, bodyDesc);
    ecs::query_desc characterDesc = {};
    characterDesc.with.set(ids.character);
    characterDesc.with.set(ids.localTransform);
    characterDesc.changed.set(ids.character);
    characterDesc.changed.set(ids.localTransform);
    characterDesc.changed.set(ids.material);
    mState->characterChangeQuery.emplace(target, characterDesc);
    const ecs::component_id colliderKinds[state::COLLIDER_KIND_COUNT] = {
        ids.box, ids.sphere, ids.capsule, ids.convex, ids.mesh
    };
    for (usize kind = 0; kind < state::COLLIDER_KIND_COUNT; ++kind) {
        ecs::query_desc colliderDesc = {};
        colliderDesc.with.set(colliderKinds[kind]);
        for (usize earlier = 0; earlier < kind; ++earlier) {
            colliderDesc.withoutEnabled.set(colliderKinds[earlier]);
        }
        for (const ecs::component_id collider : colliderKinds) {
            colliderDesc.changed.set(collider);
        }
        colliderDesc.changed.set(ids.material);
        colliderDesc.changed.set(ids.localTransform);
        // For the parked entities alone: a new motion type may let their colliders make a body (F061).
        colliderDesc.changed.set(ids.rigidBody);
        mState->colliderChangeQueries[kind].emplace(target, colliderDesc);
    }
    mState->install_observers();

    mState->queue_existing();
    return core::result<void>::success();
}

core::result<std::unique_ptr<const physics_world>> physics_world::query_snapshot() const {
    return query_snapshot(layers());
}

core::result<std::unique_ptr<const physics_world>> physics_world::query_snapshot(
  const physics_layer_table &queryLayers
) const {
    if (!mState->is_owner_thread()) {
        return core::make_error(physics_error::WRONG_THREAD, "query_snapshot is owner-thread only");
    }
    if (mState->world == nullptr) {
        return core::make_error(physics_error::NOT_ATTACHED, "attach before taking a query snapshot");
    }
    if (mState->busy.load(std::memory_order_acquire) || mState->world->is_locked()) {
        return core::make_error(physics_error::STEP_IN_PROGRESS, "cannot take a query snapshot during a step");
    }

    CONJURE_TRY(queryLayers.validate());

    // Borrow the scene only for the creation part of the first push. Keep the same handles and shape
    // policy, but never flush the interpolation writes or run commands queued for the real simulation.
    // Snapshots never step. Size the unused job pool for one substep so construction cannot repeat the
    // simulation's job-limit warning. Apply the query layers before resolving any body slots.
    auto settings = mState->settings;
    settings.layers = queryLayers;
    settings.collisionSteps = 1;
    auto snapshot = std::make_unique<physics_world>(settings, *mState->jobs);
    state &copy = *snapshot->mState;
    copy.settings.collisionSteps = mState->settings.collisionSteps;
    copy.queryOnly = true;
    copy.world = mState->world;
    copy.ids = mState->ids;
    ecs::command_buffer discarded(*copy.world);
    copy.queue_existing();
    if (!copy.changedChildren.empty()) {
        copy.resolve_children(discarded, copy.world->version());
    }
    copy.flush_pending_creates(discarded);
    discarded.clear();
    copy.folderLinks.reset();
    copy.world = nullptr;
    return std::unique_ptr<const physics_world>(std::move(snapshot));
}

void physics_world::state::queue_existing() {
    for (ecs::archetype *archetype : world->archetypes()) {
        const ecs::component_mask &mask = archetype->active_mask();
        if (!queryOnly && (mask.test(ids.jointId) || mask.test(ids.platformId))) {
            for (u32 chunk = 0; chunk < archetype->chunk_count(); ++chunk) {
                for (const auto holder : archetype->chunk_entities(chunk)) {
                    if (mask.test(ids.jointId)) {
                        track_joint(holder);
                    }
                    if (mask.test(ids.platformId)) {
                        track_platform(holder, true);
                    }
                }
            }
        }
        const bool defining = mask.test(ids.rigidBody) || mask.test(ids.character) || mask.test(ids.box)
          || mask.test(ids.sphere) || mask.test(ids.capsule) || mask.test(ids.convex) || mask.test(ids.mesh);
        if (!defining) {
            continue;
        }
        for (u32 chunk = 0; chunk < archetype->chunk_count(); ++chunk) {
            for (const ecs::entity entity : archetype->chunk_entities(chunk)) {
                if (mask.test(ids.parent)) {
                    track_child(entity, ids.parent);
                }
                if (!mask.test(ids.disabled) && !mask.test(ids.inactive)) {
                    mark_pending_create(entity);
                }
            }
        }
    }
}

void physics_world::detach() {
    if (mState->world == nullptr) {
        return;
    }
    CONJURE_ASSERT(mState->is_owner_thread(), "physics_world::detach is owner-thread only");
    mState->remove_observers();
    // Leftovers of a push that ran while the world was locked are discarded first: an add queued there
    // would otherwise bring back the component the removals below take away (remove_interpolated skips an
    // entity that does not hold it yet).
    mState->ownDeferred->clear();
    mState->queue_interpolated_removals(*mState->ownDeferred);
    for (auto &link : mState->joints) {
        mState->disconnect_joint(link, false);
    }
    mState->joints.clear();
    mState->platforms.clear();
    mState->platformLoads.clear();
    mState->nestedLoads.clear();
    mState->platformOrder.clear();
    mState->riderSlots.clear();
    mState->folderLinks.reset();
    mState->partChanges.reset();
    mState->changedChildren.clear();
    mState->emptyGroups.clear();
    mState->invalidPlacements.clear();
    mState->waitingOwners.clear();
    mState->waitingParts.clear();
    mState->waitingSensors.clear();
    mState->folderPaths.clear();
    mState->childColliders.clear();
    mState->retiredGroups.clear();
    mState->sensorsByOwner.clear();
    mState->compounds.clear();
    mState->oneWay.purge_ignored(nullptr);
    mState->connections = nullptr;
    mState->destroy_all_bodies();
    if (!mState->ownDeferred->empty()) {
        if (mState->world->is_locked()) {
            CONJURE_ASSERT(false, "physics_world::detach while the ECS world is locked; interpolated_transform kept");
        } else {
            // The observers are gone, so the flush does not call back into physics.
            const ecs::flush_report report = mState->world->flush(*mState->ownDeferred);
            CONJURE_UNUSED(report);
        }
    }
    mState->ownDeferred->clear();
    mState->ownDeferred.reset();
    mState->world = nullptr;
    mState->contactPhase = contact_phase::IDLE;
    mState->events.clear();
    mState->eventKeys.clear();
    mState->pendingExits.clear();
    mState->pendingExitKeys.clear();
    mState->destroyedBodies.clear();
    mState->pullQuery.reset();
    mState->bodyChangeQuery.reset();
    mState->characterChangeQuery.reset();
    for (std::optional<ecs::query> &colliderChanges : mState->colliderChangeQueries) {
        colliderChanges.reset();
    }
    mState->commands.clear();
    mState->kinematicMoves.clear();
    mState->endedMoves.clear();
    mState->frozenVelocities.clear();
    mState->toldOff.clear();
}

core::result<void> physics_world::replace_layers(const physics_layer_table &layers, f32 fixedDeltaTime) {
    if (!mState->is_owner_thread()) {
        return core::make_error(physics_error::WRONG_THREAD, "replace_layers is owner-thread only");
    }
    if (mState->world == nullptr) {
        return core::make_error(physics_error::NOT_ATTACHED, "attach the world before replacing its layers");
    }
    if (mState->busy.load(std::memory_order_acquire) || mState->world->is_locked()) {
        return core::make_error(physics_error::STEP_IN_PROGRESS, "cannot replace layers during a step");
    }
    const auto &previous = mState->settings.layers;
    if (previous == layers) {
        return {};
    }
    CONJURE_TRY(layers.validate());
    // Recheck the rows whose supports could have changed, including a removed layer falling back to zero.
    const auto resolve = [](const physics_layer_table &table, u8 slot) -> u8 {
        return table.name(slot).is_null() ? 0 : slot;
    };
    auto affected = physics_layer_mask::none();
    bool rebuild = false;
    for (u8 a = 0; a < MAX_PHYSICS_LAYERS; ++a) {
        const u8 before = resolve(previous, a);
        const u8 after = resolve(layers, a);
        rebuild = rebuild || before != after;
        for (u8 b = 0; b < MAX_PHYSICS_LAYERS; ++b) {
            if (previous.collides(before, resolve(previous, b)) != layers.collides(after, resolve(layers, b))) {
                affected = affected.with(after);
                break;
            }
        }
    }
    if (!rebuild && affected.bits == 0) {
        mState->settings.layers = layers;
        return {};
    }
    // Jolt keeps references to its filters. Prepare a new state before retiring the old one. The scheduler,
    // asset listener and script bindings all retain the same physics_world address.
    physics_settings next = mState->settings;
    next.gravity = mState->gravity;
    next.layers = layers;
    physics_world replacement(next, *mState->jobs);
    CONJURE_TRY(replacement.attach(*mState->world));
    detach();
    mState.swap(replacement.mState);
    push_transforms(fixedDeltaTime);
    mState->wake_dynamic_bodies(affected);
    return {};
}

bool physics_world::is_attached() const noexcept {
    return mState->world != nullptr;
}


/*===========================================================================*/
/*===========================================================================*/
// Queued body API

bool physics_world::has_body(ecs::entity target) const noexcept {
    return mState->find_row(target) != nullptr;
}

bool physics_world::first_dropped_request(ecs::entity target, switched_off_part part) {
    if (mState->world == nullptr) {
        // Nothing would hear that the part is on again.
        return true;
    }
    const u32 bit = 1u << static_cast<u32>(part);
    u32 &told = mState->toldOff[target];
    const bool first = (told & bit) == 0;
    told |= bit;
    return first;
}

core::result<void> physics_world::add_force(ecs::entity target, const math::vec3 &force) {
    body_command command = {};
    command.type = body_command::kind::ADD_FORCE;
    command.target = target;
    command.vectorA = force;
    return mState->queue(command);
}

core::result<void> physics_world::add_force_at(ecs::entity target, const math::vec3 &force, const math::vec3 &point) {
    body_command command = {};
    command.type = body_command::kind::ADD_FORCE_AT;
    command.target = target;
    command.vectorA = force;
    command.vectorB = point;
    return mState->queue(command);
}

core::result<void> physics_world::add_impulse(ecs::entity target, const math::vec3 &impulse) {
    body_command command = {};
    command.type = body_command::kind::ADD_IMPULSE;
    command.target = target;
    command.vectorA = impulse;
    return mState->queue(command);
}

core::result<void> physics_world::add_impulse_at(
  ecs::entity target,
  const math::vec3 &impulse,
  const math::vec3 &point
) {
    body_command command = {};
    command.type = body_command::kind::ADD_IMPULSE_AT;
    command.target = target;
    command.vectorA = impulse;
    command.vectorB = point;
    return mState->queue(command);
}

core::result<void> physics_world::add_acceleration(
  ecs::entity target,
  const math::vec3 &acceleration,
  std::optional<math::vec3> point
) {
    return mState->queue({
        .type = point.has_value() ? body_command::kind::ADD_FORCE_AT : body_command::kind::ADD_FORCE,
        .scaleByMass = true,
        .target = target,
        .vectorA = acceleration,
        .vectorB = point.value_or(math::vec3(0.0f))
    });
}

core::result<void> physics_world::add_velocity_change(
  ecs::entity target,
  const math::vec3 &velocityChange,
  std::optional<math::vec3> point
) {
    return mState->queue({
        .type = point.has_value() ? body_command::kind::ADD_IMPULSE_AT : body_command::kind::ADD_IMPULSE,
        .scaleByMass = true,
        .target = target,
        .vectorA = velocityChange,
        .vectorB = point.value_or(math::vec3(0.0f))
    });
}

core::result<void> physics_world::add_torque(ecs::entity target, const math::vec3 &torque) {
    body_command command = {};
    command.type = body_command::kind::ADD_TORQUE;
    command.target = target;
    command.vectorA = torque;
    return mState->queue(command);
}

core::result<void> physics_world::add_angular_impulse(ecs::entity target, const math::vec3 &impulse) {
    body_command command = {};
    command.type = body_command::kind::ADD_ANGULAR_IMPULSE;
    command.target = target;
    command.vectorA = impulse;
    return mState->queue(command);
}

core::result<void> physics_world::set_linear_velocity(ecs::entity target, const math::vec3 &velocity) {
    body_command command = {};
    command.type = body_command::kind::SET_LINEAR_VELOCITY;
    command.target = target;
    command.vectorA = velocity;
    return mState->queue(command);
}

core::result<void> physics_world::set_angular_velocity(ecs::entity target, const math::vec3 &velocity) {
    body_command command = {};
    command.type = body_command::kind::SET_ANGULAR_VELOCITY;
    command.target = target;
    command.vectorA = velocity;
    return mState->queue(command);
}

core::result<void> physics_world::teleport(ecs::entity target, const math::transform &pose) {
    body_command command = {};
    command.type = body_command::kind::TELEPORT;
    command.target = target;
    command.vectorA = pose.position;
    command.rotation = pose.rotation;
    return mState->queue(command);
}

core::result<void> physics_world::move_kinematic(ecs::entity target, const math::transform &pose) {
    body_command command = {};
    command.type = body_command::kind::MOVE_KINEMATIC;
    command.target = target;
    command.vectorA = pose.position;
    command.rotation = pose.rotation;
    return mState->queue(command);
}

core::result<void> physics_world::set_gravity(const math::vec3 &value) {
    // A finite gravity past the bound would still reach PhysicsSystem::SetGravity (code sweep G1-2); a NaN is
    // left to queue(), which refuses every non-finite command value. A call off the owner thread goes straight to
    // queue(), so its thread check answers first, as for every other command.
    const f32 magnitude = glm::length(value);
    if (mState->is_owner_thread() && magnitude > MAX_GRAVITY_MAGNITUDE) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("a gravity of {} m/s^2 is longer than the {} m/s^2 bound", magnitude, MAX_GRAVITY_MAGNITUDE)
        );
    }
    body_command command = {};
    command.type = body_command::kind::SET_GRAVITY;
    command.vectorA = value;
    return mState->queue(command);
}

math::vec3 physics_world::gravity() const noexcept {
    return mState->gravity;
}

core::result<void> physics_world::wake(ecs::entity target) {
    body_command command = {};
    command.type = body_command::kind::ACTIVATE;
    command.target = target;
    return mState->queue(command);
}

core::result<void> physics_world::sleep(ecs::entity target) {
    body_command command = {};
    command.type = body_command::kind::DEACTIVATE;
    command.target = target;
    return mState->queue(command);
}

bool physics_world::is_sleeping(ecs::entity target) const noexcept {
    const body_record *row = mState->find_row(target);
    if (row == nullptr) {
        return false;
    }
    // A static body is never awake, also the static trigger that Jolt keeps as an active sensor (F408).
    return row->motion == motion_type::STATIC || !mState->is_awake(*row);
}

core::result<void> physics_world::character_move(ecs::entity target, const math::vec3 &velocity) {
    body_command command = {};
    command.type = body_command::kind::CHARACTER_MOVE;
    command.target = target;
    command.vectorA = velocity;
    return mState->queue(command);
}

std::optional<ground_state> physics_world::character_ground(ecs::entity target) const noexcept {
    const body_record *row = mState->find_row(target);
    if (row == nullptr || row->kind != record_kind::CHARACTER || row->character == nullptr) {
        return std::nullopt;
    }
    switch (row->character->GetGroundState()) {
        case JPH::CharacterBase::EGroundState::OnGround:
            return ground_state::ON_GROUND;
        case JPH::CharacterBase::EGroundState::OnSteepGround:
            return ground_state::ON_STEEP_GROUND;
        case JPH::CharacterBase::EGroundState::NotSupported:
            return ground_state::NOT_SUPPORTED;
        case JPH::CharacterBase::EGroundState::InAir:
            return ground_state::IN_AIR;
    }
    return ground_state::IN_AIR;
}


/*===========================================================================*/
/*===========================================================================*/
// Assets, shapes, introspection

void physics_world::on_asset_reloaded(assets::asset_id id, std::optional<u32> version) {
    if (id.is_null()) {
        return;
    }
    for (const body_record &row : mState->records) {
        if (row.is_free()) {
            continue;
        }
        if (row.sources.needs_rebuild(id, version)) {
            const auto group = mState->compounds.find(row.entity.to_u64());
            if (group != mState->compounds.end()) {
                group->second.geometry.valid = false;
            }
            mState->mark_rebuild(row.entity, record_dirty_flags::SHAPE);
        }
    }
    // A parked owner can be waiting for any child's hull or mesh (code sweep F061).
    for (auto &entry : mState->childColliders) {
        auto &child = entry.second;
        if (child.plan.joined && child.sources.needs_rebuild(id, version)) {
            child.geometry.valid = false;
            mState->change_owner(child.plan.owner);
        }
    }
    // mark_pending_create takes entries out of 'parked', so the entities are gathered first.
    mState->pendingScratch.clear();
    for (const auto &entry : mState->parked) {
        if (entry.second.sources.needs_rebuild(id, version)) {
            const auto group = mState->compounds.find(entry.first.to_u64());
            if (group != mState->compounds.end()) {
                group->second.geometry.valid = false;
            }
            mState->pendingScratch.push_back(entry.first);
        }
    }
    for (const ecs::entity target : mState->pendingScratch) {
        mState->mark_pending_create(target);
    }
    mState->pendingScratch.clear();
}

void physics_world::collect_shapes() {
    mState->shapes.collect();
}

const physics_settings &physics_world::settings() const noexcept {
    return mState->settings;
}

const physics_layer_table &physics_world::layers() const noexcept {
    return mState->settings.layers;
}

physics_stats physics_world::stats() const noexcept {
    physics_stats snapshot = mState->stats;
    // The flush counts the entities it tried and left waiting; the parked ones are not in its list.
    snapshot.bodiesWithoutShape += static_cast<u32>(mState->parked.size());
    snapshot.bodies = body_count();
    snapshot.activeBodies = active_body_count();
    snapshot.characters = mState->characterCount;
    snapshot.shapeCacheEntries = mState->shapes.size();
    snapshot.jobPoolGrowths = mState->jobSystem.pool_growths();
    return snapshot;
}

u32 physics_world::body_count() const noexcept {
    return mState->liveRows;
}

u32 physics_world::active_body_count() const noexcept {
    // Jolt counts the static triggers too: each is an active kinematic sensor there (code sweep F408).
    const u32 active = mState->physicsSystem->GetNumActiveBodies(JPH::EBodyType::RigidBody);
    return active > mState->staticSensors ? active - mState->staticSensors : 0;
}

std::optional<math::transform> physics_world::body_pose(ecs::entity target) const noexcept {
    // The busy check comes first: the row tables may be changing while a push, step or pull runs.
    if (mState->busy.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const body_record *row = mState->find_row(target);
    if (row == nullptr) {
        return std::nullopt;
    }
    if (row->kind == record_kind::CHARACTER && row->character != nullptr) {
        return jolt::to_transform(row->character->GetPosition(), row->character->GetRotation());
    }
    JPH::RVec3 position = {};
    JPH::Quat rotation = {};
    mState->physicsSystem->GetBodyInterface().GetPositionAndRotation(row->bodyId, position, rotation);
    return jolt::to_transform(position, rotation);
}

math::aabb physics_world::bounds() const noexcept {
    if (body_count() == 0) {
        return math::aabb();
    }
    return jolt::from_jolt(mState->physicsSystem->GetBounds());
}

core::result<void> physics_world::validate() const {
    const state &s = *mState;
    u32 rows = 0;
    u32 staticTriggers = 0;
    for (usize index = 0; index < s.records.size(); ++index) {
        const body_record &row = s.records[index];
        if (row.is_free()) {
            continue;
        }
        ++rows;
        if (row.bodyId.GetIndex() != index) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("row {} holds body index {}", index, row.bodyId.GetIndex())
            );
        }
        if (s.world != nullptr && !s.world->is_alive(row.entity)) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("row {} refers to dead entity {}", index, row.entity)
            );
        }
        const auto mapped = s.rowOfEntity.find(row.entity);
        if (mapped == s.rowOfEntity.end() || mapped->second != index) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("entity {} does not map back to row {}", row.entity, index)
            );
        }
        if (s.find_row(row.entity) != &row) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("entity {} is not indexed to row {} by entity index", row.entity, index)
            );
        }
        const JPH::BodyLockRead lock(s.physicsSystem->GetBodyLockInterface(), row.bodyId);
        if (!lock.Succeeded()) {
            return core::error(core::error_code::INVALID_STATE, std::format("row {} has no Jolt body", index));
        }
        if (lock.GetBody().GetUserData() != row.entity.to_u64()) {
            return core::error(core::error_code::INVALID_STATE, std::format("body {} carries another entity", index));
        }
        if (row.layer >= s.settings.layers.count()) {
            return core::make_error(physics_error::UNKNOWN_LAYER, "row {} is on layer {}", index, row.layer);
        }
        // A static trigger is an active kinematic sensor in Jolt (code sweep F408); no other row is marked.
        const bool staticTrigger = row.kind == record_kind::BODY && row.motion == motion_type::STATIC && row.isTrigger;
        if (row.staticSensor != staticTrigger) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("row {} is marked as a static trigger wrongly", index)
            );
        }
        if (staticTrigger) {
            ++staticTriggers;
            const JPH::Body &joltBody = lock.GetBody();
            if (!joltBody.IsKinematic() || !joltBody.IsSensor() || !joltBody.IsActive()) {
                return core::error(
                  core::error_code::INVALID_STATE,
                  std::format("the static trigger of row {} is not an active kinematic sensor", index)
                );
            }
        }
        if (s.world != nullptr && row.kind == record_kind::BODY) {
            const rigid_body *body = s.read_counting<rigid_body>(row.entity);
            if (body != nullptr && body->layer >= s.settings.layers.count()) {
                return core::make_error(
                  physics_error::UNKNOWN_LAYER,
                  "entity {} names layer {}",
                  row.entity,
                  body->layer
                );
            }
        }
    }
    u32 parkedMarkers = 0;
    for (const auto &entry : s.rowOfEntity) {
        if (entry.second == state::PARKED_ROW) {
            ++parkedMarkers;
            if (!s.parked.contains(entry.first)) {
                return core::error(
                  core::error_code::INVALID_STATE,
                  std::format("entity {} is marked as parked without a record of why", entry.first)
                );
            }
        }
        if (state::is_marker(entry.second)) {
            continue;
        }
        if (entry.second >= s.records.size() || s.records[entry.second].is_free()) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("entity {} maps to a free row", entry.first)
            );
        }
    }
    if (parkedMarkers != s.parked.size()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} entities are marked as parked, {} have a record of why", parkedMarkers, s.parked.size())
        );
    }
    u32 indexedRows = 0;
    for (usize entityIndex = 0; entityIndex < s.liveRowByEntityIndex.size(); ++entityIndex) {
        const u32 rowIndex = s.liveRowByEntityIndex[entityIndex];
        if (rowIndex == state::NO_ROW) {
            continue;
        }
        ++indexedRows;
        if (rowIndex >= s.records.size() || s.records[rowIndex].is_free()
          || s.records[rowIndex].entity.index != entityIndex) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("entity index {} is indexed to row {}, which does not hold it", entityIndex, rowIndex)
            );
        }
    }
    if (indexedRows != rows) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} rows but {} entity indices point at a row", rows, indexedRows)
        );
    }
    if (rows != s.physicsSystem->GetNumBodies()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} rows but Jolt holds {} bodies", rows, s.physicsSystem->GetNumBodies())
        );
    }
    if (rows != s.liveRows) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} rows but the live row counter says {}", rows, s.liveRows)
        );
    }
    if (staticTriggers != s.staticSensors) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} static triggers but their counter says {}", staticTriggers, s.staticSensors)
        );
    }
    if (s.activePairs.size() > s.pairTableCapacity) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("{} contact pairs in a table sized for {}", s.activePairs.size(), s.pairTableCapacity)
        );
    }
    // Each pair counts once for each of its bodies that has a row (code sweep F416). A body without a row
    // was destroyed, and is then noted until flush_destroyed_pairs ends its pairs.
    std::vector<u32> pairsOfRow(s.records.size(), 0);
    for (const auto &pair : s.activePairs) {
        for (const u32 body : {static_cast<u32>(pair.first >> 32), static_cast<u32>(pair.first & 0xFFFFFFFFu)}) {
            const body_record *row = s.row_of_body(body);
            if (row != nullptr) {
                ++pairsOfRow[static_cast<usize>(row - s.records.data())];
                continue;
            }
            const bool noted = std::any_of(
              s.destroyedBodies.begin(),
              s.destroyedBodies.end(),
              [body](const destroyed_body &gone) { return gone.body == body; }
            );
            if (!noted) {
                return core::error(core::error_code::INVALID_STATE, "a contact pair references a free row");
            }
        }
    }
    // The row lists (code sweep F417): unless they wait for a rebuild, they hold exactly the rows their
    // passes act on, in row order.
    if (!s.rowListsStale) {
        usize hierarchy = 0;
        usize characters = 0;
        for (usize index = 0; index < s.records.size(); ++index) {
            const body_record &row = s.records[index];
            if (state::follows_hierarchy(row)) {
                if (hierarchy >= s.hierarchyRows.size() || s.hierarchyRows[hierarchy] != index) {
                    return core::error(
                      core::error_code::INVALID_STATE,
                      std::format("row {} follows a transform but is not in the hierarchy row list", index)
                    );
                }
                ++hierarchy;
            }
            if (state::is_character_row(row)) {
                if (characters >= s.characterRows.size() || s.characterRows[characters] != index) {
                    return core::error(
                      core::error_code::INVALID_STATE,
                      std::format("row {} is a character but is not in the character row list", index)
                    );
                }
                ++characters;
            }
        }
        if (hierarchy != s.hierarchyRows.size() || characters != s.characterRows.size()) {
            return core::error(core::error_code::INVALID_STATE, "a row list holds a row that does not belong in it");
        }
    }
    for (usize index = 0; index < s.records.size(); ++index) {
        const body_record &row = s.records[index];
        if (!row.is_free() && row.activePairCount != pairsOfRow[index]) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format(
                "row {} counts {} contact pairs but the table holds {}",
                index,
                row.activePairCount,
                pairsOfRow[index]
              )
            );
        }
    }
    if (!s.shapes.validate()) {
        return core::error(core::error_code::INVALID_STATE, "a cached shape is unreferenced");
    }
    return core::result<void>::success();
}
}
