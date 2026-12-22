#pragma once

#include "conjure/physics/physics_layers.h"

#include "conjure/core/api.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

// World construction parameters (docs/design/14_physics.md 2.1). Everything a physics_world sizes at
// construction (P15) lives here; the engine's physics_subsystem fills it with from_json() from the raw
// project.json "physics" section (snake_case keys) and "extensions.physics_layers" (R53).

namespace conjure::physics {

    /// <summary>
    /// The largest gravity magnitude a world accepts, in m/s^2 (about 100 g): physics_settings::validate rejects a
    /// larger settings.gravity (so does a project.json "physics.gravity"), and physics_world::set_gravity (C#
    /// Physics.Gravity) refuses one with INVALID_ARGUMENT and keeps the gravity it had. Far above what a game
    /// needs and far below the magnitudes that abort Jolt's solver (code sweep G1-2).
    /// </summary>
    inline constexpr f32 MAX_GRAVITY_MAGNITUDE = 1000.0f;

    struct CONJURE_API physics_settings {
        math::vec3 gravity = math::vec3(0.0f, -9.81f, 0.0f);
        u32 maxBodies = 65536;                  // JPH::PhysicsSystem::Init inMaxBodies; also sizes the record table
        u32 numBodyMutexes = 0;                 // 0 = Jolt default
        // 4 .. 1 << 24. Sizes Jolt's body pair cache, which shares its memory with the contact manifolds
        // (maxContactConstraints): Jolt holds more pairs than this while that memory lasts and reports
        // BodyPairCacheFull only when it is used up. The pairs in contact whose ENTER and EXIT are tracked
        // number at most the larger of this and maxContactEventsPerStep.
        u32 maxBodyPairs = 65536;
        u32 maxContactConstraints = 16384;      // 4 .. 1 << 24; a step past it reports ContactConstraintsFull
        // PhysicsSystem::Update inCollisionSteps. One update holds every job of all its steps at once, and
        // Jolt has room for 2048. From 4 steps on, a machine with many threads therefore splits a step into
        // fewer jobs of a kind (4 steps: 31 at most, 8: 15, 16: 7), with a WARN when the world is built; the
        // result of the step does not change. Above 53 steps the world uses 53, with a WARN.
        u32 collisionSteps = 1;
        // The scratch block one step works in. A step that needs more takes the rest from the heap, slower
        // and with a WARN (physics_stats::tempAllocatorOverflows); how much a step needs grows with
        // maxContactConstraints and with the bodies that are awake.
        usize tempAllocatorBytes = 32 * MIB;
        // The Jolt jobs that can be alive at once: a power of two of at least 64. Jolt's own limit is 2048,
        // and above it the world uses 2048, with a WARN. The world starts its pool larger than this when
        // collisionSteps and the worker count build more jobs in one update (about eight for each thread and
        // step). A step that still needs more doubles the pool, slower and with a WARN
        // (physics_stats::jobPoolGrowths), up to Jolt's limit. Half of that limit is kept for the jobs Jolt
        // creates while a step runs, whose number depends on the scene; a step that needs more than 2048 jobs
        // at once stops the process.
        u32 maxJobs = 2048;
        u32 maxBarriers = 8;                    // JPH::JobSystemWithBarrier::Init
        // The most contact events one step reports. A step with more drops STAY events first, and an ENTER or
        // an EXIT that still finds no room waits for a later step. While it waits, a contact can go unreported:
        // one that ends, or whose body is destroyed, before its ENTER was reported gets no event at all, and a
        // pair that parts and touches again before its EXIT was reported counts as one contact. A late ENTER
        // has impulse 0, or only that of a part that touched in the step it is reported in.
        // physics_stats::droppedContactEvents counts what a step left out. Each of the worker_count() + 1 slot
        // buffers can hold this many raw records.
        u32 maxContactEventsPerStep = 16384;
        u32 maxQueuedCommands = 8192;           // P9 command queue
        u32 maxCharacters = 256;                // at least 1
        bool deterministic = true;              // PhysicsSettings::mDeterministicSimulation
        bool allowSleeping = true;
        f32 timeBeforeSleepSeconds = 0.5f;
        f32 pointVelocitySleepThreshold = 0.03f;
        u32 numVelocitySteps = 10;
        u32 numPositionSteps = 2;
        f32 speculativeContactDistance = 0.02f;
        // PhysicsSettings::mPenetrationSlop; Jolt's 0.02 leaves bodies resting 1.5 cm deep
        f32 penetrationSlop = 0.005f;
        bool estimateContactImpulses = true;    // JPH::EstimateCollisionResponse on ENTER events
        physics_layer_table layers = {};        // one layer "default" unless project.json says otherwise

        /// <summary>
        /// Rejects maxBodies == 0 or above 1 &lt;&lt; 23, a maxBodyPairs or maxContactConstraints below 4
        /// or above 1 &lt;&lt; 24, collisionSteps == 0, tempAllocatorBytes below 1 MiB, a maxJobs below 64
        /// or not a power of two, maxBarriers == 0, maxContactEventsPerStep == 0, maxQueuedCommands == 0,
        /// maxCharacters == 0, numVelocitySteps == 0, numPositionSteps == 0, a negative
        /// timeBeforeSleepSeconds, pointVelocitySleepThreshold, speculativeContactDistance or
        /// penetrationSlop, a non-finite gravity or one longer than MAX_GRAVITY_MAGNITUDE, and whatever
        /// layers.validate() rejects. The
        /// INVALID_SETTINGS message names the field.
        /// </summary>
        [[nodiscard]] core::result<void> validate() const;

        /// <summary>
        /// Reads the project.json "physics" object (snake_case keys matching the fields above; "enabled"
        /// is the engine's and is ignored; unknown keys log one WARN each) and the
        /// "extensions.physics_layers" object (an invalid or missing value keeps the default table).
        /// Fails with INVALID_SETTINGS for a value of the wrong type and with the layer errors of
        /// physics_layer_table::from_json. The result is not validated; call validate().
        /// </summary>
        [[nodiscard]] static core::result<physics_settings> from_json(
          const core::json::value &physicsSection,
          const core::json::value &layersSection
        );
    };
}
