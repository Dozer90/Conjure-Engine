# 14 - Physics module design

Status: **binding** (owner: lead architect). Module `conjure::physics` (wave 3b), static library `conjure_physics`.
Headers in `engine/include/conjure/physics/`, sources in `engine/src/physics/`, tests in `tests/physics/`.
Public link dependencies: `conjure::core`, `conjure::ecs`, `conjure::scene`, `conjure::assets`. Private: Jolt Physics
(`conjure::thirdparty::jolt`, pinned to the 5.3 line in `third_party/CMakeLists.txt`). No Jolt header is reachable
from a public header (CONVENTIONS 2).

This note expands `ARCHITECTURE.md` 4.5 into an implementable design and supersedes it where more specific. It is
reconciled with `09_cross_area_resolutions.md` (R1, R2, R3, R6, R7, R25, R30, R31), `06_engine_loop.md` 2.3 / 3.1 /
3.2 / 8, `03_scripting.md` 3.5, `04_editor.md` 8, `08_testing.md` 5.2 / 7.1 and `10_core.md`. Jolt names are those
of the Jolt 5.3 headers.

---

## 1. Overview and decisions

| Id | Decision | Rationale |
|---|---|---|
| P1 | **Jolt is fully encapsulated in `physics_world`.** One `JPH::PhysicsSystem` per `physics_world`; `physics_world(const physics_settings &, core::jobs::job_system &)` never fails (settings are validated beforehand with `physics_settings::validate()`); `attach(ecs::world &)` installs the ECS observers. | The engine, editor, bindings and tests program against plain structs and `ecs::entity`; Jolt can be upgraded or swapped without touching a public header. |
| P2 | **Jolt jobs run on `core::jobs`.** `jolt_job_system : JPH::JobSystemWithBarrier` with `GetMaxConcurrency() = worker_count() + 1`, a fixed-size job pool, `QueueJob` -> `job_system::schedule`. With 0 workers every Jolt job executes inline inside `QueueJob`, exactly like Jolt's own `JobSystemSingleThreaded`. Amended 2026-12-22 (#298): `QueueJob` pushes to a fixed ring that the helper ranges of `parallel_for_slots` drain while the caller runs the step (3.6); the adapter no longer calls `job_system::schedule`. Amended 2026-12-23 (code sweep F418): the job pool is the adapter's own blocks of slots with a free list, and it grows inside a step (P15). `GetMaxConcurrency()` reports the smaller of `worker_count() + 1` and the world's limit: the most jobs of a kind whose `jolt_job_system::built_jobs()` for `collisionSteps` stay within `BUILT_JOBS_LIMIT` (1,024, half of Jolt's `cMaxPhysicsJobs`), because `PhysicsSystem::Update` holds every job it builds before the step runs until it returns. Up to 3 collision steps that limit is 32, the most Jolt uses; from 4 on a step is split into fewer jobs of a kind (4 steps: 31, 8: 15, 16: 7), with a WARN when the world is built on more threads than fit, and the result is the same bit for bit. The limit depends on the steps alone, so workers that start after the world was built are used. | One thread pool per process (ARCHITECTURE 3); headless tests and the engine share the same code path (C7). |
| P3 | **Jolt memory goes through `core::memory`.** `JPH::Allocate/Reallocate/Free/AlignedAllocate/AlignedFree` are set to hooks that call `core::memory::tracked_allocate/tracked_free` with a 16-byte size header, so every Jolt allocation bumps `allocation_counters()` and is visible to `conjure::testing::allocation_scope` and `memory_guard`. | The allocation gates of `08_testing.md` 7.1 must see Jolt. `JPH_DISABLE_CUSTOM_ALLOCATOR` is never defined. |
| P4 | **Process-wide Jolt state is reference counted.** `jolt_runtime::acquire()` installs the hooks, `JPH::Trace`, `JPH::AssertFailed`, creates `JPH::Factory::sInstance` and calls `JPH::RegisterTypes()` on the first call; `release()` runs `UnregisterTypes()` and deletes the factory on the last. Guarded by a mutex. | Several `physics_world`s may coexist (tests, editor). `new Factory()` is the one sanctioned `new`: `Factory` carries `JPH_OVERRIDE_NEW_DELETE`, so it still routes through P3. |
| P5 | **Units and axes:** metres, kilograms, seconds, radians in code (an angle field holds radians and carries `field_unit::RADIANS`, so the Inspector shows degrees), right-handed, Y up (`10_core.md` 2.2 and Jolt agree). `math::quat` is constructed `(w, x, y, z)` but stored `x, y, z, w` (core defines `GLM_FORCE_QUAT_DATA_XYZW`, R58), the same storage as `JPH::Quat`; conversions live only in `jolt_conversions.h` and go through named components, never positional constructors. | One place to get conversions wrong. |
| P6 | **The engine owns time.** `physics.step` reads `frame_info.fixedDeltaTime` and calls `PhysicsSystem::Update(fixedDeltaTime, settings.collisionSteps, &tempAllocator, &jobSystem)` once per fixed step. Physics never accumulates time and never interpolates; `scene.propagate_transforms` interpolates `interpolated_transform` (R3, `06_engine_loop.md` 3.2). | Fixed-step semantics stay in one module (D3 of 06). |
| P7 | **Components are plain reflected structs; Jolt ids live only in the world.** `rigid_body`, the five colliders, `physics_material`, `joint`, `moving_platform`, and `character_controller` carry authored data plus mirrored runtime fields (velocities, ground state). The `entity <-> JPH::BodyID` map is a `body_record` table owned by `physics_world`. | Components serialise, copy into prefabs and archives, and hash (`world_hash`) without Jolt knowledge; a copied entity gets its own body because no handle is copied. |
| P8 | **Bodies are created and destroyed by observers, applied at the next `push_transforms`.** `observe(ADDED)` on `rigid_body` / any collider / `character_controller` enqueues the entity in the world's pending list; `observe(REMOVED)` of the last body-defining component removes and destroys the body at once and synthesises EXIT events. A collider without `rigid_body` is an implicit `STATIC` body, unless a parent's body takes it (P24). Amended 2026-12-22 (code sweep F061, F058): an entity without a body waits or is parked. It waits in the pending list, tried every push, while the next push may build it (it is new, an asset its colliders name is loading, or a limit refused it). It is parked, and not tried, when its components cannot make a body as they are: a `rigid_body` without a collider, or colliders none of which makes a shape. What it failed with brings it back: a body component added or removed, a collider field or the motion type written with a new value, or the reload of an asset its colliders name. A live body whose rebuild finds nothing to build is destroyed and its entity parked (3.3). | Components added in one command-buffer flush arrive in arbitrary order with payloads applied after observers fire (`01_ecs.md` 3.4); deferring creation to the step start sees the complete, initialised entity. |
| P9 | **Every body mutation from gameplay is a queued command**, recorded by `physics_world::add_force/add_impulse/set_linear_velocity/teleport/...` into a pre-reserved vector and applied in call order inside `push_transforms`, after pending creations. Reads come from the component mirrors. | Deterministic order independent of which system called; works for bodies that do not exist yet in this step; the step itself never sees half-applied state. |
| P10 | **Layers: up to 32 named physics layers, a symmetric collision matrix, two Jolt broad-phase layers.** `JPH::ObjectLayer = (moving ? 32 : 0) + layerIndex` (64 object layers), broad phase `NON_MOVING` / `MOVING`; the pair table is `JPH::ObjectLayerPairFilterTable(64)`. Names and ignored pairs come from the project file's `extensions.physics_layers`; a missing section yields one layer `default`. Query masks are `u32` bit sets over layer indices. Amended 2026-12-27 (#456): a layer that goes leaves its slot `retired`, so the other indices keep their meaning (2.2), and `physics_world::replace_layers` changes the table of an attached world between two sessions. | Static-static pairs are never tested, moving bodies broad-phase against everything; the data-driven tables Jolt ships are exactly a matrix. 32 layers fit a `u32` mask for scripts. |
| P11 | **Contacts: lock-free per-thread collection, one sorted span per step, exactly-once semantics.** The `JPH::ContactListener` appends raw records to the buffer of `job_system::thread_index()`; `physics.contact_events` merges, sorts by `(bodyIdA, bodyIdB)` (`BodyID::GetIndexAndSequenceNumber()`, A < B as Jolt guarantees), collapses sub-shape manifolds through a persistent pair table and emits `ENTER`/`STAY`/`EXIT` or `TRIGGER_ENTER`/`TRIGGER_EXIT`. The span is cleared at the next `PHYSICS_STEP` (R6). Amended 2026-12-22 (#298): the buffers are per participant slot, `job_system::current_parallel_slot()` inside the step's `parallel_for_slots` dispatch (3.6), not per `thread_index()`, which a thread outside the pool shares with the caller; with N workers the caller and the N helper ranges need N + 1 buffers, outside waiters included, and the global limit `maxContactEventsPerStep` is unchanged. Amended 2026-12-22 (code sweep F063, F416, F608): exactly once holds while a step stays within its budget. `maxContactEventsPerStep` limits the records and events of one step, and the pair table has `max(maxBodyPairs, maxContactEventsPerStep)` entries. A step over the budget keeps the records that rank first, ENTER and EXIT before STAY, so an ENTER or EXIT can come a step or more late but never out of order, and the table is repaired from Jolt after a step that dropped the start or end of a contact; a short budget can still leave whole contacts unreported (3.6). The pairs of destroyed bodies are ended in one pass at the next step or collect (3.3). | Jolt calls listeners from many threads with bodies locked; sorting restores a thread-count-independent order; the pair table makes ENTER/EXIT exact even when a body is destroyed between steps. |
| P12 | **Queries return entities and are allocation-free.** `raycast`, `raycast_all`, `overlap_sphere`, `overlap_box`, `shape_cast` run on `JPH::NarrowPhaseQuery` with embedded (stack) shapes and caller-provided output spans; a `query_filter` carries a layer mask, trigger inclusion and an ignored entity. Allowed from any thread while no step is running. | Scripts, the editor and AI commands need cheap queries; Jolt's locking narrow-phase query is thread-safe outside `Update`. |
| P13 | **Character controller = `JPH::CharacterVirtual` with an inner body.** Updated sequentially on the main thread inside `physics.step` before `PhysicsSystem::Update` with `ExtendedUpdate` (stick to floor, walk stairs); the inner body (`mInnerBodyShape`) gives it a `BodyID`, so raycasts, triggers and `body_record` treat it like any other body. | Virtual characters have the best stepping behaviour; the inner body avoids a second entity mapping. |
| P14 | **Mesh and convex colliders reference `conjure.physics.collision_mesh` assets.** Physics cannot depend on `renderer` (ARCHITECTURE 2.2) and `mesh_asset::cpu_geometry()` exists only in Debug/Development (R11), so physics registers its own asset type and importer (positions + indices from `.gltf/.glb/.obj`; listed in `05_assets.md` 8 and `ARCHITECTURE.md` 5, R44). Shapes are built on the asset job (`load_cpu`) and cached per `(asset, version, scale, convex)`. | Distribution builds need collision geometry; one cooked blob per mesh, one Jolt shape per distinct scale. |
| P15 | **Allocation-free steady state.** Job pool, contact buffers, command queue, record table, sort scratch and `JPH::TempAllocatorImpl` are sized at construction (`physics_settings`); overflow degrades with a counted, rate-limited `WARN`, never an allocation inside `step`. `physics.step_10k_sleeping` is the gate. Amended 2026-12-22 (code sweep F418): the step's scratch block is `jolt_temp_allocator`, not `JPH::TempAllocatorImpl`, which ends the process when its block is full. A step that needs more than `tempAllocatorBytes` takes the rest from the heap, on purpose and out loud: `physics_stats::tempAllocatorOverflows` counts the requests, and a WARN names the block size and the most scratch memory in use so far (the first eight steps that overflow, then every 1024th). A step that fits allocates nothing. Amended 2026-12-23 (code sweep F418): the job pool grows as well. A step cannot wait for a slot (an update holds every job it built until it returns) nor run a job in place (a job with open dependencies must not run before they resolve), so one that needs more Jolt jobs at once than the pool holds doubles the pool and its queue ring, with a WARN naming the old and the new size, counted in `physics_stats::jobPoolGrowths`; the pool keeps what it gained. Growth stops at Jolt's `cMaxPhysicsJobs` (2,048): `Update` copies the handle of every job it builds into a stack array of that size and a barrier holds as many, so one job more is a fatal assert in the adapter, before Jolt writes past either. The pool starts with `maxJobs` slots, or with room for every job one update builds on the threads the world is built on when that is more; growing is the fallback for the jobs Jolt creates while a step runs (collision jobs that start again, which depend on the scene and have no fixed maximum) and for workers that start later. | `08_testing.md` 7.1 budgets (`allocs = 0`). |
| P16 | **Deterministic by construction.** `JPH::PhysicsSettings::mDeterministicSimulation = true`, body creation and commands applied in a fixed order, contacts sorted. Results are identical for 0 and N workers on the same binary; cross-platform bit equality needs `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC` (maps to Jolt's `CROSS_PLATFORM_DETERMINISTIC`, OFF by default; `ARCHITECTURE.md` 9, R59). Amended 2026-12-23 (#349): the values of the events do not depend on the threads either. A sub-shape pair can have several records in one step (continuous collision detection, or more than one collision step); the contact walk puts them in a fixed order, so the point, normal and impulse of every event are the same for 0 and N workers (3.6). | `tests/physics/test_determinism.cpp` compares 0 vs 4 workers; `08_testing.md` 12 keeps the engine-wide determinism test physics-free until this is proven. |
| P17 | **Debug drawing is a sink interface.** `physics_debug_draw { line, triangle, text }` is implemented by the engine over `renderer` debug draw; `physics_world::debug_draw(sink, flags)` wraps the sink in a `JPH::DebugRendererSimple` (compiled only when `JPH_DEBUG_RENDERER`, i.e. not in Distribution). | Physics stays renderer-agnostic; tests use a counting sink. |
| P18 | **A body command is refused at the call when the kind of body is known and cannot take it** (code sweep F413). `physics_error::WRONG_BODY_KIND` when the entity has a body and the command does not apply: forces, impulses and torques on anything but a `DYNAMIC` body; velocities on a static body; `move_kinematic` on anything but a `KINEMATIC` body without `KINEMATIC_MOVES_WITH_TRANSFORM`; every one of these on a character. `teleport` applies to every kind; `wake` and `sleep` succeed on every kind and do nothing on a static body (never awake: `is_sleeping` is true for it) and on a character (never asleep); `character_move` keeps `NOT_A_CHARACTER`. The kind is read from the entity's components (`character_controller`, else `rigid_body::motionType` and flags, else colliders alone = static), never from the row; a system that sends body commands therefore declares `rigid_body` and `character_controller` as reads (or is `EXCLUSIVE`). An entity still pending at the call has no kind: its command is queued and the push that creates the body drops it, counted in `droppedCommands`, when the new body cannot take it (a command whose entity still has no body at the second push after the call is dropped and counted as before); the same late drop meets a command whose target changed kind between the call and the push. One table (`command_applies`, `physics_world_internal.h`) decides the refusal and the late drop. | A command that returned success and then vanished hid the caller's mistake; `CONJURE_TRY` users and C# (`INVALID_ARGUMENT`, `ArgumentException`) now see it at once. The push applies component changes (a motion type written this frame, a `rigid_body` added to or removed from colliders) before the commands, so the row of the last push would refuse a force sent in the frame that makes a body dynamic. |
| P19 | **Rotations are compared per quaternion component** (code sweep F213). `math::same_rotation(a, b, epsilon)` aligns the sign and then is `nearly_equal`; physics passes it `TELEPORT_EPSILON` (1e-4) for teleport detection and the default 1e-6 for a collider's identity placement. A rotation written into `local_transform` is a teleport above 2e-4 to 4e-4 rad (0.011 to 0.023 degrees, depending on the axis); a lone collider keeps a rotation above 2e-6 to 4e-6 rad (below that it is used as the body's shape without a compound). | The former test, `|dot| >= 1 - epsilon`, was a cosine tolerance: 1e-4 hid turns below 1.6 degrees from the push, which the next pull then overwrote, and 1e-6 dropped collider rotations below 0.16 degrees. The round trip of a pulled rotation (bit-exact for root rows, a few 1e-7 for parented ones) stays far below the new threshold. |
| P20 | **The engine carries a grounded character with its ground; `character_controller::velocity` is the character's own** (code sweep F421, option A). A step that starts with the character `ON_GROUND` refreshes the ground velocity (`CharacterVirtual::UpdateGroundVelocity`, as Jolt's `CharacterVirtualTest` does) and adds its horizontal part to the velocity it gives Jolt; the pull subtracts the same vector before it writes `velocity`, so nothing compounds and the field, `character_move` and the C# `CharacterController.Velocity` mean "without what the ground adds": relative to the ground while grounded. The vector is kept in the row (`carriedVelocity`) while the character is `IN_AIR`, so **a jump off a moving platform keeps the platform's speed** until the character touches ground again: `ON_GROUND` it takes that ground's velocity (zero on static ground), and a step that starts `ON_STEEP_GROUND` or `NOT_SUPPORTED` clears the vector (ground that does not carry the character must not push it along a slope, and where `CancelVelocityTowardsSteepSlopes` cancels the push the pull would still subtract it). A teleport to a new position (the command, or a position written into `local_transform`, which is also how a character parented to a moving entity follows its parent) clears the vector, and the step after it adds no horizontal ground velocity; a rotation alone written into `local_transform`, which is how gameplay turns a character, is applied with `SetRotation` and leaves the carrying alone. Only the horizontal part is carried; the vertical rule (`APPLY_GRAVITY`: follow the ground unless the script jumps) is unchanged except that it reads the refreshed ground velocity, and rotating ground moves the character without turning it. Amended 2026-12-27 (#478): two settings change this. Without `rideMovingGround` the character stands still while the ground moves away under it: `carriedVelocity` stays zero and the vertical rule takes the ground as still. `whenLeavingAPlatform` picks what a jump or a step off the edge keeps; `KEEP_SIDEWAYS_SPEED`, the default, is the rule of this row (3.5). Limits of the vertical rule, which is not part of the carrying: the step after a teleport still reads the ground state and the ground's vertical velocity of the place the character left, so a character teleported off a rising lift keeps the lift's vertical velocity, and one parented to a rising platform under its feet gets that velocity on top of its parent's motion (it hops; a parent that moves sideways or sinks moves it once); a grounded character whose ground sinks faster than 0.1 m/s is by the rule's own test jumping, so it is followed by `STICK_TO_FLOOR` one step behind, not by the rule. The render scale of a character follows the entity's scale at every push that sees its transform change (the capsule itself is never scaled). | A platform slid away under a character that stood on it, and no script could repair that: the velocity of a `KINEMATIC_MOVES_WITH_TRANSFORM` platform is never pulled into a component. Adding the ground velocity without taking it out again would compound, because the pull writes the velocity back and the next step reads it. Keeping the vector in the air is what the jump test settled: dropping it at take-off makes a character fall behind the platform it jumped from (2 m/s for a second is two metres). Skipping the step after a teleport keeps a character from being moved twice when it is parented to the platform under its feet, and keeps one teleported off a platform from drifting with it: the ground state it has until its next update still describes the place it left. |
| P21 | **A static trigger is an active kinematic sensor in Jolt; solid contacts keep their `EXIT` at sleep** (code sweep F408, option C plus the documentation of A). A body with `motion == STATIC` whose colliders are all triggers is created with `EMotionType::Kinematic`, `mIsSensor`, zero velocities, and is added active whatever `START_ASLEEP` says; it stays in the static object layer (`object_layer(layer, STATIC)`) and does not get `mCollideKinematicVsNonDynamic`. Jolt documents that an active kinematic sensor also detects sleeping bodies and never falls asleep (`Body::SetIsSensor`, its test `TestDynamicSleepingVsKinematicSensor`), so a body that falls asleep inside the trigger stays inside, and one that is asleep when the trigger meets it is reported. The static layer keeps it from static bodies and from other static triggers (3.2 never enables a static-static pair). Everything else about it stays static to the engine: `row.motion`, commands (P18), `is_sleeping` (true), `active_body_count()` (not counted), queries with `includeStatic` off, no pull, no `interpolated_transform`. `sync_jolt_motion(row)` is the one place that maps `(motion, isTrigger)` to Jolt's motion type, sensor flag and `mCollideKinematicVsNonDynamic` after creation, so a trigger whose motion type changes meets static geometry as its new kind does (a static trigger turned kinematic enters the static bodies it overlaps). Kinematic and dynamic triggers are otherwise unchanged: awake they are active sensors already. Solid pairs still report `EXIT` when their last awake body falls asleep and `ENTER` at wake. | `TRIGGER_EXIT` for a crate still standing on a pressure plate is a gameplay trap, and the former justification ("Unity behaves the same") was wrong: Unity sends neither `OnTriggerExit` nor `OnCollisionExit` at sleep. Suppressing the exits of solid pairs (option B) needs a sweep at wake for pairs that were not re-added and was left out. Cost: every static trigger is an active body in every step, and every body inside one keeps its body pair and its cached manifold while it sleeps (they count against `maxBodyPairs` and `maxContactConstraints`) and its entry in the pair table (as for every pair in contact). Jolt also reports such a pair as persisted in every step; the listener does not record persisted contacts of sensor pairs (3.6), which nothing reads, so a full trigger volume does not use up the step's raw-contact budget; `physics.step_10k_sleeping_1k_triggers` (`tests/benchmarks/bench_physics.cpp`, `08_testing.md` 7.1) measures the step. |
| P22 | **A joint is a component on the object it holds** (#447, 2026-12-26). `joint` connects the body of its entity, or of the parent's (`joint_body::PARENT`), to the world or to a second entity (`other`) as a `HINGE`, `SLIDER`, `FIXED`, or `DISTANCE` joint; one per entity, so a second joint sits on a child. `push_joints` makes the Jolt constraint at the end of the push from the poses of that moment and keeps that frame as the neutral position. It waits, with one WARN, while the settings are invalid or an end has no solid body, and `toWorld = false` with an empty `other` waits too: a lost partner never turns into the world. Connected bodies ignore each other unless `collideConnected`. | Authored data only, like every component (P7): a joint copies, saves, and switches off with its object. Welding a door to the world because its frame was deleted would hide the mistake. |
| P23 | **Moving Platform gives its loads the change of its velocity, and nothing else** (#478, 2026-12-27). `moving_platform` on a kinematic or dynamic body or on a character gives every solid dynamic body that stands on it, directly or on another load, one impulse per step: its mass times the change of the platform's velocity at the contact since the last step. A dynamic platform takes the opposite impulse. No pose is written, and a load that slides, is thrown, or is pushed off goes its own way. Without the component friction alone moves a load. | A crate on a fast lift or ferry slides off by friction alone, and no fixed rule may hold a simulated body in place. An impulse keeps mass, friction, and momentum in charge, and a component is a choice the game makes per platform. |
| P24 | **Solid colliders of children join the body of the nearest parent** (#448, 2026-12-27). A collider on an entity without a `rigid_body` or `character_controller` of its own becomes part of the nearest entity above it with a `rigid_body`, which supplies mass, layer, and surface; a character on the way up ends the search. A trigger on a child stays a sensor of its own and never reports its owner. Queries name both: `entity` is the body's owner, `part` the object of the collider that was hit; contact events name the owner. | A table with four legs is one body. Before, each leg was an implicit static body, and the table hung on them. |
| P25 | **A rotation is used as a direction, never rewritten** (#482, 2026-12-27). Physics takes a rotation that `JPH::Quat::IsNormalized` accepts as it is, uses the nearest unit rotation for any other finite value, and leaves the numbers in the component as they were typed until the simulation turns the body. All zeros and non-finite values have no direction: `INVALID_ROTATION`, one WARN until it is repaired, and the body waits, or stays where the simulation has it, until the value is repaired. | A scene file holds rounded rotations (`0.707`), which Jolt refuses with an assert. Rewriting them would mark scenes as changed on load. |

Rejected: a body handle component (copies alias, archives leak ids); synchronous body creation inside observers (P8);
an ECS event queue for contacts (R6); `JPH::Character` for v1 (stepping quality); double precision Jolt; a third
broad-phase layer for sensors (premature).

---

## 2. Data model

Naming per R31: plain structs use camelCase fields, classes `mCamelCase`. Core aliases (`u8`, `u16`, `u32`, `u64`,
`f32`, `usize`) from `conjure/core/types.h`.

### 2.1 Settings (`physics_settings.h`)

```cpp
namespace conjure::physics {
    struct physics_settings {
        math::vec3 gravity = math::vec3(0.0f, -9.81f, 0.0f);
        u32 maxBodies = 65536;                  // JPH::PhysicsSystem::Init inMaxBodies; also sizes body_record table
        u32 numBodyMutexes = 0;                 // 0 = Jolt default
        u32 maxBodyPairs = 65536;              // Jolt's body pair cache; not a bound on the pairs Jolt holds (3.6)
        u32 maxContactConstraints = 16384;
        u32 collisionSteps = 1;                 // PhysicsSystem::Update inCollisionSteps; above 53 the world uses 53
        usize tempAllocatorBytes = 32 * MIB;    // jolt_temp_allocator; a step past it uses the heap (P15)
        u32 maxJobs = 2048;                     // first size of the job pool, any value from 64 (P15); above 2048
                                                // (Jolt's cMaxPhysicsJobs) the world uses 2048
        u32 maxBarriers = 8;                    // JPH::JobSystemWithBarrier::Init
        u32 maxContactEventsPerStep = 16384;    // records kept and events reported per step (3.6); each of the worker_count() + 1 slot buffers holds this many raw records
        u32 maxQueuedCommands = 8192;           // P9 command queue
        u32 maxCharacters = 256;
        bool deterministic = true;              // PhysicsSettings::mDeterministicSimulation
        bool allowSleeping = true;
        f32 timeBeforeSleepSeconds = 0.5f;
        f32 pointVelocitySleepThreshold = 0.03f;
        u32 numVelocitySteps = 10;
        u32 numPositionSteps = 2;
        f32 speculativeContactDistance = 0.02f;
        f32 penetrationSlop = 0.005f;           // how deep resting bodies may sink in; Jolt's own default is 0.02 m
        bool estimateContactImpulses = true;    // JPH::EstimateCollisionResponse on ENTER events
        physics_layer_table layers = {};        // section 2.2; default: one layer "default"

        [[nodiscard]] core::result<void> validate() const;          // ranges below; INVALID_SETTINGS
        [[nodiscard]] static core::result<physics_settings> from_json(
          const core::json::value &physicsSection,                 // project file, "physics"
          const core::json::value &layersSection                   // "extensions.physics_layers"; may be missing
        );
    };
}
```

`validate()` rejects: `maxBodies == 0` or `> 1 << 23` (Jolt body index limit), a `maxBodyPairs` or
`maxContactConstraints` outside `4 .. 1 << 24` (Jolt's caches assert below four entries), `tempAllocatorBytes < 1 MiB`,
`maxJobs < 64`, a zero `collisionSteps`, `maxBarriers`, `maxContactEventsPerStep`, `maxQueuedCommands`, `maxCharacters`,
`numVelocitySteps`, or `numPositionSteps`, a negative `timeBeforeSleepSeconds`, `pointVelocitySleepThreshold`,
`speculativeContactDistance`, or `penetrationSlop`, a `gravity` that is not finite or longer than 1,000 m/s^2
(`MAX_GRAVITY_MAGNITUDE`), and whatever `layers.validate()` rejects. The world lowers a
`maxJobs` above 2,048 and a `collisionSteps` above 53, which builds more than the 1,024 jobs the world allows one update
(P2) even with one job of a kind, each with a WARN instead of refusing the settings (P2, P15; amended 2026-12-23). The
engine's `engine::physics_config {enabled, gravity, maxBodies}` (`06_engine_loop.md` 2.3) stays the small
engine-side struct; `physics_subsystem` calls `physics::physics_settings::from_json` on the raw project file
sections so every field above is authorable without the engine knowing it (section 8).

### 2.2 Layers (`physics_layers.h`)

```cpp
inline constexpr u32 MAX_PHYSICS_LAYERS = 32;

struct physics_layer_mask {
    u32 bits = 0xFFFFFFFFu;
    [[nodiscard]] static constexpr physics_layer_mask all() noexcept;
    [[nodiscard]] static constexpr physics_layer_mask none() noexcept;
    [[nodiscard]] static constexpr physics_layer_mask only(u8 layer) noexcept;
    [[nodiscard]] constexpr bool includes(u8 layer) const noexcept;
    [[nodiscard]] constexpr physics_layer_mask with(u8 layer) const noexcept;
    [[nodiscard]] constexpr physics_layer_mask without(u8 layer) const noexcept;
};

class physics_layer_table {        // value type; small_vector<string_id, 8> mNames, std::array<u32, 32> mCollides
    public:
        physics_layer_table();      // one layer "default" that collides with itself
        [[nodiscard]] static core::result<physics_layer_table> from_json(const core::json::value &section);
        [[nodiscard]] core::result<u8> add_layer(core::string_id name);   // LAYER_LIMIT_REACHED, DUPLICATE_LAYER
        void set_collides(u8 a, u8 b, bool collides) noexcept;                     // symmetric
        [[nodiscard]] bool collides(u8 a, u8 b) const noexcept;
        [[nodiscard]] physics_layer_mask collision_mask(u8 layer) const noexcept;
        [[nodiscard]] std::optional<u8> find(core::string_id name) const noexcept;
        [[nodiscard]] core::string_id name(u8 layer) const noexcept;
        [[nodiscard]] u32 count() const noexcept;
        [[nodiscard]] core::result<void> validate() const;                         // count >= 1, matrix symmetric
        [[nodiscard]] core::result<void> to_json(core::json::writer &out) const;
};
```

The project file gives the layer settings in snake_case. All layers collide unless listed in `ignore`.

```json
"extensions": { "physics_layers": {
    "names": ["default", "player", "enemy", "projectile", "trigger"],
    "ignore": [["projectile", "projectile"], ["player", "player"], ["trigger", "trigger"]]
} }
```

`from_json` errors: `names` missing or empty -> `LAYER_CONFIG_INVALID`; more than 32 -> `LAYER_LIMIT_REACHED`;
duplicate -> `DUPLICATE_LAYER`; unknown name in `ignore` -> `UNKNOWN_LAYER`. Layer indices are positions in `names`
(renaming keeps `rigid_body.layer` valid, reordering is a content change). So that removing one does not shift the rest,
a removed layer stays in `names` and its slot goes into an optional third key, `"retired": [2]` (from 1 to the last
name; amended 2026-12-27, #456): `name()` is null for it, `find()` skips it, `count()` includes it, and its pairs stay
in the file. A body on a retired slot is put on layer 0 (3.2).

A world keeps its table while the game runs. `replace_layers(table, fixedDeltaTime)` changes it between two sessions
(the editor calls it before Play): `NOT_ATTACHED`, `WRONG_THREAD`, or `STEP_IN_PROGRESS`, or what `validate()` finds.
Jolt keeps references to its filters, so a table that differs in which slots exist or collide makes a new
`PhysicsSystem` with new bodies behind the same `physics_world`, pushes once, and wakes the dynamic bodies whose layer
collides differently now; queued commands and old contacts are dropped. A table with only other names is taken over
without that.

### 2.3 Components (`components.h`, `character_controller.h`)

All components are registered by `physics::register_components` with
`CONJURE_COMPONENT(type, "conjure.physics.<struct name>")`, without exception (`physics_material` registers as
`conjure.physics.physics_material`; its earlier key `conjure.physics.material` was renamed before any content used
it, sweep F629) and described with `CONJURE_REFLECT_STRUCT` (`10_core.md` 2.11). Fields marked `[runtime]` carry
`.readOnly = true` in their `field_attributes` and are serialised (so a saved scene reopens with the same velocities)
but never authored; `[transient]` fields are `CONJURE_FIELD_HIDDEN`.

```cpp
enum class motion_type : u8 { STATIC, KINEMATIC, DYNAMIC };

enum class rigid_body_flags : u16 {
    NONE = 0,
    CONTINUOUS_COLLISION = 1 << 0,            // EMotionQuality::LinearCast
    KINEMATIC_MOVES_WITH_TRANSFORM = 1 << 1,  // kinematic follows local_transform (MoveKinematic); else velocity driven
    ALLOW_SLEEPING = 1 << 2,
    START_ASLEEP = 1 << 3,                    // EActivation::DontActivate at creation
    LOCK_ROTATION = 1 << 4,                   // EAllowedDOFs: translation only
    LOCK_ROTATION_X = 1 << 5, LOCK_ROTATION_Y = 1 << 6, LOCK_ROTATION_Z = 1 << 7,
    LOCK_TRANSLATION_X = 1 << 8, LOCK_TRANSLATION_Y = 1 << 9, LOCK_TRANSLATION_Z = 1 << 10,
    USE_GYROSCOPIC_FORCE = 1 << 11
};
CONJURE_ENUM_FLAGS(rigid_body_flags);

struct rigid_body {                                   // "conjure.physics.rigid_body", 52 bytes (4-aligned); mirrored field-for-field by C# RigidBodyData (15_bindings.md 2.6, R48)
    motion_type motionType = motion_type::DYNAMIC;
    u8 layer = 0;                                     // index into physics_layer_table (inspector shows names)
    rigid_body_flags flags = rigid_body_flags::ALLOW_SLEEPING;
    f32 mass = 1.0f;                                  // kg; 0 = derive from shape volume (CalculateMassAndInertia)
    f32 linearDamping = 0.05f;                        // 1/s
    f32 angularDamping = 0.05f;
    f32 gravityFactor = 1.0f;
    f32 maxLinearVelocity = 500.0f;                   // m/s
    // [runtime] The velocity the body has, written by every pull: the simulated one, that of its last move while it
    // follows its transform, zero while it is STATIC (3.7). A write before PHYSICS_STEP gives it to the body; a STATIC
    // body takes none, so write it together with the change from STATIC (3.4).
    math::vec3 linearVelocity = math::vec3(0.0f);     // [runtime] m/s
    math::vec3 angularVelocity = math::vec3(0.0f);    // [runtime] radians/s
    bool isSleeping = false;                          // [runtime]
};

// Colliders: "conjure.physics.<name>". offset/rotation place the shape in entity space (one declaration per line in
// the real header; condensed here). ZERO = math::vec3(0.0f), IDENTITY = math::quat(1.0f, 0.0f, 0.0f, 0.0f).
struct box_collider {
    math::vec3 halfExtents = math::vec3(0.5f); math::vec3 offset = ZERO; math::quat rotation = IDENTITY;
    bool isTrigger = false;
};
struct sphere_collider { f32 radius = 0.5f; math::vec3 offset = ZERO; bool isTrigger = false; };
struct capsule_collider {                             // Y axis; total height 2 * (halfHeight + radius)
    f32 radius = 0.5f; f32 halfHeight = 0.5f; math::vec3 offset = ZERO; math::quat rotation = IDENTITY;
    bool isTrigger = false;
};
struct convex_collider {
    assets::asset_ref<collision_mesh_asset> mesh = {}; math::vec3 offset = ZERO; math::quat rotation = IDENTITY;
    f32 convexRadius = 0.05f; bool isTrigger = false;                 // ConvexHullShapeSettings inMaxConvexRadius
};
struct mesh_collider { assets::asset_ref<collision_mesh_asset> mesh = {}; bool isTrigger = false; };   // not DYNAMIC
struct physics_material { f32 friction = 0.5f; f32 restitution = 0.0f; };   // optional; combined sqrt(f1 f2) / max

enum class joint_kind : u8 { HINGE, SLIDER, FIXED, DISTANCE };
enum class joint_drive : u8 { OFF, SPRING, SPEED };                // hinges and sliders
enum class joint_body : u8 { SELF, PARENT };                       // whose body carries the pivot
struct joint {                                                     // P22; the fields a kind does not use are ignored
    ecs::entity other = ecs::NULL_ENTITY; joint_body body = joint_body::SELF;
    bool toWorld = true; bool collideConnected = false; joint_kind kind = joint_kind::HINGE;
    math::vec3 anchor = ZERO; math::vec3 axis = math::vec3(0.0f, 1.0f, 0.0f);        // in the space of that body
    bool limits = false; joint_drive drive = joint_drive::OFF;
    bool spring = false;                                                             // makes a DISTANCE rod elastic
    f32 minimumAngle = -1.57079633f; f32 maximumAngle = 1.57079633f;                 // HINGE, radians
    f32 minimumTravel = 0.0f; f32 maximumTravel = 1.0f;                              // SLIDER, metres
    f32 angularSpeed = 0.0f; f32 speed = 0.0f;                                       // SPEED: radians/s, metres/s
    f32 frequency = 2.0f; f32 damping = 0.8f;                                        // SPRING and spring
    f32 maxForce = 0.0f;                                                             // N or N m; 0 = no limit
    f32 minimumLength = 0.0f; f32 maximumLength = 1.0f;                              // DISTANCE, metres
    math::vec3 otherAnchor = ZERO; math::vec3 worldOffset = math::vec3(0.0f, 1.0f, 0.0f);   // DISTANCE: the far end
};
struct moving_platform { u8 reserved = 0; };                       // P23; no settings, but a switch needs a byte
```

Rules enforced at body (re)build (3.3): several colliders form a compound shape; all must agree on `isTrigger`
(`MIXED_TRIGGER_FLAGS`, WARN, body built non-trigger); `mesh_collider` on a `DYNAMIC` body is
`UNSUPPORTED_SHAPE_FOR_MOTION` (WARN, collider ignored), also when the motion type of a live body becomes `DYNAMIC`
(3.3; amended 2026-12-22, code sweep F412). A collider or `physics_material` field written on a live body takes effect
at the next push, which rebuilds that body alone (3.3, "Collider and material edits on a live body"; amended 2026-12-22,
code sweep F058). A trigger body is a Jolt sensor (`mIsSensor = true`): no response, `TRIGGER_*` events only. A static
trigger is a kinematic sensor to Jolt, kept active in the static object layer (P21): it detects dynamic and kinematic
bodies and characters, awake or asleep, and neither static geometry nor another static trigger. A kinematic trigger also
detects static geometry (`mCollideKinematicVsNonDynamic`). A kinematic or dynamic trigger detects sleeping bodies while
it is active itself, which it stays once it is (a sensor never falls asleep on its own); created with `START_ASLEEP` or
put to sleep it detects active bodies only. The solid colliders of a child without a body of its own join the parent's
compound, while its triggers stay a sensor of their own (P24, 3.3), so a child may have both.

```cpp
enum class ground_state : u8 { ON_GROUND, ON_STEEP_GROUND, NOT_SUPPORTED, IN_AIR };   // CharacterBase::EGroundState

enum class character_flags : u8 {
    NONE = 0,
    STICK_TO_FLOOR = 1 << 0,     // ExtendedUpdateSettings::mStickToFloorStepDown
    WALK_STAIRS = 1 << 1,        // ExtendedUpdateSettings::mWalkStairsStepUp = (0, stepHeight, 0)
    APPLY_GRAVITY = 1 << 2,      // integrate settings.gravity into velocity while not ON_GROUND
    WALK_UNDER_OBJECTS = 1 << 3  // a dynamic body on its head, no heavier than itself, doesn't hold it in place
};
CONJURE_ENUM_FLAGS(character_flags);

enum class platform_leave : u8 { KEEP_SIDEWAYS_SPEED, KEEP_ALL_SPEED, KEEP_ALL_BUT_DOWNWARD_SPEED, DROP_SPEED };

struct character_controller {                         // "conjure.physics.character_controller"
    f32 radius = 0.3f;
    f32 height = 1.8f;                                // total capsule height, feet at the entity origin
    f32 maxSlopeAngleRadians = std::numbers::pi_v<f32> / 4.0f;
    f32 stepHeight = 0.4f;
    f32 mass = 70.0f;                                 // CharacterVirtualSettings::mMass (push on dynamic bodies)
    f32 maxStrength = 100.0f;
    f32 padding = 0.02f;                              // mCharacterPadding
    u8 layer = 0;
    character_flags flags = character_flags::STICK_TO_FLOOR | character_flags::WALK_STAIRS
      | character_flags::APPLY_GRAVITY | character_flags::WALK_UNDER_OBJECTS;
    bool rideMovingGround = true;                     // off: the ground moves away under it (P20)
    platform_leave whenLeavingAPlatform = platform_leave::KEEP_SIDEWAYS_SPEED;   // P20, 3.5
    math::vec3 velocity = math::vec3(0.0f);           // input: desired velocity for the step; output: achieved velocity;
                                                      // the character's own, without what its ground adds (P20)
    ground_state ground = ground_state::IN_AIR;       // [runtime]
    math::vec3 groundNormal = math::vec3(0.0f, 1.0f, 0.0f);  // [runtime]
    ecs::entity groundEntity = ecs::NULL_ENTITY;      // [runtime]
};
```

A `character_controller` excludes `rigid_body` (both present -> `CONFLICTING_BODY_COMPONENTS`, WARN, the character
wins). Scripts drive it by writing `velocity` (horizontal from input, vertical kept from the previous step unless
jumping) in `FIXED_UPDATE`; `physics_world::character_move(entity, velocity)` is the queued equivalent for bindings.
Either way the velocity is the character's own (P20): the step adds the horizontal velocity of the ground that carries
the character and the pull takes it out again, so on a moving platform zero means standing still on the platform.

### 2.4 Contact events (`contact_events.h`)

```cpp
enum class contact_kind : u8 { ENTER, STAY, EXIT, TRIGGER_ENTER, TRIGGER_EXIT };

struct contact_event {                                // 48 bytes, trivially copyable
    ecs::entity a = {};                               // body with the lower Jolt BodyID
    ecs::entity b = {};
    math::vec3 point = math::vec3(0.0f);              // world space, first manifold point (zero for EXIT)
    math::vec3 normal = math::vec3(0.0f);             // world space, points from a towards b (zero for EXIT)
    f32 impulse = 0.0f;                               // kg*m/s, estimated on ENTER when estimateContactImpulses; else 0
    contact_kind kind = contact_kind::ENTER;
    // manifold points of every contact record of the step (sub-shapes, collision steps, continuous collision),
    // at most 255 (3.6)
    u8 contactCount = 0;
    u8 layerA = 0;
    u8 layerB = 0;
};
```

Ordering of `physics_world::contact_events()`: ascending `(bodyIdA, bodyIdB)` with `bodyId = BodyID::GetIndexAndSequenceNumber()`,
then `kind` in enum order; per pair per step at most one of `ENTER`/`STAY` (or `TRIGGER_ENTER`) and at most one
`EXIT` (or `TRIGGER_EXIT`), the exit after the enter, except that an `isTrigger` edit reports the old kind's exit
before the new kind's enter (3.6). Consumers reporting to `b` flip `normal` (`03_scripting.md` 3.5).

### 2.5 Queries (`queries.h`)

```cpp
struct query_filter {
    physics_layer_mask layers = physics_layer_mask::all();
    bool includeTriggers = false;
    bool includeStatic = true;
    ecs::entity ignore = ecs::NULL_ENTITY;            // typically the caster: its whole body, or, for a child
                                                      // that joined a body (P24), its colliders alone
};
struct raycast_hit {                 // all fields value-initialised in the header; part: the collider's object (P24)
    ecs::entity entity; math::vec3 point; math::vec3 normal; f32 distance; f32 fraction; u8 layer; bool isTrigger;
    ecs::entity part;
};
struct shape_cast_hit {
    ecs::entity entity; math::vec3 point; math::vec3 normal; f32 distance; f32 fraction; f32 penetrationDepth; u8 layer;
    bool isTrigger; ecs::entity part;
};

struct sphere_shape_desc { f32 radius = 0.5f; };
struct box_shape_desc { math::vec3 halfExtents = math::vec3(0.5f); };
struct capsule_shape_desc { f32 radius = 0.5f; f32 halfHeight = 0.5f; };
using cast_shape_desc = std::variant<sphere_shape_desc, box_shape_desc, capsule_shape_desc>;
```

### 2.6 Internal records (`engine/src/physics/body_record.h`, private)

```cpp
enum class record_kind : u8 { BODY, CHARACTER };
enum class record_dirty_flags : u8 { NONE = 0, SHAPE = 1 << 0, PROPERTIES = 1 << 1, LAYER = 1 << 2, MOTION = 1 << 3 };

struct body_record {                 // indexed by JPH::BodyID::GetIndex(); grown in 1024-row blocks up to maxBodies
    ecs::entity entity = {};
    JPH::BodyID bodyId = {};         // invalid when the row is free
    record_kind kind = record_kind::BODY;
    motion_type motion = motion_type::STATIC;
    u8 layer = 0;
    bool isTrigger = false;
    bool hasShape = false;
    std::atomic<bool> awake = false;             // written by the BodyActivationListener (Jolt threads), read by pull
    record_dirty_flags dirty = record_dirty_flags::NONE;
    u64 shapeKey = 0;                            // shape_cache key (0 = per-entity compound, not shared)
    rigid_body mirror = {};                      // last pushed/pulled component value (field diffing)
    math::transform lastPulled = {};             // world pose written by the last pull (teleport detection)
    math::vec3 lastScale = math::vec3(1.0f);     // world scale used to build the shape (characters: the render scale)
    bool staticSensor = false;                   // a static trigger: an active kinematic sensor in Jolt (P21)
    bool skipGroundCarry = false;                // CHARACTER rows: moved by a teleport since the last step (P20)
    math::vec3 stepVelocity = math::vec3(0.0f);  // queued move, then achieved horizontal velocity for friction (3.5)
    math::vec3 carriedVelocity = math::vec3(0.0f);   // CHARACTER rows: the ground velocity step adds and pull removes (P20)
    JPH::BodyID carrier = {};                        // CHARACTER rows: the body carriedVelocity came from
    JPH::Ref<JPH::CharacterVirtual> character;   // CHARACTER rows only
};
```

Other private state of `physics_world`: `std::vector<body_record> mRecords`; `core::flat_hash_map<ecs::entity, u32> mRowOfEntity`;
`std::vector<ecs::entity> mPendingCreate`, `mPendingRebuild`; `std::vector<body_command> mCommands` (P9); `shape_cache mShapes`
(`flat_hash_map<u64, JPH::RefConst<JPH::Shape>>`); `contact_collector mContacts` (3.6, per-slot buffers, one more than
the workers (amended 2026-12-22), and the merged `mRawMerged`); `flat_hash_map<u64, contact_pair_state> mActivePairs`
(`{u16 subShapePairs; bool trigger;}`); `std::vector<contact_event> mEvents`; radix-sort scratch; the Jolt objects
(`PhysicsSystem`, `TempAllocatorImpl`, `jolt_job_system`, `BroadPhaseLayerInterfaceTable(64, 2)`,
`ObjectVsBroadPhaseLayerFilterTable`, `ObjectLayerPairFilterTable(64)`, contact and activation listeners); the compounds
of bodies with child colliders by owner, the joints and the platforms by the full id of their holder (P22 to P24);
`ecs::world *mWorld` + observer ids; `physics_stats mStats`; `std::atomic<bool> mStepping`; `std::thread::id
mOwnerThread`. Every container is reserved from `physics_settings` at construction (P15), except the records of
child colliders, joints, platforms, and parked or switched-off objects, which grow with the scene.

```cpp
struct physics_stats {
    u32 bodies = 0; u32 activeBodies = 0; u32 characters = 0; u32 bodiesWithoutShape = 0;   // waiting + parked (3.3)
    u32 contactEvents = 0; u32 droppedContactEvents = 0; u32 droppedCommands = 0;
    u32 shapeCacheEntries = 0; u32 updateErrors = 0;                 // EPhysicsUpdateError != None count
    u32 tempAllocatorOverflows = 0;                                  // scratch requests served by the heap (P15)
    u32 jobPoolGrowths = 0;                                          // times the job pool grew inside a step (P15)
    u64 stepMicroseconds = 0; u64 pushMicroseconds = 0; u64 pullMicroseconds = 0;
};
```

### 2.7 Collision mesh asset (`collision_mesh_asset.h`)

`conjure.physics.collision_mesh`: cooked payload `{ u32 vertexCount; u32 indexCount; f32 position[3][vertexCount]; u32 index[indexCount]; }`
(little-endian, 16-byte aligned sections). `class collision_mesh_asset` exposes `positions() -> std::span<const math::vec3>`,
`indices() -> std::span<const u32>`, `bounds() -> math::aabb`, `triangle_count()` and `[[nodiscard]] static core::result<collision_mesh_asset>
from_geometry(std::span<const math::vec3>, std::span<const u32>)` (validates indices, drops degenerate triangles; tests
and procedural terrain). `collision_mesh_importer` (`.gltf`, `.glb` via cgltf, `.obj` via a small reader) bakes node
transforms, merges primitives and welds vertices (`weldDistance`, default 1e-4 m), deterministically. It claims only
`.obj` by extension: a `.gltf` or `.glb` is a render model by extension (`conjure.renderer.gltf`) and becomes
collision geometry when its `.meta` names this importer (`asset_database::set_importer`, the editor's `asset.import` /
`asset.reimport` with `importer`). Both importers once claimed the glTF extensions and the one registered first,
this one, took every model (code sweep F137); `importer_registry` now warns when an extension is claimed twice. The Jolt shape
is built at load time on the asset job, not cooked: `JPH::MeshShape` binary state is version-bound and a 100k triangle
build is ~20 ms, inside the async budget of `05_assets.md`. Jolt drops a triangle whose area in mesh units is too small,
before any scale. When that costs a mesh triangles, the build is tried again with the mesh enlarged by a power of two,
and kept at its own size through a `ScaledShape` if more survive; `retained_triangle_count()` tells an importer how many
do (amended 2026-12-27, #451). A render model can bring this asset too (`02_renderer.md`, Model collision).

---

## 3. Algorithms and flow

### 3.1 Process and world lifetime

```
jolt_runtime::acquire()                     first caller only, under a mutex
  JPH::Allocate / Reallocate / Free   -> tracked_allocate(size + 16, 16) with the size in a 16-byte header;
                                         tracked_free(block - 16, header.size); reallocate = allocate + memcpy + free
  JPH::AlignedAllocate / AlignedFree  -> tracked_allocate(size + alignment, alignment), header at block - 16
  JPH::Trace = CONJURE_LOG_DEBUG(LOG_PHYSICS, ...)
  JPH::AssertFailed = log ERROR + CONJURE_ASSERT(false)                             [JPH_ENABLE_ASSERTS builds]
  JPH::Factory::sInstance = new JPH::Factory(); JPH::RegisterTypes();
physics_world::physics_world(settings, jobs)
  limits = fit_world_jobs_to_jolt(settings, jobs.worker_count() + 1)   // lowers maxJobs > 2048, collisionSteps > 53
  jobSystem.init(limits.poolJobs, settings.maxBarriers, jobs)          // max(maxJobs, built_jobs on these threads)
  jobSystem.set_max_concurrency(limits.maxConcurrency)                 // concurrency_for(collisionSteps) (P2)
  tempAllocator = make_unique<jolt_temp_allocator>(settings.tempAllocatorBytes)   // the heap past the block (P15)
  build layer tables from settings.layers (3.2)
  physicsSystem->Init(maxBodies, numBodyMutexes, maxBodyPairs, maxContactConstraints,
                      broadPhaseLayers, objectVsBroadPhase, pairFilter)
  physicsSystem->SetGravity; SetPhysicsSettings (deterministic, sleeping, steps, speculative distance)
  SetContactListener(&mContactListener); SetBodyActivationListener(&mActivationListener)
  reserve every container of 2.6 (P15)
physics_world::attach(ecs::world &)   observers: the ten physics components, scene::parent, scene::local_transform and
                                      the off tags scene::disabled / scene::inactive, ADDED + REMOVED
physics_world::detach()               unobserve; destroy every body (scene unload reaches this through REMOVED anyway)
~physics_world                        detach if attached; Jolt system, allocator, job system; jolt_runtime::release()
```

`UnregisterTypes()` and the factory delete on the last release keep `memory_guard` clean across tests.

### 3.2 Layers to Jolt tables

`object_layer(layer, motion) = (motion == STATIC ? 0 : 32) + layer`. `BroadPhaseLayerInterfaceTable(64, 2)` maps
`0..31 -> NON_MOVING(0)`, `32..63 -> MOVING(1)`. `ObjectLayerPairFilterTable(64)`: for every `(a, b)` with
`layers.collides(a, b)` enable `(a+32, b)`, `(a, b+32)`, `(a+32, b+32)`; static-static stays disabled.
`ObjectVsBroadPhaseLayerFilterTable(broadPhaseInterface, 2, pairFilter, 64)` derives the rest. `layer >= layers.count()`
or a retired slot (2.2) -> layer 0 + a WARN (`UNKNOWN_LAYER`). Query masks become
`layer_mask_object_filter : JPH::ObjectLayerFilter`
(`ShouldCollide = mask.includes(objectLayer % 32) && (includeStatic || objectLayer >= 32)`) plus a
`JPH::BroadPhaseLayerFilter` dropping `NON_MOVING` when `!includeStatic`. A static trigger takes
`object_layer(layer, STATIC)` like every static body although Jolt holds it as a kinematic body (P21): the disabled
static-static pairs are what keeps it from static geometry and from other static triggers, and `includeStatic` treats it
as static.

### 3.3 Body creation, shapes and destruction

**Object activity.** Physics creates a body or character only when its entity has neither `scene::disabled` nor
`scene::inactive`. Attach excludes both tags by archetype. A switched-off component is absent for physics.
`read_counting` checks both the object and the component. The bulk queries require enabled components,
and their row lookups find nothing for an object that is off.
Creation also checks ancestors. A prefab created during a query can have parent links before the scene propagates
`inactive`.

Adding either tag withdraws a pending creation or removes the live body or character immediately. If the step
has finished and its contacts still refer to body IDs, the first such removal collects them while the rows
are intact. The scheduled collection keeps that result. The next step gets the exits. Removing a tag requests
creation at the next push, which checks both tags and uses the components that are on then.

Each active pair ends once. Removing a
solid floor wakes the dynamic bodies resting on it (3.9). On return, creation uses the current pose, colliders, and
stored velocities. Only a suspended body can override `START_ASLEEP` by having been awake at removal or by a
velocity change while off. An initially disabled body has no saved state. A one-step move still ends. The
suspended state tracks linear and angular expiry separately, so a later change to one preserves just that part.
Release to dynamic motion keeps the move's velocity (3.4).

Switching off between step and pull leaves the component pose and speed untouched. Even if the object is
already back on, the pull finds no row. The next push creates one at the current transform.
Skipping the first pull of a move
preserves the previous speed. Skipping the pull of its stop cannot restart the move. If the rigid body was
removed and replaced across a switch, the old row must neither write back into the new component nor pass on
its wake state or move expiry.

Observer callbacks (owner thread, inside the structural call; they touch physics state only, never the ECS, except the
deferred add / remove of `scene::interpolated_transform` described in step 6 and `destroy_body`, R47):

- `ADDED` of `rigid_body`, any collider or `character_controller`: `mark_pending_create(entity)`, or
  `mark_rebuild(entity, SHAPE | PROPERTIES)` when a row already exists. A collider on an entity with a parent
  queues that child for `resolve_children` (3.4), and so does a body component, a `scene::parent` or a
  `scene::local_transform` that comes or goes on its way up. `joint` and `moving_platform` add or remove a record in
  their own list; removing a joint, or either of its bodies, takes the constraint down at once.
- `REMOVED` of a collider: `mark_rebuild(SHAPE)`, or `destroy_body(row)` when no body-defining component remains
  (`world.mask_of(entity)` minus the removed id). `REMOVED` of `rigid_body`: colliders remain -> rebuild as implicit
  STATIC, else destroy. `REMOVED` of `character_controller`: destroy the character and its inner body. Entity
  destruction fires `REMOVED` per column (`01_ecs.md` 3.1), but `world.mask_of(entity)` still holds every column
  while those observers run, so a body with more than one body-defining component would survive them;
  `observe_destroyed` (`on_entity_destroyed`) therefore destroys the body and the character of a destroyed entity.

`destroy_body(row)`: synthesise `EXIT`/`TRIGGER_EXIT` for every entry of `mActivePairs` involving `bodyId` into the
current step's event list (they are reported by the next `physics.contact_events`, so scripts see the exit one step
later, consistent with R6; each names the body's entity), erase those pairs, `BodyInterface::RemoveBody` +
`DestroyBody` (characters: inner body through the character, then `character = nullptr`), free the row, erase
`mRowOfEntity`; when the entity is still alive, `deferred.remove<scene::interpolated_transform>(entity)` so the
render pose stops following a dead body (R47). Late `OnContactRemoved` callbacks for unknown pairs are ignored.
When the body goes because its entity was destroyed, that entity is no longer alive when the exit is reported, so
consumers check `is_alive` before touching a participant (sweep F410). A body destroyed while its entity lives on
(its body components removed, a character swap, a rebuild that replaces it) names that live entity.

Amended 2026-12-22 (code sweep F416, F608). `destroy_body` no longer looks through the pair table, whose every walk
costs its whole capacity. Each row counts the table entries its body is part of (`activePairCount`, kept by `track_pair`
/ `untrack_pair`, through which every insert and erase goes). A body that is part of no pair looks at nothing; one that
is part of pairs is noted in `destroyedBodies`, and `flush_destroyed_pairs` ends the pairs of every noted body in one
pass, at the start of the next `step` and of `collect_contact_events`, each with its `EXIT` / `TRIGGER_EXIT` in order of
pair key. The exits reach the same collect as before.

`flush_pending_creates()` (start of `push_transforms`, main thread, world unlocked or locked read-only):

1. For each pending entity still alive: read its components; decide `kind` (CHARACTER if `character_controller`),
   `motion` (`rigid_body.motionType`, or STATIC when absent), `layer`, `isTrigger`.
2. `build_shape(entity) -> result<shape_build>` (below). Components that cannot make a body as they are (no collider, or
   none that makes a shape) park the entity (below; amended 2026-12-22, code sweep F061); one that waits for an asset
   stays pending and is re-examined next push; both count in `bodiesWithoutShape`; a pending entity with no body
   component at all is dropped.
3. World pose: `compose_world_pose(entity)` walks `scene::parent` + `scene::local_transform` to the root (O(depth), no
   allocation); position/rotation feed `BodyCreationSettings`, scale feeds the shape (`JPH::ScaledShapeSettings` when
   `scale != 1`; `Shape::IsValidScale` failures -> `INVALID_SHAPE_SCALE`, WARN, built unscaled).
4. `BodyCreationSettings s(shape, position, rotation, EMotionType, object_layer(layer, motion))` (`EMotionType` is the
   motion type, except `Kinematic` for a static trigger, whose velocities are created zero, P21) with `mUserData =
   entity.to_u64()`, damping, `mGravityFactor`, `mMaxLinearVelocity`, `mMotionQuality = LinearCast` when
   `CONTINUOUS_COLLISION`, `mAllowSleeping`, `mIsSensor`, `mFriction/mRestitution` from `physics_material` (0.5 / 0.0),
   `mAllowedDOFs` from the lock flags, `mApplyGyroscopicForce`, initial velocities from the component (a saved scene
   resumes) except for a STATIC body, which is created without one (amended 2026-12-23, #358: Jolt would keep it for the
   day the body is made to move), `mOverrideMassProperties = CalculateInertia` + `mMassPropertiesOverride.mMass = mass`
   when `mass > 0` (else `CalculateMassAndInertia`), `mCollideKinematicVsNonDynamic = isTrigger && motion == KINEMATIC`.
5. `CreateBody` per entity, then one `AddBodiesPrepare/AddBodiesFinalize` for the batch (`DontActivate` for STATIC
   and `START_ASLEEP`, else `Activate`; a static trigger is always added with `Activate`, P21). A null `CreateBody` ->
   `BODY_LIMIT_REACHED`, ERROR once per step, entity stays pending.
6. Rows: `mRecords[bodyId.GetIndex()] = {...}`, `mirror = rigid_body` (a STATIC row's mirror then holds no velocity,
   3.7), `lastPulled = pose`, `awake` from activation.
   `scene::interpolated_transform` is defined and registered by `scene` (`13_scene.md` 2.1) but added only by physics:
   the `ADDED` observer of a `DYNAMIC`/`KINEMATIC` `rigid_body` or of a `character_controller` enqueues
   `deferred.add<scene::interpolated_transform>(entity)`, and the first `pull` writes `previous = current = pose`, so
   nothing interpolates from the origin; a `rigid_body` that becomes `STATIC` or a destroyed body on a living entity
   removes it again (R47; `06_engine_loop.md` 3.2 describes the same rule). Past its first push an entity carries the
   component only while it has a body or a character (amended 2026-12-23, #349): scene propagation draws an entity that
   carries it from it alone, and only a body's pull writes it. So the push that finds no body for an entity takes it
   away, whatever motion type the entity asks for: `park` for components that make no shape, the waiting path for an
   asset that is not loaded or the body limit (which looks for the component first, so an entity that waits many pushes
   costs them no command), and `create_character` for a character that waits for room under `maxCharacters` or the body
   limit. Each adds it back, seeded with the pose of that moment, when the entity gets its body. The `ADDED` observer
   still gives it at once: a body that follows its transform has its poses written by the push, and a component that
   came with the commands of the push that makes the body would miss that body's first move. Two things follow. An
   entity moved between the arrival of its `rigid_body` and its first push is drawn at the earlier place until that
   push, and a body that follows its transform and got its body late (after being parked or waiting) does not
   interpolate its first move.
7. If more than `max(64, bodies / 20)` bodies were added since the last call, `PhysicsSystem::OptimizeBroadPhase()`
   (scene load path; cheap otherwise).

`build_shape(entity)`: collect colliders in a fixed order (box, sphere, capsule, convex, mesh; one of each type per
entity, as the ECS stores one component per type). A single collider with zero offset and identity rotation (`same_rotation` at the default 1e-6, P19) is the
leaf itself; otherwise `JPH::StaticCompoundShapeSettings` + `AddShape(offset, rotation, leaf)` (a collider change
rebuilds). Leaves: `BoxShapeSettings(halfExtents, min(convexRadius, minHalfExtent * 0.5))`, `SphereShapeSettings(radius)`,
`CapsuleShapeSettings(halfHeight, radius)`, `ConvexHullShapeSettings(points, count, convexRadius)`,
`MeshShapeSettings(vertexList, triangleList)`. A `ShapeSettings::Create()` error -> `SHAPE_CREATE_FAILED` with Jolt's
message; the body is built without that collider. Leaves are cached in `shape_cache` by `fnv1a64(kind, quantised dims,
asset uuid + version, scale)`; compounds are per entity; `collect_shapes()` drops entries with Jolt refcount 1.
Unloaded `asset_ref`s keep the body pending (`bodiesWithoutShape++`); `on_asset_reloaded` marks dependants `SHAPE` dirty.

**Waiting and parked entities** (amended 2026-12-22, code sweep F061, F058). An entity without a body is in one of two
states. It waits in the pending list when the next push may build it: it is new, an asset its colliders name is still
loading, or a limit refused it; the flush tries it every push. It is parked (a `parked_body` record and no pending
entry) when its components cannot make a body as they are: a `rigid_body` without a collider, or colliders none of which
makes a shape (a `mesh_collider` on a DYNAMIC body, a convex or mesh collider without an asset, a shape Jolt refused).
`build_shape` has logged why, once (a collider without an asset is an authored state and logs nothing), and a push does
nothing for a parked entity, so one mistake gives one WARN and not one per fixed step. What it failed with brings it
back to the pending list: a body component added or removed, a collider field or the motion type written with a new
value (the collider pass of 3.4 compares a stamped chunk's parked rows with their record), or the reload of an asset its
colliders name. Scale is not among them: it never decides whether a shape can be built. A command for a parked entity is
accepted and dropped like one for a waiting entity, `stats().bodiesWithoutShape` counts both states, and `validate()`
checks every parked marker against its record.

Rebuild (`SHAPE` dirty): `BodyInterface::SetShape(bodyId, shape, updateMassProperties = mass == 0, Activate)`.
`PROPERTIES` dirty: field diff against `mirror` -> `SetFriction`, `SetRestitution`, `SetGravityFactor`, damping via
`BodyLockWrite` + `MotionProperties::SetLinearDamping/SetAngularDamping`, `SetMotionQuality`. `MOTION` dirty ->
`SetMotionType(bodyId, type, Activate)` + `SetObjectLayer`. `LAYER` dirty -> `SetObjectLayer`.

Both the `MOTION` path and a `SHAPE` rebuild end in `sync_jolt_motion(row)` (P21), which sets the sensor flag,
`mCollideKinematicVsNonDynamic` (kinematic triggers only) and the Jolt motion type from `(row.motion, row.isTrigger)`: a
body that becomes static is put to sleep, one that starts to move is woken, a static trigger is made `Kinematic`,
activated and stopped (`SetLinearAndAngularVelocity(0, 0)`: the body may have been moving, and a static body keeps the
velocities it was created with), and a body that keeps its Jolt motion type keeps its sleep state. An implicit static
body that was no trigger has no motion properties (`mAllowDynamicOrKinematic = false`) and cannot become kinematic:
when a collider change turns it into a trigger the rebuild destroys it (exits synthesised) and queues it for creation,
which the flush of the same push performs.

**Collider and material edits on a live body** (amended 2026-12-22, code sweep F058). The collider pass at the start of
the push (3.4) compares every row of a stamped chunk with what its body was built from: `colliderSignature`, a hash of
the colliders' fields with the mesh of a convex or mesh collider taken by its asset id, and `surface`, the friction and
restitution Jolt holds. A row that differs is marked `SHAPE` or `PROPERTIES` and rebuilt in the same push; the other
bodies of the chunk are not touched. The same pass moves a root body made of colliders alone with its `local_transform`,
pose and scale, as it moves a `rigid_body` row (`follow_root_transform`). `isTrigger` is part of the signature, so the
rebuild sets the sensor flag (and replaces an implicit static body that becomes a trigger, as above). A `SHAPE` rebuild
wakes the body it is made on unless that body is static. A change of `isTrigger` alone on one collider at the origin
gets the same shape back from the cache, for which `SetShape` does nothing, so `apply_rebuilds` wakes the body itself. A
`PROPERTIES` rebuild wakes nothing for friction or restitution. The bodies that rest on a collider that shrank, moved or
became a trigger are woken by the push (3.9, "Supports that change"; amended 2026-12-23, #348). A body that already
touches a collider when it becomes a trigger in place gets the `EXIT` of the solid contact and then a `TRIGGER_ENTER`;
the reverse edit gives `TRIGGER_EXIT` and then `ENTER` (3.6; amended 2026-12-29, #461). Every distinct
collider size builds a leaf that `shape_cache` keeps until shapes are collected after a scene unload.

A rebuild that finds nothing to build destroys the body: the asset of its convex or mesh collider was cleared, or the
colliders that made its shape were removed and a `mesh_collider` on a DYNAMIC body is all that is left. Its contacts end
with `EXIT` and the entity is parked, so it does not go on colliding with a shape its colliders no longer describe. Only
a shape Jolt refused (`shape_build_result::refused`) leaves the body the shape it has, with the WARN, and only when no
other collider of the entity builds; with one that does, the body takes the shape of the colliders that build, as a new
body would. The row records the colliders, the scale and the assets they name, so the build is not run again until one
of them changes or one of those assets reloads. While the shape is refused, the collider's other edits do not reach the
body either, `isTrigger` included.

The `mesh_collider` rule holds for a motion type changed at run time (amended 2026-12-22, code sweep F412). For a body
with a `mesh_collider`, a `motionType` that changes to or from DYNAMIC changes the shape too, so the collider pass marks
`MOTION`, `PROPERTIES` and `SHAPE` together. A body that turns DYNAMIC takes its new shape first and every other body
its motion type first, so Jolt never holds a dynamic body with a mesh in its shape. When turning DYNAMIC leaves no
shape, the body is destroyed as it would not have been created: parked when the mesh was its only collider, pending
while another collider's asset still loads. Changing the type back brings the body back through the parked retry.

`apply_rebuilds` copies into the row's mirror only the `rigid_body` fields it applied (amended 2026-12-22, code sweep
F058): it runs before the `rigid_body` diff of 3.4, so a whole copy would hide a velocity or motion type written in the
same frame as a collider or material edit.

**Colliders on child objects** (P24, #448; `physics_world_parts.cpp`). `plan_child_colliders` walks at most 64 parents
up from an entity that has colliders but no `rigid_body` or `character_controller` that is on. The nearest parent with
a `rigid_body` that is on is the owner; a character on the way ends the search, and without an owner the entity is an
implicit static body. The local transforms on the way, with the owner's world scale, give the piece its
place and size in the owner's frame. Sheared axes or a zero scale give the piece its own size with
`INVALID_SHAPE_SCALE`; a rotation without a direction leaves it out (P25). `assemble` builds one `StaticCompoundShape`
per owner with one entry per object, the owner's own colliders first, so an entry's user data names the object a query
hit. The owner supplies mass, layer, and surface: a child's different `physics_material` gets one WARN and is not used,
and a `mesh_collider` piece is left out while the owner is DYNAMIC. Triggers on a child make a sensor body of their
own, and a collision group keeps it from the owner. A body whose own colliders are all triggers takes no solid child:
the child stays separate, with one WARN (`TRIGGER_PARENT`). A piece that is removed or switched off is out of
every query at once. The next push, or the next step if it comes first, rebuilds the compound without it and wakes what
rested on it.

**Rotations** (P25, #482). Every rotation that reaches a body or a shape goes through `checked_rotation`: a value that
Jolt calls normalised passes unchanged, any other finite one with a squared length above 1e-12 becomes the nearest
unit rotation, and the rest has no direction. Each local rotation on the way to the root is checked before it is
composed, and `collider_rotation` / `collider_pose` give the editor's overlay the same result. The component keeps
what was typed: a pull that finds the pose unchanged does not write it. An entity whose pose has no direction gets no
body, or its live body stays where the simulation has it, with one WARN (`INVALID_ROTATION`) until the value is good
again; a collider's own rotation without a direction leaves out that collider.

### 3.4 `physics.push_transforms` (PHYSICS_STEP, `MAIN_THREAD`, `before("physics.step")`)

```
clear mEvents (R6: the previous step's span dies here); mStats.contactEvents = 0
resolve_children(since)                         // which body each child collider belongs to (3.3, P24)
push_collider_changes(since)                    // collider, physics_material, local_transform chunks (3.3, F058)
apply_rebuilds (3.3); flush_pending_creates()   // rebuilds first: a body they replace is created in this push
for each chunk of view<const rigid_body, const scene::local_transform, maybe<const scene::parent>>
        .changed<rigid_body>(sinceVersion)
  or .changed<scene::local_transform>(sinceVersion):                 // chunk-granular, so compare per row
    row = mRowOfEntity[entity]; skip if none
    if rigid_body differs from row.mirror:                                         // order amended 2026-12-23, #349
        motion / layer differ -> apply_motion_type first: a velocity written with a change from STATIC is for the
            body the row becomes
        flags / mass / damping / gravityFactor / maxLinearVelocity differ -> apply_body_properties next: Jolt cuts a
            velocity to the locks and the speed limit in force when it is set
        velocities differ, row (by now) not STATIC -> SetLinearAndAngularVelocity (the user wrote them); a kinematic
            row that does not follow its transform notes a start (3.9)
        row.mirror = rigid_body; a STATIC row's mirror then holds no velocity and the entity is listed for the
            pull to write zero into its component (3.7, #358)
    pose = compose_world_pose(entity)
    if row.motion == KINEMATIC && KINEMATIC_MOVES_WITH_TRANSFORM:
        BodyInterface::MoveKinematic(bodyId, pos, rot, fixedDeltaTime)
    else if !nearly_equal(pose.position, lastPulled.position, TELEPORT_EPSILON)
         || !same_rotation(pose.rotation, lastPulled.rotation, TELEPORT_EPSILON):   // per component, P19
        teleport: SetPositionAndRotation(bodyId, pos, rot, Activate); lastPulled = pose
        interpolated.previous = interpolated.current = pose
    if pose.scale != row.lastScale: rebuild the shape at the new scale (allocates; editor-time operation)
characters (changed character_controller or local_transform; parented ones every push): authored fields differ ->
    rebuild in place; position differs from lastPulled -> teleport: SetPosition / SetRotation, carriedVelocity = 0,
    skipGroundCarry = true (P20); only the rotation differs -> SetRotation, the carrying stays;
    row.lastScale = pose.scale (no rebuild: the capsule is not scaled, the pull writes the scale into the
    render pose)
expire_kinematic_moves(): for each row the last push's MOVE_KINEMATIC moved, still KINEMATIC:
    the linear / angular velocity the move gave it -> 0, each unless a velocity of that kind was set since
    (written into rigid_body and seen by the component pass above, or a set_*_velocity queued after the move in
    that push); a row made dynamic since keeps its velocity; then the list is cleared. The commands below run
    after it, so a velocity or a new move queued for this push wins over the zero
push_hierarchy_rows(): the rows of hierarchyRows (a scene::parent, or KINEMATIC_MOVES_WITH_TRANSFORM), every push;
    the list is rebuilt only when such a row comes or goes (code sweep F417)
for each queued body_command in order (P9): AddForce / AddImpulse / AddTorque / SetLinearVelocity / ActivateBody /
    DeactivateBody / SetPositionAndRotation (+ interpolated reset; a static body, or one that moves with its
    transform, also gets the pose in local_transform, F414) / MoveKinematic(pose, fixedDeltaTime) (R49;
    records the row for the next push's expiry) / PhysicsSystem::SetGravity (R49) / character desired velocity;
    a command on a row
    that does not exist is kept one step while the entity is pending, else dropped (droppedCommands++);
    a command the row's kind cannot take (command_applies, P18) is dropped (droppedCommands++): the call
    refused it when the body existed, so this is one queued for a pending entity or one whose target
    changed kind since the call
mCommands.clear(); a push whose set_gravity commands leave another gravity than the one before them wakes every
    DYNAMIC body in order of body id (3.9)
settle_ended_moves(): a row whose move ended and that got no new move and no velocity clears its moving flags (3.9)
connect_sensors(): the sensor of a child and its owner stop seeing each other, once both have a body (P24)
push_joints(): connects, tunes, or takes down the joints, now that every body is where the step finds it (below)
wake_resting_bodies(): the bodies resting where a changed body was or now is are woken, once (3.9)
```

A `move_kinematic` lasts one fixed step. Jolt's `MoveKinematic` sets the velocity that reaches the pose in one step
and keeps it, so without the expiry the body would go on past the pose on every later step, and with three or more
fixed steps a frame the error would grow each frame until Jolt's broad-phase (QuadTree) bounds assert ends the
process. The zero runs after the component pass, so a velocity written into `rigid_body` since the move keeps its
kind, and before the commands, so a new move sets its own velocity after the zero: a platform moved by one call
each frame or each fixed update behaves as before at one step a frame.
The row's mirror is left alone: the component still holds the moved velocity the last pull wrote, which must not
read as a change to push back, and the pull after the next step writes the zero into `rigid_body`. A body made
dynamic before that push is no longer being moved and keeps the velocity its component showed at release
(amended 2026-12-11, code sweep L-hands-1).

**Joints** (P22, #447; `physics_world_joints.cpp`). `push_joints` goes through the joints in order of their holder's
id. A joint connects when its settings are valid, both ends have a solid body that is no character, the two are
different and one of them is DYNAMIC; a joint to the world has Jolt's fixed body as its second end. The poses of that
push are the neutral frame that limits and springs count from. The frame survives a new shape and a new centre of
mass, and, except for a `DISTANCE` joint, a switch off and on while the ends still fit within 1 cm and 1 degree (a hinge
may have turned, a slider have moved along its axis); a change of the ends, the kind, the axis, or an anchor takes a new
one. Limits, drives, springs, and forces are changed on the live constraint and wake both bodies. A `SPEED` drive keeps
its bodies awake until its stop, and a fast hinge raises the angular speed limit of its bodies while it is connected.
Connected bodies share a collision group, `joint_filter`, which drops their pair before the narrow phase until the last
joint that asks for it is gone; queries still find both. When one end loses its body, the joint is taken down before the
body, the other end wakes, and the joint waits.

The call side of P18 (`physics_world::state::queue`): `WRONG_THREAD`, then `INVALID_ARGUMENT` for a non-finite
value or a pose whose rotation has no direction (P25), then `NO_BODY` when there is neither a row nor a pending
entry, then, when a row exists,
`command_applies(command, target_of_components(entity))` or `WRONG_BODY_KIND` (`NOT_A_CHARACTER` for
`character_move` in both places), then `COMMAND_QUEUE_FULL`.

A pending prefab child may already have a disabled ancestor before the scene adds `inactive`. A native
command can still enter the queue in that interval. Creation checks the ancestors. The C# bindings check
the parent links at the call when the child has no live body (15, section 3.2).

| Command | static, colliders alone | kinematic | kinematic, moves with transform | dynamic | character |
|---|---|---|---|---|---|
| `add_force(_at)`, `add_impulse(_at)`, `add_acceleration`, `add_velocity_change`, `add_torque`, `add_angular_impulse` | no | no | no | yes | no |
| `set_linear_velocity`, `set_angular_velocity` | no | yes | yes (the next push re-poses the body from its transform) | yes | no |
| `move_kinematic` | no | yes | no | no | no |
| `teleport` | yes | yes | yes | yes | yes |
| `wake`, `sleep` | accepted, no-op | yes | yes | yes | accepted, no-op |
| `character_move` | no | no | no | no | yes |

`compose_world_pose` reads other entities' `local_transform` (ancestors). Push is `MAIN_THREAD` in a stage whose
other systems may not write `local_transform` (scheduler conflict rules), so the reads are race-free. Change
detection is chunk-granular (`01_ecs.md` D5); the field diff makes it exact per row.

### 3.5 `physics.step` (PHYSICS_STEP, `MAIN_THREAD`, `after("physics.push_transforms")`)

```
CONJURE_ASSERT(core::jobs::is_main_thread()); mStepping = true
dt = context.frame().fixedDeltaTime
if there are platforms: gather_riders()                                // which loads stand on which (P23)
for each CHARACTER row (table order = creation order, deterministic):
    settings = ExtendedUpdateSettings{ stickToFloor ? (0, -stepHeight, 0) : 0, walkStairs ? (0, stepHeight, 0) : 0 }
    velocity = queued character_move, else component.velocity          // the character's own (P20)
    grounded = character->GetGroundState() == OnGround                 // as the last update left it
    repositioned = row.skipGroundCarry
    if repositioned: row.skipGroundCarry = false                       // teleported: carriedVelocity is zero
    else if not rideMovingGround: row.carriedVelocity = 0              // the ground's vertical speed counts as 0 too
    else if grounded: character->UpdateGroundVelocity()
                      row.carriedVelocity = horizontal part of character->GetGroundVelocity()
    else if ground state is OnSteepGround or NotSupported: row.carriedVelocity = 0   // ground that does not carry
    if APPLY_GRAVITY: grounded ? (vertical follows the ground's unless 0.1 m/s faster upwards: a jump)
                               : velocity += gravity * dt              // 'grounded' is stale after a teleport
    velocity += row.carriedVelocity                                    // kept while InAir: a jump keeps it
    a jump, or a step off found after ExtendedUpdate: whenLeavingAPlatform decides what it keeps (below)
    velocity = character->CancelVelocityTowardsSteepSlopes(velocity); character->SetLinearVelocity(velocity)
    if not repositioned and velocity.dot(up) <= 0: filter resting loads and skip stairs if carrying one
    start = character->GetPosition()
    character->ExtendedUpdate(dt, gravity, settings, broadPhaseFilter(layer), objectFilter(layer),
                              ignoreInnerBody, {}, *tempAllocator)
    character->SetListener(nullptr)
    row.stepVelocity = horizontal part of (character->GetPosition() - start) / dt
if there are platforms: carry_riders(dt)                               // the impulses, before Jolt solves (P23)
error = physicsSystem->Update(dt, settings.collisionSteps, tempAllocator.get(), &mJobSystem)
if error != EPhysicsUpdateError::None:
    mStats.updateErrors++; rate-limited WARN naming ManifoldCacheFull / BodyPairCacheFull / ContactConstraintsFull
mStepping = false
```

Characters update before the body step so their pushes on dynamic bodies resolve in the same step (Jolt's sample
ordering); updates are sequential in v1. `physics_world::step(f32)` is the entry used by the system and by tests.

**Leaving a platform** (P20, #478). `step_characters` reads `rideMovingGround` and `whenLeavingAPlatform` in every step,
so a script may set them just before a jump. `KEEP_SIDEWAYS_SPEED` adds nothing to the two rules above. For the other
three any upward velocity that is not the one the last step wrote is a jump, so a lift's own rise handed back through
`character_move` never starts one. `KEEP_ALL_SPEED` adds the ground's vertical speed to the jump,
`KEEP_ALL_BUT_DOWNWARD_SPEED` only while the ground rises, and `DROP_SPEED` clears `carriedVelocity` and follows a lift
that stops. A step off the edge is known only once the character has moved, so the choice then changes the velocity it
goes on with, not the move just made. The capsule slides over the rounded edge on the way off: the two `KEEP_ALL`
choices go on carrying there while it touches the same body (`carrier`), and never on another body's slope.

**Loads of a moving platform** (P23, #478; `physics_world_platforms.cpp`). `gather_riders` asks the narrow phase, for
every awake platform in entity order, for the solid dynamic bodies that touch it with a contact normal within 45
degrees of up, then for what stands on those; bodies joined to the platform are no loads unless the joint lets them
collide. A load found twice stays with the shortest way down, then with the support it stands on more squarely, then
with the lower entity id. `carry_riders` then gives each load its mass times the change of the platform's velocity at
the contact since the last step, before `Update`, so friction only has to deal with what is left. A dynamic platform
takes the opposite impulses, solved once for all its loads, and the speed that a sliding load's friction gave it is not
handed back. For a character the change comes from the way it really moved. A teleport, a new centre of mass, or a
component switched on starts from the present velocity, so none of them kicks a load. `README.md` has the records behind
this.

**Bodies on a character's head.** A solid dynamic body can ride a character of positive mass if its resolved mass
is at most the character's and the normal from the capsule to the body points upwards within
`maxSlopeAngleRadians` of up. A body with zero inverse mass remains an obstacle. Before a level or descending
move, `rider_filter` checks the previous virtual contacts at or below zero separation against the inner body's
last contact pairs and the current bodies. It rejects those loads in `OnContactValidate` for this move. Jolt
keeps the rejected contacts available for the next step. This lets the character walk without wedging the
capsule between the floor and a crate. The load blocks the upward part of a stair step. Jumps and rising lifts
keep overhead collisions, and a move to a new position through a teleport invalidates the old contacts.

The inner capsule stays solid. The character has already moved, so friction uses its actual horizontal
displacement divided by the step duration, including any movement of the ground. A wall that stops the
character also stops it driving a crate forwards. During `PhysicsSystem::Update` the collector reads the rows
until the jobs join. For new and continuing contacts that pass the same mass and normal checks, it sets
`mRelativeLinearSurfaceVelocity` before applying the event budget. Jolt takes body 2's surface velocity minus
body 1's, so the character contributes a negative velocity as body 1 and a positive velocity as body 2.
Friction limits the acceleration of the load. A crate touches the round head at one point, so friction there turns
it: a tall crate tips off once the character walks. The engine adds no speed of its own to hold a load in place.
The filter needs `WALK_UNDER_OBJECTS`. Without it a load wedges the character between itself and the floor.

### 3.6 Contact collection and `physics.contact_events` (FIXED_END, `MAIN_THREAD`)

Amended 2026-12-29 (#461, P11). A continuing trigger consumes no ordinary stay record. A change
between solid and trigger needs the old exit before the new entry, even if the latter must wait.
The owner thread can request `trigger_stays()` after collection. It sorts active trigger pairs by
body pair key, omits pairs with a transition, and returns at most `maxContactEventsPerStep` pairs.
This separate limit leaves the event budget intact. Stays past it count in `droppedContactEvents`
once per step and produce a rate-limited warning. The view expires at the next call or push.

`jolt_contact_listener` (`contact_collector.h`): `OnContactValidate` returns `AcceptAllContactsForThisBodyPair`;
`OnContactAdded/Persisted(body1, body2, manifold, settings)` append
`raw_contact { u32 bodyA, bodyB; u8 subShapeKind (ADDED/PERSISTED); vec3 point = manifold.GetWorldSpaceContactPointOn1(0);
vec3 normal = manifold.mWorldSpaceNormal; u8 pointCount; f32 impulse; }` to `mBuffers[job_system::thread_index()]`
(`std::vector<raw_contact>` reserved to `maxContactEventsPerStep`, `push_back` only while `size() < capacity()`,
else `droppedContactEvents++`); `impulse` is computed in `OnContactAdded` only, when `estimateContactImpulses`,
with `JPH::EstimateCollisionResponse(body1, body2, manifold, result, settings.mCombinedFriction,
settings.mCombinedRestitution)` summing `result.mImpulses[i].mContactImpulse`. `OnContactPersisted` skips ordinary
sensor persists except for a kind change or contact repair. A body in a static trigger persists
in every step, asleep too (P21), which would spend one record of the budget per body and step. `OnContactRemoved(subShapePair)` appends
`{ pair.GetBody1ID(), pair.GetBody2ID(), REMOVED }`. Bodies are never dereferenced in `OnContactRemoved` (Jolt forbids it).

Amended 2026-12-22 (#298). The listener appends to `mBuffers[job_system::current_parallel_slot()]`, not to the
buffer of `thread_index()`. The job adapter runs the step through `parallel_for_slots` (`10_core.md` 2.7): the caller,
which runs `PhysicsSystem::Update`, has slot 0, and each thread that runs a helper range, a worker or a thread outside
the pool helping in a `wait`, has its own slot for the whole step, which the synchronous Jolt callbacks read. Before,
such a waiter read `thread_index()` 0 and wrote into the caller's buffer while the caller's thread did too. The buffers
number `parallel_slot_count(workers + 1, 1)`, which is `worker_count() + 1` (`jolt_job_system::contact_slot_count()`),
each reserved to `maxContactEventsPerStep`; the global limit and Jolt's maximum concurrency (P2) are unchanged. With no
workers the step still enters the dispatch inline, so a step nested in another slotted body records
into its slot 0. A record whose slot has no buffer asserts and is dropped and counted. `step()` grows the buffer set
(`contact_collector::ensure_slots`) when workers were added since the last step, and the set never shrinks. Change the
worker count only between steps.
`jolt_activation_listener::OnBodyActivated/Deactivated(bodyId, userData)` stores `mRecords[index].awake` (relaxed).

`collect_contact_events()` (main thread, after the step):

1. Concatenate the per-slot buffers into `mRawMerged`; keys `(u64(bodyA) << 32) | bodyB`, values = raw indices;
   `core::radix_sort_u64(keys, values, scratchKeys, scratchValues)` (stable, caller scratch, allocation-free).
2. Walk runs of equal key; per run update `mActivePairs[key]`: `ADDED` -> `subShapePairs++`, `REMOVED` ->
   `subShapePairs--`, `PERSISTED` -> nothing. Emit:
   - pair absent before the run and `subShapePairs > 0` after it -> `ENTER` (`TRIGGER_ENTER` if either row
     `isTrigger`), `point/normal/impulse/contactCount` from the first `ADDED` record (impulses summed, points counted);
   - pair present before and still > 0 -> `STAY` (bodies only; triggers emit nothing while overlapping);
   - `subShapePairs == 0` after the run -> `EXIT`/`TRIGGER_EXIT` (after the ENTER if both happened), pair erased.
   `entity` and `layer` fields come from the rows (destroyed bodies already got their synthesised exits in 3.3; unknown
   indices are skipped).
3. Clear the per-slot buffers. The result is sorted by construction (key order, then kind order).

Sleeping (P21): Jolt keeps a contact only while one body of the pair is active, so it fires `OnContactRemoved` when the
last active one falls asleep and `OnContactAdded` when one wakes. A resting stack of solid bodies therefore reports
`EXIT` once at sleep and `ENTER` once at wake although nothing parted (Unity does not: it sends no `OnCollisionExit` at
sleep; here the behaviour is kept and documented, and a body whose contacts must stay reported clears
`ALLOW_SLEEPING`); counting tests disable `ALLOW_SLEEPING`. Triggers differ. A static trigger is an active kinematic
sensor, so its pair with a body that falls asleep keeps being found every step: no `TRIGGER_EXIT` at sleep, no second
`TRIGGER_ENTER` at wake, and a body that is asleep when the trigger is created or teleported over it gets its
`TRIGGER_ENTER`. A kinematic or dynamic trigger behaves the same while it is active; asleep (`START_ASLEEP`, `sleep`) it
pairs with active bodies only.

Amended 2026-12-22 (#298). `stats.droppedContactEvents` adds up two causes, counted apart. A full budget drops a raw
record past `maxContactEventsPerStep`, a merged record or event past it, or a synthesised exit past it, since each of
those buffers is sized by the setting; the raw-record and event-buffer overflows give a rate-limited WARN that names
the setting, and only this cause is helped by raising it. A raw record whose participant slot has no buffer is a sizing
error of the collector, not a full budget: it asserts in Debug and Development, and otherwise the record is dropped
without using the budget, still counted in `droppedContactEvents`. The listener keeps the first invalid slot and the
valid range at that moment, and after the join, outside Jolt's locks, the owner logs a rate-limited ERROR naming them
and the number of slot drops (section 6). No drop of either kind goes uncounted.

**The contact budget** (amended 2026-12-22, code sweep F063). `maxContactEventsPerStep` limits what one step keeps and
reports: each slot's records, the merged records and the events. A step that makes more records keeps the ones that rank
first (`ranks_before`): a full slot keeps its smallest in a heap, and `contact_collector::merge_into` takes the smallest
of all slots, so the choice does not depend on the threads or the worker count. ADDED and REMOVED records rank before
PERSISTED ones, whose order is a hash of the body pair and a salt that changes every step, so a short budget costs
`STAY` events first, and not always the same pairs'. Events follow the same rule: when the event buffer is full, `STAY`
events of the step give way to `ENTER` and `EXIT` (`reserve_transitions`), and when none is left the pair keeps its
state and a later step reports the event. `droppedContactEvents` counts what the budget keeps out, a late `ENTER` or
`EXIT` once for each step it waits (a trigger pair that a full pair table keeps out once), with a rate-limited WARN.

The pair table has `pairTableCapacity = max(maxBodyPairs, maxContactEventsPerStep)` entries, set in one place, and the
exits owed to destroyed bodies have room for every entry. Neither setting bounds the pairs Jolt tracks: its body pairs
share one store with its contact manifolds, so it holds pairs past `maxBodyPairs` without an error. When more pairs
touch at once than the table has entries, pairs that ended and still wait for their `EXIT` included, further pairs are
reported once a contact has ended, and a WARN names the setting to raise. At the defaults the table takes 2.5 MiB, the
exits of destroyed bodies 3.5 MiB and the sweep's key list 0.5 MiB. The walk visits the table in hash order, so
`collect_events` looks up the pairs of its next 64 runs together, and a run that follows an insert or an erase looks its
pair up again.

**Repair after a loss.** The counts of sub-shape contacts are exact as long as no ADDED or REMOVED record was dropped.
After a step that dropped one, `sweep_pairs` asks Jolt about every pair of the table
(`PhysicsSystem::WereBodiesInContact`): the pairs that ended get their `EXIT`, and the others are marked approximate and
ask Jolt again whenever one of their contacts is removed. A pair in contact without being in the table (its ADDED record
was dropped, or its `ENTER` found no room) is found through its PERSISTED records: while `contactsUntracked` is set and
the table has room, the listener ranks such a record as a transition, and the walk turns it into the pair's `ENTER`. A
pair new to the table is counted exactly when no earlier step left a pair out of the table, this step dropped no ADDED
or REMOVED record and the pair has an ADDED record; otherwise Jolt says whether it goes on, and it is skipped only when
it is over and none of its contacts began in this step. So a contact that starts and ends within one step, which several
collision steps make possible, reports both events in that step when there is room for the two, and neither when there
is not. While the table is full, the listener drops and counts the PERSISTED records of the pairs it does not hold. The
sweep walks the whole table, which costs its capacity, and runs only after a lossy step; nothing in the pass allocates.

What holds whatever the budget is the order: no `STAY` or `EXIT` comes without the pair's `ENTER` before it, and an
`ENTER` that was reported gets its `EXIT`. What a short budget costs is whole contacts. One that ends before its late
`ENTER` was reported gets neither event, and so does one whose body is destroyed first. A pair that parts and touches
again before its late `EXIT` was reported counts as one contact, without that `EXIT` and the second `ENTER`. And a late
`ENTER` has impulse 0, since only an ADDED record carries the estimate; when another part of the same body makes contact
in the step that reports it, the event has that part's impulse, point and normal. Further limits: Jolt links a contact
that only continuous collision detection found to no body pair, so with more than one collision step a fast body's pair
can get an `EXIT` and a new `ENTER` on a repair step, or later in a contact that was reported or checked during one; a
new contact's `ENTER` is served before the `EXIT` the sweep owes an older pair, so under a lasting overload exits wait
until new contacts slow down; and when Jolt's own caches overflow (`maxBodyPairs`, `maxContactConstraints`) Jolt reports
no contact for the pairs it could not store, and neither does this.

**Records of one sub-shape pair** (amended 2026-12-22, #116; 2026-12-23, #349). A sub-shape pair can have several
records in one step: a body with continuous collision detection can have an ordinary and a continuous contact for it,
and with more than one collision step every contact has one record per collision step; with three or more a pair can
begin, end and begin again in one step. The two sorts of step 1 leave such records in the order the slot buffers were
joined in, so the walk orders them itself, by rank, kind and values (`order_repeated_records`, with the order the
budget already ranks records by). Only a body pair with more than one record is looked at, so a scene of single
contacts pays one comparison per pair. An event takes its point and normal from the first record in that order, which
is not the latest in time, and its impulse from the sum of them; the event is then the same for every worker count and
on every run (7). A pair that begins twice in one step (a ball that bounces within it) reports one `ENTER` with the
impulses of both hits added up, and an `EXIT` as well when the contact is over at the end of the step; a pair that was
in contact, parts and touches again within one step reports only a `STAY`, so that bounce is not in the events.
`contactCount` adds the points of every record of the step: with N collision steps a resting pair's `STAY` counts each
of its points N times, and a double begin counts the points of both contacts.

### 3.7 `physics.pull_transforms` (FIXED_END, PARALLEL, `before("physics.contact_events")`)

Declared access: writes `scene::local_transform`, `scene::interpolated_transform`, `rigid_body`, `character_controller`;
reads `scene::parent`. The view is `view<rigid_body, scene::interpolated_transform, scene::local_transform, maybe<const scene::parent>>`
plus a second pass for characters.

```
parallel over chunks (context.parallel_for_chunks):
    for each row: record = row of entity (mRowOfEntity lookup, read-only after push)
        if record.motion == STATIC: skip                    // its velocity is cleared after the passes (#358)
        if KINEMATIC with KINEMATIC_MOVES_WITH_TRANSFORM:   // the push writes its poses
            its velocities differ from what rigid_body shows -> write them into rigid_body and the mirror; next row
        if !record.awake and record.mirror.isSleeping: continue   // already written as sleeping: one branch per body
        BodyInterfaceNoLock::GetPositionAndRotation(bodyId, position, rotation)   // no step runs; NoLock is safe
        interpolated.previous = interpolated.current; interpolated.current = {position, rotation, current.scale}
        record.lastPulled = interpolated.current
        rigid_body.linearVelocity / angularVelocity = Get*Velocity; isSleeping = !awake
        record.mirror takes these three fields and no other (#349)
        if parent is null: local_transform.position/rotation = current (scale untouched)
        else: push the row index into the per-grain "parented" list (small_vector<u32, 16>, arena overflow)
serial tail on the calling thread: for each parented row, parentWorld = compose_world_pose(parent);
    local = parentWorld.inverse() * current (scale kept); a parented row that follows its transform gets its
    velocities as above
clear_frozen_velocities(): each entity the push listed whose row is still STATIC and whose rigid_body shows a
    velocity gets zero written into it (#358)
characters (serial, calling thread): position = character->GetPosition(); ground = GetGroundState(); groundNormal;
    groundEntity from the ground BodyID's row; velocity = GetLinearVelocity() - row.carriedVelocity (P20: Jolt keeps the
    velocity the step set, so this is the character's own again); same interpolated/local write as a root, with
    scale = row.lastScale
```

The serial tail exists because a parent may itself be a dynamic body whose `local_transform` another grain is writing;
roots (the overwhelming case) stay parallel. Writing `local_transform` stamps the chunk, so `scene.propagate_transforms`
recomputes `world_transform` and the interpolated `render_world_transform` (`06_engine_loop.md` 3.2); push (3.4) does
not mistake that write for a teleport because it compares against `lastPulled`.

**What the pull takes as applied** (amended 2026-12-23, #349). The pull takes into a row's mirror what it wrote itself,
the two velocities and `isSleeping`, and no other field. A motion type, layer, flag, mass, damping or gravity factor
that a system wrote between the step and the pull (in `PHYSICS_STEP` after `physics.step`, or in `FIXED_END` before the
pull) still differs from the mirror when the next push compares the two, and is applied then. For a body that is awake
the pull overwrites the velocities and the `local_transform` written in that window, which is what the pull is for, so
only part of such a write arrives: a body made `KINEMATIC` there keeps the speed it had, and one made `STATIC` stays
where it was. A change of motion type made in that window needs `set_linear_velocity` or `teleport` beside it. A body
that was already asleep is skipped by the pull and keeps what was written.

**The velocity a component shows** (amended 2026-12-23, #358). The push finds a written velocity by comparing the
component with the mirror (3.4), which is right only while the component shows the velocity the body has. Two kinds of
body change their velocity without the simulation, and both are written back:

- A STATIC row shows zero. Its mirror holds no velocity, whatever its component says (`note_frozen_velocity`, wherever a
  STATIC row's mirror is set: a new body, the push's comparison, a rebuild), and `clear_frozen_velocities` writes zero
  into the component after the passes. The push lists the entity for it, because the push only reads `rigid_body` and a
  STATIC entity is not in the pull's view.
- A body that follows its transform shows the velocity of its last move, written when it differs from what the component
  shows. The component is asked, not the mirror: `teleport` and the two velocity setters change the body and the
  mirror together, so against the mirror nothing would differ after them, and the component would go on showing the
  velocity of the last move, which a release one step later would give back to the body. After a `teleport` such a
  body shows zero, and after a setter the velocity it set.

For a game this means: a velocity written with the change from STATIC always arrives, the one the body had before it was
frozen included; a body released with nothing else written starts at rest; a velocity written to a STATIC body, or
authored on one, is dropped; and a carried body that is let go keeps the velocity of its last move, as a thing that is
thrown does, unless another is written with the change, while one that was teleported shows no velocity from the pull on
and, let go a step later, starts at rest where it was put (a DYNAMIC body then falls as usual). The component is right
from the pull on, which in the scheduler is the same fixed step: a caller that pushes twice with no pull between sees
the old velocity in a frozen body's component for that long, and a motion type written alone then releases the body with
it.

### 3.8 Queries

Switching off an object removes it immediately from rays, overlaps, and shape casts. After switching it back
on, the next push returns it to queries.

All `const`, callable from any thread while no push, step, or pull runs (`STEP_IN_PROGRESS` assert + empty result
otherwise). Rays and sweeps normalise direction and clamp distance at 1e6 m, including positive infinity.
A non-positive distance, invalid origin or direction, or unusable rotation misses (P25). A hit names the owner in `entity`
and the object of the collider in `part` (P24), read from the outer entry of the compound.

- Both ray paths hit either side of a triangle. `raycast` takes the closest hit. It switches to a
  `span_ray_collector` with one slot when an ignored child or a retired piece needs filtering.
- `raycast_all` looks through the scene. The collector keeps the nearest hit per owner and part, including
  when several triangles or colliders belong to one part. A ray from outside a closed mesh reports the
  entry once. A ray from inside can hit the exit. Two different children of one body can both appear.
  A full span drops its farthest hit for a closer one. Insertion sort by fraction puts the nearest first.
  The return value counts the hits written.
- `overlap_sphere/overlap_box`: embedded `JPH::SphereShape` / `JPH::BoxShape` (`SetEmbedded()`, stack lifetime),
  `CollideShape(&shape, Vec3::sOne(), centerOfMassTransform, CollideShapeSettings{}, center, collector, ...)`; one
  entity per body (the collector deduplicates `mBodyID2`), and in the optional `parts` span the object it overlaps: the
  owner itself if its own collider does, else the child with the lowest handle.
- `shape_cast` uses a unit direction scaled by the clamped `maxDistance`. The closest hit has
  `distance = fraction * maxDistance`.
- Filters: `layer_mask_object_filter`, `broad_phase_mask_filter` (3.2), and `query_body_filter`, which leaves out the
  body of `filter.ignore`, and sensors unless `includeTriggers`. A child that joined a body has no body of that id for
  its solid colliders, so the collectors pass over its pieces. Entities come from `Body::GetUserData()`.

For Edit queries `query_snapshot(layers)` builds a separate world from the current colliders without a step.
Its owner must discard it after changes and before the shared jobs stop. The pointer returned by
`editor_context::query_physics()` is borrowed. Finish before the next request, edit, or frame. Each Edit
read checks the project file again for layers and can fail even when a snapshot exists.

Amended 2026-12-29 (#461). `shape_cast_all` keeps one hit per part, its nearest. A short output span holds
the nearest parts. Order by distance, decreasing depth, full handles, and geometry. A second pass at a
zero-fraction start refines depth and normal where possible, keeping plain touches if refinement misses them. The closest
cast stays single pass. Native code returns the number written. The binding counts within a scratch span
of at least 1,024 hits. Queries can exclude an owner or a single joined part independently of contact rules.

### 3.9 Sleeping and activation

Amended 2026-12-29 (#461). A symmetric `ignore_collision` pair covers both subtrees, including
sensors and independently simulated children. Changing it refreshes contacts and cached rejections.
A reparented support can wake sleepers within contact reach on the other side of the rule. Resolve
these changes for existing bodies before queued sleep. Honour `START_ASLEEP` on newly created bodies.
A character standing `ON_GROUND` on a support that becomes ignored leaves it by its
`whenLeavingAPlatform` rule, so it can keep the support's speed. Any other contact passes on none.

`is_sleeping(entity)` reads the row's `awake` atomic and is true for every static row; `wake`/`sleep` queue
`ACTIVATE`/`DEACTIVATE` commands, which do nothing on a static row; `active_body_count()` =
`PhysicsSystem::GetNumActiveBodies(EBodyType::RigidBody)` less the static triggers, which Jolt keeps active (P21) and
the engine counts as static (the world keeps their number). Thresholds come from `physics_settings`; `ALLOW_SLEEPING`
off per body disables sleep for that body only.

**Supports that change** (amended 2026-12-23, #348). Jolt wakes a sleeping body only through a contact with a body that
is awake; `SetShape`, `SetPositionAndRotation`, `SetObjectLayer`, the sensor flag and `RemoveBody` wake nobody but the
body they are called on. So `physics_world` wakes what rested on a body it changed. Every place that makes such a change
reads the body from Jolt before and after it (bounds, pose, shape, layer, solid or sensor) and notes the space the body
left and the space it took, as one box when the two overlap: `destroy_body`, `teleport_row`, the `teleport` command, the
shape branch of `apply_rebuilds` (where the trigger flag changes too) and `apply_motion_type` (the layer). A body that
was a trigger and still is one notes nothing, since nothing rests on a trigger, and neither does a body that is as it
was. `wake_resting_bodies` then asks the broad phase for the moving bodies in each noted box, grown by the distance at
which Jolt sees two bodies touch (`speculativeContactDistance + penetrationSlop`). It keeps those that are DYNAMIC, no
trigger and on a layer that collides with the noted one, leaves out the body the note is about (what changed it woke it
where that was needed, so a body teleported and put to sleep in the same push stays asleep), sorts them by body id and
wakes them with one `ActivateBodies` call, so the order of Jolt's active list does not depend on the order of the
changes (P16). `push_transforms` runs the pass once, at its end; a body destroyed outside a push (its entity destroyed,
its last body component removed) runs it at once; the teardown of `detach` notes nothing. The lists are reserved at
construction for up to 1,024 entries and keep what they grow to, so a push allocates only when it notes or wakes more
than they have held.

- **Calm and awake bodies are taken too.** Jolt puts an island to sleep as a whole, so a crate on a kinematic plate
  without `ALLOW_SLEEPING`, or one whose neighbour still moves, stays awake with a sleep timer that ran out long ago,
  and on any floor the timer has nearly run out in the last steps before a body sleeps. Such a body would fall 3 mm in
  its first step without its support and go to sleep there, in the air. `ActivateBodies` also starts the timer of a body
  that is awake anew.
- **A character's inner capsule** keeps a resting crate awake. Destroying the character, switching it off,
  teleporting it, moving it through its transform, or rebuilding it with a different radius, height, padding,
  or layer notes the old support. Waking the crate resets its sleep timer so it can fall and settle on the floor.
  A turn in place notes the old support only when the dot product of the old and new capsule axes is below
  `0.99999`. This allows about a quarter of a degree per step. Rounding during yaw cannot trigger a search,
  and a slower tilt keeps the crate in contact and awake.
- **A kinematic body that starts to move** is noted as well: its contact wakes a rider that sleeps and does nothing for
  one that is awake and calm, so a lift without `ALLOW_SLEEPING` that went down at 1 m/s or more left its crate in the
  air. The push in which the body starts to move notes the space it is in (`note_kinematic_start`). The row keeps one
  flag for the linear and one for the angular half, set from the velocity the body gets: from the transform it follows,
  `move_kinematic`, `set_linear_velocity`, `set_angular_velocity` or `rigid_body`. A body moves when a point of it is
  faster than twice `pointVelocitySleepThreshold`, the speed above which nothing that rides on a body that keeps going
  one way can be calm. A body that keeps moving is noted once, at its start, so moving plates cost the pass nothing
  however many there are. That counts on a transform that changes before every push: a plate moved once a frame stands
  still in the second fixed step of a frame that runs two, so the next frame's push is a start again and what lies in
  its bounding box is woken and reports `ENTER` anew. Such plates belong in the fixed update. A move that ended without
  a new one clears the flags (`settle_ended_moves`, after the commands), and so do a teleport, `sleep()` and a new
  motion type.
- **The body's own state.** A DYNAMIC body is woken when its layer, its `gravityFactor` or its lock flags change. When
  the gravity that a push's `set_gravity` commands leave differs from the one before them, the push wakes every DYNAMIC
  body, in the order of the body ids. It asks once, after the commands, so two systems that set the gravity in turn and
  end on the old value wake nobody.
- **What it costs.** The space searched is the bounding box of the whole body before and after the change, so a turned
  bar, an L shape or a mesh collider reaches more than it touches, and a large static collider that is edited every
  frame keeps every body in its box awake. A body the pass wakes reports its contacts as any body that wakes does:
  `ENTER` when it wakes, `EXIT` when it sleeps again. A `sleep()` queued in the push that changes a body's support, or
  the gravity, is undone, because the pass runs after the commands.
- **A dynamic support moves away (#361).** Shooting the bottom crate out of a stack can leave the others
  asleep in mid-air. The solver itself can supply the speed, for instance when a ball hits the crate.
  `OnContactRemoved` saves just the two full body ids in the caller's slot. After all jobs join, the owner
  sorts and deduplicates the pairs. It skips stale ids, triggers, non-dynamic bodies, two sleeping bodies,
  and any pair still in Jolt's final contact cache, even on a different part of a compound.
  An active support can leave sideways or turn away. Test the point of its oriented bounds nearest the
  other body's centre. It must be level with or below that centre along the load's gravity. A negative
  `gravityFactor` reverses this direction. Zero keeps the world's direction. Its speed and its rate
  of separation from the centre must both exceed twice `pointVelocitySleepThreshold` (0.06 m/s by default).
  The owner wakes the loads in body id order before the pull. This restarts an awake body's timer too.
  The owner checks empty slot lists when nothing ends. Each slot and the merged list have room for
  `maxContactConstraints` removals, independent of the event budget. Above that total in one update,
  including all collision steps, the owner warns and skips this wake pass for the whole batch.
- **Not covered.** A new body is not noted, so a static body created where a body sleeps leaves it asleep inside (a note
  per new body would wake every `START_ASLEEP` body at scene load). A body that changes motion type notes nothing. A
  sleeping KINEMATIC body is left asleep. A kinematic body that shakes within about 3 cm and then drops
  counts as moving while what rides on it goes calm, so its drop is no start. The dynamic check can miss
  a support that has already stopped when the last contact ends. A neighbouring body that was level
  with the support can get an extra sleep interval.

### 3.10 Debug draw

`physics_world::debug_draw(sink, flags)` wraps the sink in a `debug_renderer_adapter : JPH::DebugRendererSimple`
(`DrawLine`, `DrawTriangle`, `DrawText3D` forward; colours `0xAABBGGRR`), fills `JPH::BodyManager::DrawSettings` from the
flags (`mDrawShape`, `mDrawShapeWireframe`, `mDrawBoundingBox`, `mDrawCenterOfMassTransform`, `mDrawVelocity`,
`mDrawSleepStats`, `mDrawShapeColor = MotionTypeColor`) and calls `PhysicsSystem::DrawBodies(settings, &adapter)`;
characters draw through `Shape::Draw`. An empty function without `JPH_DEBUG_RENDERER` (Distribution). The engine's
`physics_subsystem` calls it in EXTRACT when the editor toggles the overlay.

---

## 4. Public API

| Header | Main types |
|---|---|
| `physics.h` | umbrella include |
| `log_category.h` | `CONJURE_DECLARE_LOG_CATEGORY(LOG_PHYSICS)` |
| `physics_error.h` | `physics_error`, `physics_error_name`, `CONJURE_DECLARE_ERROR_CATEGORY` |
| `physics_settings.h` | `physics_settings` |
| `physics_layers.h` | `MAX_PHYSICS_LAYERS`, `physics_layer_mask`, `physics_layer_table` |
| `components.h` | `motion_type`, `rigid_body_flags`, `rigid_body`, `box_collider`, `sphere_collider`, `capsule_collider`, `convex_collider`, `mesh_collider`, `physics_material`, `joint` with `joint_kind`, `joint_drive`, and `joint_body`, `moving_platform`; for the editor's overlay `collider_set`, `collider_rotation`, `collider_pose`, `plan_child_colliders`, `plan_collider_body` |
| `character_controller.h` | `ground_state`, `character_flags`, `platform_leave`, `character_controller`, `character_capsule` |
| `contact_events.h` | `contact_kind`, `contact_event` |
| `queries.h` | `query_filter`, `raycast_hit`, `shape_cast_hit`, `*_shape_desc`, `cast_shape_desc` |
| `collision_mesh_asset.h` | `collision_mesh_asset`, `COLLISION_MESH_ASSET_TYPE` (`"conjure.physics.collision_mesh"`) |
| `physics_debug_draw.h` | `physics_debug_draw`, `physics_debug_draw_flags` |
| `physics_world.h` | `physics_world`, `physics_stats`, `joint_placement`, `switched_off_part`, `body_command` (opaque to users) |
| `register.h` | `register_components`, `register_systems`, `register_asset_types`, system name constants |

Private files (`engine/src/physics/`): `jolt_include.h`, `jolt_runtime`, `jolt_memory`, `jolt_temp_allocator.h`,
`jolt_job_system`, `jolt_conversions.h`, `jolt_layers`, `body_record.h`, `shape_builder`, `shape_cache`,
`contact_collector`, `warn_limiter.h`, `physics_world_internal.h`, `physics_world.cpp`, `physics_world_bodies.cpp` and
`physics_world_parts.cpp` (3.3), `physics_world_sync.cpp` (3.4, 3.7), `physics_world_joints.cpp` (3.4),
`physics_world_characters.cpp` and `physics_world_platforms.cpp` (3.5), `physics_world_contacts.cpp` (3.6),
`physics_world_queries.cpp`, `physics_world_debug.cpp`, `physics_systems.cpp`, `collision_mesh_asset.cpp`,
`collision_mesh_internal.h`, `collision_mesh_loader`, `collision_mesh_importer`, `log_category.cpp`, `README.md`, and a
`.cpp` for each of the other public headers with code. Jolt headers are included only there.

### 4.1 `physics_error.h`

`enum class physics_error : u16` with values (one per line in the header) `NONE = 0`, `INVALID_SETTINGS`,
`LAYER_CONFIG_INVALID`, `LAYER_LIMIT_REACHED`, `DUPLICATE_LAYER`, `UNKNOWN_LAYER`, `BODY_LIMIT_REACHED`, `NO_BODY`,
`NOT_A_CHARACTER`, `NOT_ATTACHED`, `ALREADY_ATTACHED`, `SHAPE_CREATE_FAILED`, `INVALID_SHAPE_SCALE`,
`UNSUPPORTED_SHAPE_FOR_MOTION`, `MIXED_TRIGGER_FLAGS`, `CONFLICTING_BODY_COMPONENTS`, `GEOMETRY_INVALID`,
`COLLISION_MESH_PARSE_FAILED`, `STEP_IN_PROGRESS`, `WRONG_THREAD`, `COMMAND_QUEUE_FULL`, `WRONG_BODY_KIND` (P18,
appended so the earlier values did not move); plus
`[[nodiscard]] std::string_view physics_error_name(physics_error code) noexcept;` and
`CONJURE_DECLARE_ERROR_CATEGORY(conjure::physics::physics_error, "physics", conjure::physics::physics_error_name);`.
Errors are built with `core::make_error(physics_error::X, "...")` (no module-local `make_error`, per `error.h`).

### 4.2 `physics_world.h`

```cpp
class physics_world {                // non-copyable, non-movable (Jolt listeners hold `this`)
    public:
        physics_world(const physics_settings &settings, core::jobs::job_system &jobs);
        ~physics_world();

    public:
        // ECS binding (owner thread of the ecs::world).
        [[nodiscard]] core::result<void> attach(ecs::world &target);
        void detach();
        [[nodiscard]] bool is_attached() const noexcept;
        [[nodiscard]] core::result<void> replace_layers(const physics_layer_table &layers, f32 fixedDeltaTime);   // between two sessions (2.2)

        // Step pipeline; the systems of register_systems call exactly these, tests may call them directly.
        void push_transforms(f32 fixedDeltaTime, ecs::command_buffer *deferred = nullptr);   // 3.4 (pending creation; the system passes its buffer, R47)
        void step(f32 fixedDeltaTime);                                              // 3.5
        void pull_transforms(ecs::system_context *context = nullptr);               // 3.7 (nullptr => inline loop)
        void collect_contact_events();                                              // 3.6
        [[nodiscard]] std::span<const contact_event> contact_events() const noexcept;   // until the next push (R6)
        [[nodiscard]] std::span<const std::pair<ecs::entity, ecs::entity>> trigger_stays();

        // Bodies (queued, applied at the next push_transforms, 3.4). Main thread. WRONG_BODY_KIND at the call when
        // the entity's kind of body cannot take the command (P18, the table of 3.4).
        [[nodiscard]] bool has_body(ecs::entity target) const noexcept;
        [[nodiscard]] bool first_dropped_request(ecs::entity target, switched_off_part part);   // a caller that drops requests about something off logs once
        [[nodiscard]] core::result<void> add_force(ecs::entity target, const math::vec3 &force);
        [[nodiscard]] core::result<void> add_force_at(
          ecs::entity target,
          const math::vec3 &force,
          const math::vec3 &point
        );
        [[nodiscard]] core::result<void> add_impulse(ecs::entity target, const math::vec3 &impulse);
        [[nodiscard]] core::result<void> add_impulse_at(
          ecs::entity target,
          const math::vec3 &impulse,
          const math::vec3 &point
        );
        // Scaled at the push by the mass the body has then: a force, or an impulse (amended 2026-12-23, F451).
        [[nodiscard]] core::result<void> add_acceleration(
          ecs::entity target,
          const math::vec3 &acceleration,
          std::optional<math::vec3> point = {}
        );
        [[nodiscard]] core::result<void> add_velocity_change(
          ecs::entity target,
          const math::vec3 &velocityChange,
          std::optional<math::vec3> point = {}
        );
        [[nodiscard]] core::result<void> add_torque(ecs::entity target, const math::vec3 &torque);
        [[nodiscard]] core::result<void> add_angular_impulse(ecs::entity target, const math::vec3 &impulse);
        [[nodiscard]] core::result<void> set_linear_velocity(ecs::entity target, const math::vec3 &velocity);
        [[nodiscard]] core::result<void> set_angular_velocity(ecs::entity target, const math::vec3 &velocity);
        [[nodiscard]] core::result<void> teleport(ecs::entity target, const math::transform &pose);   // scale ignored; resets velocities and interpolated_transform
        [[nodiscard]] core::result<void> move_kinematic(ecs::entity target, const math::transform &pose);   // KINEMATIC without KINEMATIC_MOVES_WITH_TRANSFORM only: MoveKinematic over the next fixed step, where the body stops: the push after that step zeroes the move's velocity, except a velocity set after the move and that of a body made dynamic before that push (3.4; physics_move_kinematic, R49; amended 2026-12-11, code sweep L-hands-1)
        [[nodiscard]] core::result<void> set_gravity(const math::vec3 &gravity);   // queued: PhysicsSystem::SetGravity at the next push (physics_set_gravity, R49)
        [[nodiscard]] math::vec3 gravity() const noexcept;                          // value after the last applied set_gravity (or settings().gravity)
        [[nodiscard]] core::result<void> wake(ecs::entity target);                  // no-op on a static body and on a character
        [[nodiscard]] core::result<void> sleep(ecs::entity target);                 // no-op on a static body and on a character
        [[nodiscard]] bool ignore_collision(ecs::entity a, ecs::entity b, bool ignore = true);
        [[nodiscard]] bool is_sleeping(ecs::entity target) const noexcept;          // false when no body
        [[nodiscard]] core::result<void> character_move(ecs::entity target, const math::vec3 &velocity);   // NOT_A_CHARACTER
        [[nodiscard]] std::optional<ground_state> character_ground(ecs::entity target) const noexcept;

        // Queries (3.8). Any thread while no step runs.
        [[nodiscard]] std::optional<raycast_hit> raycast(
          const math::ray &ray,
          f32 maxDistance,
          const query_filter &filter = {}
        ) const;
        [[nodiscard]] u32 raycast_all(
          const math::ray &ray,
          f32 maxDistance,
          std::span<raycast_hit> out,
          const query_filter &filter = {}
        ) const;
        [[nodiscard]] u32 overlap_sphere(
          const math::vec3 &center,
          f32 radius,
          std::span<ecs::entity> out,
          const query_filter &filter = {},
          std::span<ecs::entity> parts = {}                                       // the object each owner overlaps with (P24)
        ) const;
        [[nodiscard]] u32 overlap_box(
          const math::vec3 &center,
          const math::vec3 &halfExtents,
          const math::quat &rotation,
          std::span<ecs::entity> out,
          const query_filter &filter = {},
          std::span<ecs::entity> parts = {}
        ) const;
        [[nodiscard]] std::optional<shape_cast_hit> shape_cast(
          const cast_shape_desc &shape,
          const math::transform &start,
          const math::vec3 &direction,
          f32 maxDistance,
          const query_filter &filter = {}
        ) const;
        [[nodiscard]] u32 shape_cast_all(
          const cast_shape_desc &shape,
          const math::transform &start,
          const math::vec3 &direction,
          f32 maxDistance,
          std::span<shape_cast_hit> out,
          const query_filter &filter = {}
        ) const;

        // Assets, shapes, introspection.
        void on_asset_reloaded(assets::asset_id id, std::optional<u32> version = {});   // dependants become SHAPE dirty; with the published version, not those that used it already
        void collect_shapes();                                                      // drop unreferenced cached shapes
        [[nodiscard]] const physics_settings &settings() const noexcept;
        [[nodiscard]] const physics_layer_table &layers() const noexcept;
        [[nodiscard]] physics_stats stats() const noexcept;
        [[nodiscard]] u32 body_count() const noexcept;
        [[nodiscard]] u32 active_body_count() const noexcept;
        [[nodiscard]] std::optional<math::transform> body_pose(ecs::entity target) const noexcept;   // Jolt truth
        [[nodiscard]] std::optional<joint_placement> joint_pose(ecs::entity holder) const noexcept;   // both ends and the neutral axes; empty when not connected
        [[nodiscard]] math::aabb bounds() const noexcept;                           // PhysicsSystem::GetBounds
        void debug_draw(physics_debug_draw &sink, physics_debug_draw_flags flags) const;   // 3.10
        [[nodiscard]] core::result<void> validate() const;                          // rows <-> entities <-> Jolt agree
};
```

### 4.3 `register.h`

```cpp
inline constexpr core::string_id SYSTEM_PUSH_TRANSFORMS{"physics.push_transforms"};
inline constexpr core::string_id SYSTEM_STEP{"physics.step"};
inline constexpr core::string_id SYSTEM_PULL_TRANSFORMS{"physics.pull_transforms"};
inline constexpr core::string_id SYSTEM_CONTACT_EVENTS{"physics.contact_events"};

[[nodiscard]] core::result<void> register_components(ecs::component_registry &registry);   // ten types; idempotent
[[nodiscard]] core::result<void> register_systems(ecs::scheduler &scheduler, physics_world &world);   // NOT_ATTACHED
[[nodiscard]] core::result<void> register_asset_types(
  assets::asset_type_registry &types,
  assets::importer_registry &importers
);
```

`register_systems` adds `physics.push_transforms` (PHYSICS_STEP, `MAIN_THREAD`, reads `rigid_body`, colliders,
`physics_material`, `joint`, `moving_platform`, `character_controller`, `scene::local_transform`, `scene::parent`; writes
`scene::interpolated_transform` and `scene::local_transform`, since a queued teleport of a static body or of a kinematic
one that follows its transform writes the pose back (amended 2026-12-22, code sweep F414);
`before = {SYSTEM_STEP}`), `physics.step` (PHYSICS_STEP, `MAIN_THREAD`, reads `character_controller`, from which it
moves each character; amended 2026-12-22, code sweep F414), `physics.pull_transforms`
(FIXED_END, PARALLEL, access of 3.7, `before = {SYSTEM_CONTACT_EVENTS}`) and `physics.contact_events` (FIXED_END,
`MAIN_THREAD`, no component access). None is `RUNS_WHILE_PAUSED`: the fixed loop does not run while PAUSED (R13).

### 4.4 `physics_debug_draw.h`

```cpp
enum class physics_debug_draw_flags : u16 {
    NONE = 0, SHAPES = 1 << 0, WIREFRAME = 1 << 1, BOUNDING_BOXES = 1 << 2, CENTER_OF_MASS = 1 << 3,
    VELOCITIES = 1 << 4, SLEEP_STATE = 1 << 5, CHARACTERS = 1 << 6, CONTACTS = 1 << 7
};
CONJURE_ENUM_FLAGS(physics_debug_draw_flags);

class physics_debug_draw {           // implemented by the engine over renderer debug draw; by tests with counters
    public:
        virtual ~physics_debug_draw();
    public:
        virtual void line(const math::vec3 &from, const math::vec3 &to, u32 rgba) = 0;
        virtual void triangle(const math::vec3 &a, const math::vec3 &b, const math::vec3 &c, u32 rgba) = 0;
        virtual void text(const math::vec3 &position, std::string_view text, u32 rgba, f32 height);   // default: no-op
};
```

---

## 5. Threading and ownership

1. **Owner thread.** `physics_world` captures the constructing thread (the ECS world's owner, the main thread in the
   engine); `attach`, `push_transforms`, `step`, `collect_contact_events`, the queued body API and `detach` are
   owner-thread only (`CONJURE_ASSERT` + `WRONG_THREAD` where a result is returned).
2. **During `step`** Jolt owns every body: `jolt_job_system` fans jobs out to `core::jobs` workers and the calling
   thread executes jobs inside `JobSystemWithBarrier::WaitForJobs`; listeners run on those threads and write only their
   slot's buffer or a row's atomic (amended 2026-12-22: N + 1 buffers indexed by `current_parallel_slot()`, one for the
   caller and one per helper range, whether a worker runs it or a thread outside the pool that runs a range while it
   waits on other work; 3.6). No ECS access and no query happens inside `step` (`STEP_IN_PROGRESS`).
3. **`pull_transforms`** is PARALLEL: workers read Jolt through `BodyInterfaceNoLock` (safe: no step) and write only
   their chunk; parented rows and characters finish on the calling thread. **Queries** are `const` and thread-safe
   outside a step (`NarrowPhaseQuery` takes body read locks; results go into caller memory).
4. **Ownership.** `physics_world` owns the Jolt system, temp allocator, job adapter, layer tables, listeners, records,
   shape cache (Jolt `Ref`s), command queue and event buffers; `jolt_runtime` owns process state by reference count;
   `collision_mesh_asset` payloads belong to `assets::asset_manager` slots (physics holds `asset_ref`s and
   `RefConst<Shape>`s, never raw payload pointers). The non-owning `ecs::world *` is valid between `attach` and `detach`
   (startup 9 < 12, shutdown reverse, `06_engine_loop.md` 3.4/3.5). No raw owning pointers; the only `new` is Jolt's factory (P4).
5. **Shared state:** per-slot contact buffers, N + 1 with N workers (the thread holding each slot during `step`, the
   main thread after; amended 2026-12-22); `body_record::awake` and
   `mStepping` (atomics); everything else owner-thread or read-only during the PARALLEL pull.

---

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| `physics_settings::validate` fails | `INVALID_SETTINGS` naming the field; the engine maps it to `PHYSICS_INIT_FAILED` |
| `extensions.physics_layers` malformed | `LAYER_CONFIG_INVALID` / `LAYER_LIMIT_REACHED` / `DUPLICATE_LAYER` / `UNKNOWN_LAYER` from `from_json`; the subsystem fails startup (content error, loud) |
| `rigid_body.layer >= layers.count()`, or a retired layer | body on layer 0, with a WARN (`UNKNOWN_LAYER`) |
| `CreateBody` returns null (limit) | `BODY_LIMIT_REACHED` logged ERROR once per step; entity stays pending; `stats.bodiesWithoutShape` |
| Collider shape fails (`ShapeSettings::Create` error, bad scale) | `SHAPE_CREATE_FAILED` / `INVALID_SHAPE_SCALE` WARN with Jolt's text; body built without that collider (or unscaled); on a live body a refused shape keeps the old one when no other collider builds (amended 2026-12-22, 3.3) |
| `mesh_collider` on a DYNAMIC body | `UNSUPPORTED_SHAPE_FOR_MOTION` WARN; collider ignored, also when a live body becomes DYNAMIC; an entity left without a shape is parked, so the WARN comes once (amended 2026-12-22, code sweep F061, F412; 3.3) |
| Trigger and non-trigger colliders on one body | `MIXED_TRIGGER_FLAGS` WARN; body is non-trigger |
| Solid child collider below a body whose own colliders are all triggers (P24) | the child keeps a body of its own; one WARN (`TRIGGER_PARENT`) |
| Rotation without a direction (P25) | `INVALID_ROTATION` WARN; for a placement once until it is repaired, with no body, or the live one where it is; for a collider at each build of the shape, which leaves it out |
| `joint` with invalid settings, or an end without a solid body (P22) | not connected; one WARN per joint until it connects |
| `rigid_body` and `character_controller` on one entity | `CONFLICTING_BODY_COMPONENTS` WARN; character wins |
| Body API on entity without body | `NO_BODY` (if the entity is pending, the command is kept one step and `NO_BODY` is not returned) |
| Body API on a body of a kind the command cannot act on (P18) | `WRONG_BODY_KIND` at the call, nothing queued; `character_move` on a body that is no character: `NOT_A_CHARACTER`. For an entity that was pending at the call, or whose kind changed before the push: dropped at the push, `stats.droppedCommands++` |
| Command queue full | `COMMAND_QUEUE_FULL`, `stats.droppedCommands++`, rate-limited WARN |
| Contact budget exceeded (amended 2026-12-22, code sweep F063) | the records and events that rank first are kept, `ENTER` and `EXIT` before `STAY`; a late `ENTER` or `EXIT` is reported by a later step and counted in `stats.droppedContactEvents` for each step it waits; after a step that dropped the start or end of a contact the pair table is repaired from Jolt; rate-limited WARN suggesting `maxContactEventsPerStep` (3.6) |
| More pairs in contact than the pair table holds (amended 2026-12-22, code sweep F063) | further pairs are reported once a contact has ended; WARN naming `maxBodyPairs` (3.6) |
| A step needs more scratch memory than `tempAllocatorBytes` (amended 2026-12-22, code sweep F418) | the rest comes from the heap; `stats.tempAllocatorOverflows`, WARN with the block size and the most scratch in use (first eight steps, then every 1024th; P15) |
| A contact record whose participant slot has no buffer (amended 2026-12-22, 3.6) | `CONJURE_ASSERT` in Debug and Development; otherwise the record is dropped without using the budget and counted in `stats.droppedContactEvents`; after the join an ERROR names the first invalid slot, the valid range and the slot drops, on the first 8 collector clears that find slot drops (one per affected step) and then every 1024th. Raising `maxContactEventsPerStep` does not help: the slot count is wrong |
| `jolt_job_system` used before `init()` (its helper or slot count, or a dispatch; amended 2026-12-22) | `CONJURE_FATAL_ASSERT` in every build; if the assertion handler continues, the counts are 0 and the dispatch returns without running |
| `PhysicsSystem::Update` returns an error flag | `stats.updateErrors++`, rate-limited WARN with the flag name and the setting to raise; simulation continues |
| Query during a step / owner-thread API off thread | `CONJURE_ASSERT` + empty result (`STEP_IN_PROGRESS`) / `CONJURE_ASSERT` + `WRONG_THREAD` |
| `register_systems` before `attach`; `attach` twice | `NOT_ATTACHED`; `ALREADY_ATTACHED` |
| Collision mesh with bad indices / zero triangles | `GEOMETRY_INVALID` from the importer or `from_geometry`; asset enters the FAILED state of `05_assets.md`, dependent bodies stay pending with WARN |
| glTF/OBJ parse failure | `COLLISION_MESH_PARSE_FAILED` with file and cgltf/OBJ line |
| Jolt assert (`JPH_ENABLE_ASSERTS` builds) | logged ERROR with expression/file/line, `CONJURE_ASSERT(false)`; Distribution compiles Jolt without asserts |
| Entity destroyed while pending; `detach` with live bodies | dropped at the next flush; all bodies destroyed, synthesised exits discarded |

Everything asserted also returns an error or degrades, so Distribution behaviour is defined. `physics_world::validate()`
checks: every row's `entity` is alive and `mRowOfEntity[entity]` points back, `Body::GetUserData() == entity.to_u64()`
for every body, `body_count()` equals the Jolt body count, no pair in `mActivePairs` references a free row, every
cached shape has `GetRefCount() >= 1`.

---

## 7. Headless and determinism

Jolt has no device dependency; the module runs identically in the editor, the runtime, `--headless` and tests - no
null backend exists or is needed. What matters for tests:

- 0 workers make every Jolt job run inline inside `QueueJob` (P2); `tests/physics/physics_test_fixture.h` offers
  `for_each_job_mode(callable)` running a body with 0 and 4 workers, mirroring `01_ecs.md` 7.
- With `deterministic = true` the same `push/step/pull` sequence on the same binary yields bit-identical poses for any
  worker count (Jolt guarantee, P16) and the same `contact_events()` (sorted), point, normal and impulse included, also
  with several collision steps and continuous collision detection (3.6; amended 2026-12-23, #349). The determinism
  suite compares whole events between no workers and several and between two runs with workers: 40 boxes with two and
  three collision steps, 40 spheres that bounce several times a step with four, and, in the slow suite, 80 boxes over
  120 steps with four collision steps, with boxes thrown with continuous collision at one, and with both. It also runs
  a scene of sleeping stacks whose supports are edited (3.9, #348). Cross-platform bit equality
  needs `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC=ON` plus `-ffp-contract=off` / `/fp:precise`; CI does not enable
  it.
- Tests drive `physics_world` directly at `1/60` or through `scheduler::run_phase(PHYSICS_STEP / FIXED_END, frame_info)`;
  the `headless_engine` fixture (`08_testing.md` 4.4) is used only by `tests/integration`.
- Debug draw works headless (counting sink); `JPH_DEBUG_RENDERER` is defined in Debug and Development only.

---

## 8. Integration points

**Needs from `core` (wave 1, `10_core.md`):** `jobs::job_system` (`worker_count()`, `parallel_for_slots`,
`parallel_slot_count`, `current_parallel_slot()`; amended 2026-12-22, #298: the adapter's helper ranges drain Jolt's
jobs and the contact buffers are indexed by slot, 3.6 and P2. `schedule(std::function<void()>, priority)`, static
`thread_index()` and the `std::function` that `QueueJob` built are superseded);
`memory::tracked_allocate/tracked_free/allocation_counters()`; `flat_hash_map`, `small_vector`, `radix_sort_u64` (caller
scratch); `string_id`; `math` (`transform::inverse/operator*/to_matrix`, `ray`, `aabb`, `nearly_equal`);
`json::value/writer`; `result/error` + `CONJURE_DECLARE_ERROR_CATEGORY`; log macros; `reflect`
(`CONJURE_REFLECT_STRUCT/ENUM`, `field_attributes.readOnly/hidden`).

**Needs from `ecs` (wave 2, `01_ecs.md`):** `CONJURE_COMPONENT`, `component_registry::register_component<T>`,
`world::observe(id, ADDED/REMOVED, fn)` with the deferred `command_buffer` (used once, to add `interpolated_transform`),
`world::mask_of`, `is_alive`, `get<T>`, `view<...>::changed<T>()`, `system_context::parallel_for_chunks`, `frame()`,
`since_version()`, `scheduler::add_system` with `system_flags::MAIN_THREAD`, `after`/`before` labels (R2),
`entity::to_u64/from_u64`, `type_id_of<entity>()` for `character_controller.groundEntity` (ENTITY field kind).

**Needs from `scene` (wave 3a, `13_scene.md`):** components `parent { entity value; u32 siblingIndex }`, `local_transform`,
`interpolated_transform { transform previous, current }` registered by `scene::register_components` before
`physics::register_components` (startup 10 < 12); physics alone adds and removes `interpolated_transform` (3.3, R47); `scene.propagate_transforms` interpolating with `time.interpolatePhysics`
(R3); `scene_manager::on_before_unload` so the engine can call `physics_world::collect_shapes()` after the unload flush.
Physics never calls scene functions; it reads `parent`/`local_transform` columns directly.

**Needs from `assets` (wave 2, `05_assets.md`):** `asset_ref<T>` with reflection kind `ASSET_REF` and the scene bind
pass (R25); `asset_type_registry` / `importer_registry` registration for `conjure.physics.collision_mesh` with a CPU-only
loader (`load_cpu` builds the Jolt shape on the job, `finalise` publishes). The engine passes the ID and version
to `on_asset_reloaded` for `RELOADED` and for a collision mesh's `LOADED` event, including when a switch of
importer brings it back. A body already using that version keeps its shape.
The importer in `.meta` determines whether a `.glb` supplies a render model or
collision geometry (documented in `05_assets.md` 8 as an addition: "physics
registers `conjure.physics.collision_mesh` + `collision_mesh_importer`"; ARCHITECTURE 5 "who registers what" gains the
physics row).

**Offers to `engine` (wave 4, `06_engine_loop.md` 3.4 step 12, 8):** `physics_settings::from_json(project.physics,
project.extensions["physics_layers"])` + `validate()` (-> `PHYSICS_INIT_FAILED`), `physics_world(settings, jobs)`,
`attach(world)`, `register_components`, `register_asset_types`, `register_systems(scheduler, world)` at step 18;
`stats()` for `frame_stats`; `debug_draw` for EXTRACT; `collect_shapes()` on scene unload; `on_asset_reloaded`.
`engine_context::physics` (`physics::physics_world *`, already in `06_engine_loop.md` 2.5) is null when
`CONJURE_WITH_PHYSICS=OFF` or `physics.enabled == false` (R51, R53).

**Offers to `scripting` (wave 3b, `03_scripting.md` 3.5):** `contact_events()` span with `contact_event {a, b, point,
normal, impulse, kind}` sorted by body-id pair, filled in FIXED_END and valid until the next PHYSICS_STEP (R6);
`scripting.collision_dispatch` reads it in FIXED_UPDATE and requests `trigger_stays()` when needed.

**Offers to `bindings` (wave 4, `15_bindings.md` 2.3, R49):** the `physics_*` native entries (named by 15) map onto
4.2: `physics_raycast(_all)`, `physics_shape_cast`, `physics_overlap_sphere/box` -> the queries; `physics_get/set_linear_velocity`,
`physics_get/set_angular_velocity` -> the component mirrors / `set_*_velocity`; `physics_add_force(_at)` and
`physics_add_torque` with `conjure_force_mode` -> `add_force(_at)` (FORCE), `add_impulse(_at)` (IMPULSE),
VELOCITY_CHANGE and ACCELERATION (below), `add_torque` / `add_angular_impulse`; `physics_move_kinematic` ->
`move_kinematic`; `physics_teleport` -> `teleport`; `physics_is_sleeping/wake` -> `is_sleeping/wake`;
`physics_get/set_gravity` -> `gravity()/set_gravity`; `physics_layer_index/layer_name/layers_collide` ->
`layers().find/name/collides`; `physics_character_move` -> `character_move`, `physics_character_is_grounded` ->
`character_ground() == ON_GROUND`, `physics_character_velocity` -> `character_controller::velocity`. `rigid_body`, the
five colliders, `physics_material`, `joint`, `moving_platform`, and `character_controller` get `[NativeComponent]`
mirrors with exactly the field lists of 2.3 (R48), verified by `layout_hash()`; `physics_layer_mask` is a `uint` in C#.

VELOCITY_CHANGE and ACCELERATION need the body's mass (amended 2026-12-23, code sweep F451). With an explicit
`rigid_body::mass` the binding multiplies at the call and queues `add_impulse(_at)` or `add_force(_at)`, so a mass
changed later in the frame does not count. With a mass of 0 the collider supplies it, and the body may not exist yet:
the binding queues the vector as given through `add_velocity_change` or `add_acceleration`, and the push multiplies it
after it created the bodies and applied the collider edits. A request therefore works in the frame that creates the
body, and at a world point, which stays in world space. A body with every translation locked uses its shape's mass, so a
push off centre can still turn it. A result that is not finite is dropped and counted in
`physics_stats::droppedCommands`.

**Offers to `editor` (wave 4, `04_editor.md` 8):** `raycast`/`overlap_sphere` for the `physics.raycast` /
`physics.overlap` commands and gizmo surface snapping; `physics_layer_table::name/find` for the inspector's layer
drop-down on `u8 layer` fields; `debug_draw` flags behind the viewport "Physics" overlay; `validate()` as a debug
action; `stats()` in the profiler. Picking stays CPU-side (R11). **Modules:** plugins reach physics through the
`physics_world *` in `engine_context`; nothing module-specific exists.

**Build:** `conjure_add_module(physics SOURCES ... PUBLIC_HEADERS ... PUBLIC_DEPS conjure::core conjure::ecs conjure::scene
conjure::assets PRIVATE_DEPS conjure::thirdparty::jolt conjure::thirdparty::cgltf)`. `third_party/CMakeLists.txt` pins Jolt
to a 5.3.x tag with `USE_SSE4_1=ON USE_SSE4_2=ON USE_AVX=OFF USE_AVX2=OFF USE_LZCNT=OFF USE_TZCNT=OFF USE_F16C=OFF USE_FMADD=OFF`
(baseline x64; Jolt's instruction-set defines must match the including translation units and are propagated on the
interface target), `DOUBLE_PRECISION=OFF`, `OBJECT_LAYER_BITS=16`, `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=ON` (off in
Distribution), `USE_ASSERTS` in Debug/Development, `CROSS_PLATFORM_DETERMINISTIC=${CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC}`,
`INTERPROCEDURAL_OPTIMIZATION=OFF`. A ThreadSanitizer build instruments Jolt like every other target; its one exception,
Jolt's debug-only lock tracking in `JPH::Mutex::try_lock()`, is in `cmake/tsan_ignorelist.txt`, and
`tests/tsan_suppressions.txt` holds no Jolt entry (`08_testing.md` 3.8 and 7.3; amended 2026-12-22, #304: before, this
named a `tests/sanitizers/tsan.supp` that does not exist).

---

## 9. Implementation plan

1. **Jolt bring-up**: `Dependencies.cmake` target with the option set of section 8; `log_category`, `physics_error`,
   `jolt_runtime` + `jolt_memory` (size-header hooks); `conjure_header_check(physics)`; `test_physics_error`.
2. **Job adapter**: `jolt_job_system : JobSystemWithBarrier` over a pool of its own, blocks of slots with a free list
   that grow inside a step up to Jolt's limit (amended 2026-12-23, code sweep F418: a `JPH::FixedSizeFreeList` ended
   the process when it ran out); Jolt-free unit test queues 10k dependent jobs through a barrier with 0 and 4 workers.
3. **Settings and layers**: `physics_settings`, `physics_layer_table`, `jolt_layers`; `test_physics_settings`, `test_physics_layers`.
4. **World core**: constructor/destructor, empty `step()`, `stats`, `validate`, `jolt_conversions`; `test_physics_world`.
5. **Components**: `components.h`, `character_controller.h`, reflection, `register_components`; `test_components`.
6. **Bodies**: observers, pending creation, `shape_builder`, compounds, `shape_cache`, destruction, implicit static
   bodies, dirty rebuilds, command queue; `test_rigid_body`, `test_colliders`, `test_layers`.
7. **Sync**: `push_transforms` and `pull_transforms` as in 3.4 / 3.7; `test_component_sync`, `test_fixed_step`.
8. **Contacts**: `contact_collector`, pair table, sort, synthesised exits, impulses, triggers; `test_contact_events`.
9. **Queries**: 3.8 with filters and embedded shapes; `test_queries`.
10. **Character controller**: `CharacterVirtual` + inner body, `ExtendedUpdate`, ground mirror; `test_character_controller`.
11. **Collision mesh asset**: asset, importer (cgltf, OBJ), job-side shape build, `on_asset_reloaded`;
    `test_collision_mesh_asset` with `tests/assets/physics/ramp.glb` and `hull.obj`.
12. **Systems, debug draw, benchmarks, README**: `register_systems`, `physics_debug_draw`, `bench_physics.cpp`,
    `test_determinism`, `test_physics_stack`, `engine/src/physics/README.md`.

Steps 1-5 are sequential; 6-10 proceed in parallel once 5 lands; 11 depends on 6; 12 last. Definition of done:
`08_testing.md` 7.4 plus the wave-3 gates of `ARCHITECTURE.md` 11.

---

## 10. Tests (`tests/physics/`, target `conjure_physics_tests`, all headless)

Files mirror the public headers one-to-one (`08_testing.md` 5.1, R16) plus the topic files of `08_testing.md` 5.2.
`TEST_SUITE("physics/<file>")`; world-level tests run under `for_each_job_mode`. Fixture `physics_test_fixture.h`:
registry with scene + physics components, `ecs::world`, `physics_world` from `test_settings()` (small limits so overflow
paths are testable), `spawn_box(world, position, motion, halfExtents)`, `spawn_ground()`, `run_steps(n, dt = 1/60)`
(push/step/pull/collect in order), `settled(entity)`.

| File | Cases (minimum) |
|---|---|
| `test_physics_error.cpp` | every enumerator has a name; `make_error(physics_error::NO_BODY).is(physics_error::NO_BODY)`; category name `"physics"`; `WRONG_BODY_KIND` is the last code and has its name (P18) |
| `test_physics_settings.cpp` | defaults validate; each rejected field produces `INVALID_SETTINGS` naming it; `from_json` of the `06_engine_loop.md` 2.10 sample; unknown keys ignored with a WARN captured by `log_capture`; `maxJobs` 63 rejected, 64, 100 and 1,500 accepted |
| `test_physics_layers.cpp` | default table has `default` colliding with itself; `from_json` sample of 2.2; symmetric `set_collides`; 33 names -> `LAYER_LIMIT_REACHED`; duplicate -> `DUPLICATE_LAYER`; unknown in `ignore` -> `UNKNOWN_LAYER`; `collision_mask` bits; a retired slot keeps its name reserved and its pairs, the first, an unknown, or a repeated slot cannot be retired; `to_json` round trip canonical-equal |
| `test_components.cpp` | registration of all ten types succeeds and is idempotent; reflection fields/offsets match `offsetof`; `rigid_body` is 52 bytes and trivially copyable (R48); flags enum ops; `component_to_json/from_json` round trip including `asset_ref` uuid strings; `world_hash` changes when `mass` changes |
| `test_character_controller.cpp` | capsule on a 30 degree slope with `velocity = (2, 0, 0)` for 120 steps: moves up, `ground == ON_GROUND`, `groundEntity` is the slope; 60 degree slope with a `maxSlopeAngleRadians` of 45 degrees: `ON_STEEP_GROUND` and no upward progress; walks into a 2 m wall: x stops within `padding + 1 cm` of the wall face; step onto a 0.3 m stair with `stepHeight 0.4` succeeds, 0.5 m stair blocks; `APPLY_GRAVITY` falls off a ledge and lands (`IN_AIR` then `ON_GROUND`); raycast hits the character's inner body; `character_move` on a non-character -> `NOT_A_CHARACTER`; a body command on a character -> `WRONG_BODY_KIND`, `teleport` moves it, `wake` / `sleep` succeed and drop nothing (P18); P20: a runtime scale change (own or the parent's) reaches the interpolated pose; a character standing on a platform moving at 2 m/s (driven through `local_transform` or by a velocity) keeps its place on it within 1 cm over 60 steps and reads `velocity == 0`; a velocity written once or sent with `character_move` every step stays what it was while the platform moves; a jump keeps the platform's speed in the air and lands where it started, or ahead when the platform stops under it; a teleport (command or `local_transform`) off the platform falls straight down; a character parented to the platform moves with it once when the platform moves sideways or sinks, and hops when it rises (the pinned limit of the vertical rule); a turning platform takes the character round; a character rebuilt while riding stays carried; a character turned by a degree in every step through `local_transform` stays carried and its rotation reaches the body; lifts: rising, rising and moving sideways, and sinking slower than 0.1 m/s are ridden with `velocity.y` reading the lift's, a lift sinking at 1 m/s is followed by `STICK_TO_FLOOR` one step behind with `velocity.y == 0`; a jump off a moving platform onto a 60 degree static slope neither slides along the slope nor reads a horizontal velocity; a heavy dynamic slab sliding on a frictionless floor carries the character; a character without `APPLY_GRAVITY` is carried while its own velocity presses it onto the platform; a teleport off a rising platform takes none of its sideways speed and all of its vertical velocity for one step, then falls; the settings for moving ground (#478): `rideMovingGround` off and on again without a rebuild, what each `whenLeavingAPlatform` keeps after a jump, a walk over the rounded edge, or a step off a sinking lift, and a lift's speed handed back through `character_move` starts no jump |
| `test_contact_events.cpp` | box dropped on ground (`ALLOW_SLEEPING` off): exactly one `ENTER`, then one `STAY` per step, one `EXIT` after an impulse lifts it; events sorted by body-id pair with 50 boxes landing in one step (checked against a sorted copy and uniqueness per `(a, b, kind)`); trigger box overlapped by a falling sphere: one `TRIGGER_ENTER`, zero while inside, one `TRIGGER_EXIT`; destroying an entity in contact produces `EXIT` next step naming the destroyed entity (no longer alive; consumers check `is_alive`, sweep F410), and no later event references it; `impulse > 0` on ENTER with estimation on and `== 0` with it off; `contact_events()` is empty after the next `push_transforms`; buffer overflow with `maxContactEventsPerStep = 4` drops and counts; sleeping stack reports EXIT once at sleep; P21: a body that falls asleep inside a static trigger (with a `rigid_body` or colliders alone) gets no `TRIGGER_EXIT`, none and no second enter at wake, one exit when it is teleported out; a static trigger reports a body created asleep inside it and one it is moved or teleported over, without waking it; static triggers report neither static geometry nor each other, read `is_sleeping` and leave `active_body_count()` at 0; a static solid that turns into a trigger (converted in place with a `rigid_body`, replaced when made of colliders alone) and back; a static trigger turned kinematic and back keeps the sleeping body; a static trigger does not move by velocities authored or left over; a character walking through a static trigger enters and leaves once; a static trigger with `START_ASLEEP` keeps the body that falls asleep in it; six bodies asleep inside a static trigger of two colliders (twelve records in the step they enter, the whole budget) drop nothing afterwards and a solid pair elsewhere still gets its `ENTER`; a dynamic trigger turned kinematic keeps the static wall it is in, a static one turned kinematic enters it and leaves it when it turns static again; a Jolt job run by a thread outside the pool records into its own slot, a record with no slot buffer asserts and is dropped, and a step run inline inside slot 1 of another dispatch keeps its contact (amended 2026-12-22, #298) |
| `test_queries.cpp` | raycast down onto ground hits the ground entity at `distance == 10 +- 1e-3` with normal `(0, 1, 0)`; layer mask excluding the ground returns `nullopt`; `ignore` skips the caster; `raycast_all` through three stacked plates returns three hits sorted by distance into a span of 8 and truncates into a span of 2; `overlap_sphere` finds exactly the bodies inside; `overlap_box` rotated 45 degrees; `shape_cast` sphere stops at the wall with `fraction` within 1e-3 of analytic; triggers excluded unless `includeTriggers`, and a static trigger also with `includeStatic` off (P21); queries during a step assert (`expect_assert`) |
| `test_collision_mesh_asset.cpp` | `from_geometry` rejects out-of-range indices and zero triangles (`GEOMETRY_INVALID`); `ramp.glb` imports to the expected vertex/index counts with node transforms baked, byte-identical across two imports; `hull.obj` convex hull wraps all points; a sphere dropped on the ramp mesh collider slides and lands at the analytic x; convex collider stacks on a box; a static trigger made of a mesh (alone, or next to a static `rigid_body` with mass 0) reports the ball that falls through it without a Jolt assert (P21: Jolt holds it as a kinematic body, which needs a mass) |
| `test_physics_debug_draw.cpp` | counting sink receives > 0 lines/triangles for `SHAPES | BOUNDING_BOXES` with two bodies and 0 with `NONE`; Distribution-style build (`JPH_DEBUG_RENDERER` undefined) compiles the call to a no-op (guarded `#if`) |
| `test_physics_world.cpp` | construct/destroy 10 worlds, `memory_guard` clean; Jolt allocations visible: `allocation_scope` around spawning 100 bodies reports `allocation_count() > 0`; 600 empty steps allocation-free; `attach` twice -> `ALREADY_ATTACHED`; `register_systems` before attach -> `NOT_ATTACHED`; `validate()` passes after random create/destroy; `body_pose` equals Jolt truth; `stats()` counts; off-thread `add_force` and `character_move` assert + `WRONG_THREAD`; P18: every command against a body of every kind (the table of 3.4) is queued or `WRONG_BODY_KIND` at the call with nothing dropped later, the same commands on a pending entity are all accepted and the inapplicable ones are dropped and counted by the push (`character_move` is part of both tables, refused with `NOT_A_CHARACTER`), a command the body cannot take is refused as such while the queue is full and is not counted as a drop, and the kind follows the components (a static body switched to `DYNAMIC`, or colliders given a `rigid_body`, take an impulse in the same frame) |
| `test_jolt_job_system.cpp` (the private adapter; added 2026-12-23, code sweep F418) | a step that needs more jobs than `maxJobs` grows the pool with one WARN and runs every job once, and one within it logs nothing; growth stops at `MAX_JOBS` and one job more is fatal; a growth while queued jobs wrap the ring keeps their order; falling boxes at the smallest `maxJobs` never grow the pool; 40 collision steps on eight workers stay 40, split into 2 jobs of a kind, and 56 become 53, both without a growth; workers started after the world was built are used; `maxJobs` 4096 builds a world with one WARN and 1,500 keeps its pool; `built_jobs` and `concurrency_for` for every step count and up to 64 threads; a pile under the concurrency limit ends bit for bit where it ends without workers |
| `test_register.cpp` | systems registered with the right phases/flags/labels (inspect `scheduler::stages`); `scheduler::finalise()` succeeds together with scene systems; running `PHYSICS_STEP` + `FIXED_END` via `run_phase` moves a falling body |
| `test_rigid_body.cpp` | free fall: `y(60 steps) == 10 - 0.5 g t^2` within 1 cm (semi-implicit Euler bound documented in the test); kinematic push: a `KINEMATIC_MOVES_WITH_TRANSFORM` plate driven by `local_transform` carries a dynamic box with it; velocity written into the component before a step becomes the body velocity; `teleport` resets `interpolated_transform.previous`; mass 0 derives from volume (`body_pose` unaffected, `validate` ok); `set_linear_velocity` on a pending body applies after creation; `START_ASLEEP` and `wake`; `LOCK_ROTATION` keeps rotation identity after an off-centre impulse; `move_kinematic` reaches the pose in one step on a kinematic body and is `WRONG_BODY_KIND` on a dynamic one and on one that follows its transform (P18); one `move_kinematic` in a frame of 3 fixed steps ends at its target (pose, `local_transform` and rotation) with a zero pulled linear and angular velocity; a `move_kinematic` every frame of 4 fixed steps (time scale 4 at 60 Hz, a sine target for 120 frames) stays within 1 mm of its targets; a velocity set after `move_kinematic` outlives the move (linear or angular, queued or written into `rigid_body`, while the move's other kind ends); a kinematic body made dynamic after `move_kinematic` keeps the move's velocity (amended 2026-12-11, code sweep L-hands-1) |
| `test_colliders.cpp` | each primitive rests on the ground within 1 cm of its analytic height after 120 steps; offset + rotation compound (box + sphere) centre of mass; mixed trigger flags -> WARN, non-trigger body; `mesh_collider` on a dynamic body -> WARN; collider removed -> shape rebuilt (overlap no longer hits); last collider removed from an implicit static body destroys the body; non-uniform scale on a sphere -> `INVALID_SHAPE_SCALE` WARN; the shape cache shares one Jolt shape across 100 identical boxes (`stats().shapeCacheEntries == 1`); a lone collider turned by a tenth of a degree keeps its rotation (P19) |
| `test_layers.cpp` (topic) | `ignore [["a", "a"]]`: two layer-`a` boxes pass through each other, `a` vs `default` collide; `rigid_body.layer` change at runtime re-filters next step; unknown layer index -> WARN + layer 0; `replace_layers` wakes a sleeper that loses its support; a body on a retired slot simulates on layer 0 and keeps the number it was saved with |
| `test_child_colliders.cpp` (topic) | P24: four legs give a parked body its first shape and leave no static copies; regrouping, switches, and a nearer body move a part to another owner, a quiet scene notices each; contacts name the owner, queries the part, and `ignore` skips one child; the owner's surface, scale, and layer count; removing a part wakes what rests on it and takes it out of queries at once; a child sensor never reports its owner, a trigger owner leaves a solid child separate; joints keep their frame when a part comes or goes; a rotation of zeros drops only its part (P25) |
| `test_joints.cpp` (topic) | P22: a hinge holds its scaled pivot and lets go when switched off; limits, springs, and drives of hinge and slider, a drive that turns back at once at its stop; ropes, rods, and springs; a second joint on a child, a missing partner that never becomes the world; the neutral frame across switches and new shapes; collision between the ends returns with the last joint that suppressed it; removing an anchor wakes the chain; the same run with and without workers at one, two and four collision steps; 1,000 hinges step without an allocation |
| `test_moving_platform.cpp` (topic) | P23: loads follow a lift, a turntable, a ferry with a cart on it, and a stack, and get each change once; a cart and its load keep their total momentum; friction brakes a sliding crate, a shot one leaves; no kick from a teleport, a creation, a new part, or switching the component on; triggers, fixed, scripted, and jointed bodies are no loads |
| `test_platform_baseline.cpp` (topic) | a deck, an ice block, and a character without `moving_platform`: the block stays behind, and every step is the same with 0 and several workers; the printed digest compares two builds |
| `test_object_activity.cpp`, `test_switched_off.cpp` (topic) | an entity or a component that is off (3.3): what leaves and what stays, contacts that end once, bodies that wake, velocities and sleep that return, and switches between a push and its pull |
| `test_fixed_step.cpp` (topic) | 600 steps at 1/60 equal 10 s of fall; `interpolated_transform` after a step: `transform::lerp(previous, current, 0.5)` is the midpoint of the two pulled poses; `collisionSteps = 2` matches `collisionSteps = 1` within 1 mm for free fall |
| `test_component_sync.cpp` (topic) | parented dynamic body under a rotated parent writes a `local_transform` whose composed world pose equals `body_pose` within 1e-4; sleeping bodies are not written (chunk versions unchanged); teleport via `local_transform` write detected while the pull's own write is not; a half degree turn written into `local_transform` reaches the body (root, static, parented, through the parent, character; P19); scale change rebuilds the shape; 10k sleeping bodies: `pull_transforms` allocation-free and < 0.3 ms in Development (`[bench]` tag, informative) |
| `test_resting_bodies.cpp` (topic) | at the default sleeping settings a body on a static, kinematic, dynamic or collider-only support falls when the support is destroyed, loses its collider, is teleported, moved through `local_transform`, shrunk, scaled down, made a trigger or put on another layer; the two-crate stack; a support that goes between two pushes; a static support that arrives where a body sleeps; only the bodies that touch the changed space and collide with its layer are woken; the waking push allocates nothing; calm, awake riders on a plate without `ALLOW_SLEEPING`, lifts at 1, 2 and 6 m/s, a plate pulled away or opened like a trapdoor; a new layer, a `gravityFactor` back from 0, a cleared lock flag and a reversed gravity wake the body; a body teleported and put to sleep in one frame stays asleep |
| `test_physics_stack.cpp` (topic) | 10 boxes stacked over a plane, 180 steps: top box y within 1 cm of `10 * 1 m`; `active_body_count() == 0` at the end; `physics.step_10k_sleeping`-style check: 2,000 settled boxes, one `step()` under `CONJURE_CHECK_NO_ALLOCATIONS`; the same gate over 100 static triggers holding 400 sleeping boxes, each entered once and never left (P21) |
| `test_determinism.cpp` (topic) | two inline runs of 200 dropped boxes over 300 steps are bit-identical; with 40 boxes over 60 steps and two or three collision steps, and with 40 spheres that bounce several times a step at four, whole events (point, normal, impulse) are the same with 0 and several workers and between two runs with workers; a scene of sleeping stacks whose supports are edited falls the same on every run and with and without workers. `slow/test_determinism_parallel.cpp` (`conjure_physics_slow_tests`): the 200 boxes with 0 and 4 workers, and 80 boxes over 120 steps with four collision steps, with thrown boxes at one, and with both |

Benchmarks (`tests/benchmarks/bench_physics.cpp`, not in ctest, thresholds of `08_testing.md` 7.1):
`physics.step_10k_active` (8.0 ms, 0 allocations), `physics.step_10k_sleeping` (0.8 ms, 0 allocations),
`physics.step_10k_sleeping_1k_triggers` (the sleeping field under 1,000 static triggers, P21: 1.5 ms, 0 allocations),
`physics.sync_10k` (0.3 ms, 0 allocations). `physics.step_2k_settling` runs 2,000 boxes in two-crate columns that never
sleep.

Two groups run a scene with and without a feature, so the difference is its price: `physics.step_1k_hinges_awake` and
`_sleeping` against `physics.step_1k_free_awake` and `_sleeping` (P22), and `physics.step_1k_platform_riders` against
`_plain_platform_riders`, 1,000 loads on 100 decks that turn back in every step (P23).
`physics.push_1k_children_resting` and `_moving` time the push alone for 1,000 bodies with four child colliders each,
still and in motion (P24, 0 allocations).

Two additional rows measure #361. `physics.step_10k_calm_stacks` runs 5,000 two-crate columns on a
kinematic plate that cannot sleep. `physics.step_10k_sleep_together` times 10,000 boxes going to sleep
on a static floor and the following update, when Jolt reports their removals. The
`physics.sleep_removals` phase also reports that second step separately.

The `feature_test` entities of `08_testing.md` 7.2 (`Ground`, `Stack_0..9`, `BouncySphere`, `Capsule`, `ConvexProp`,
`Terrain`, `ForceApplier`) exercise every component type and the force/impulse/velocity bindings.

---

## 11. Out of scope / future

- Joint kinds beyond the four of P22 (cone, pulley, gear, path), vehicles, soft bodies, buoyancy.
- 2D physics (v1 uses 3D bodies with `LOCK_TRANSLATION_Z | LOCK_ROTATION_X | LOCK_ROTATION_Y`).
- Mutable compound shapes, per-collider material/layer, height-field colliders (`JPH::HeightFieldShape`).
- Parallel `CharacterVirtual` updates and character-vs-character collision (`CharacterVsCharacterCollisionSimple`).
- Cooking Jolt shape binary state into the collision mesh blob; origin shifting / double precision.
- `JPH::StateRecorder` rewind snapshots; contact modification callbacks exposed to scripts (`ContactSettings`).
- Cross-platform bit-exact determinism gated in CI.
