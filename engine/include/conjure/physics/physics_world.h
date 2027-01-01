#pragma once

#include "conjure/physics/character_controller.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/physics_debug_draw.h"
#include "conjure/physics/physics_layers.h"
#include "conjure/physics/physics_settings.h"
#include "conjure/physics/queries.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math/aabb.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <variant>

// The physics world (docs/design/14_physics.md 3, 4.2): one JPH::PhysicsSystem fully encapsulated (P1),
// Jolt jobs on core::jobs (P2), Jolt memory through core::memory (P3), bodies created by ECS observers at
// the next push_transforms (P8), every gameplay mutation a queued command (P9), allocation-free steady
// state (P15) and deterministic for any worker count (P16).
//
//   physics_world world(settings, jobs);
//   CONJURE_REQUIRE_OK(world.attach(ecsWorld));
//   world.push_transforms(dt); world.step(dt); world.pull_transforms(); world.collect_contact_events();
//   for (const contact_event &event : world.contact_events()) { ... }

namespace conjure::physics {

    /// <summary>
    /// A joint in world metres, for drawing the pivot on A and the reference frame on B.
    /// The origin stays fixed on a world joint, even as the pivot moves.
    /// </summary>
    struct joint_placement {
        math::vec3 pivot = math::vec3(0.0f);
        math::vec3 origin = math::vec3(0.0f);
        math::vec3 axis = math::vec3(0.0f, 1.0f, 0.0f);
        math::vec3 normal = math::vec3(1.0f, 0.0f, 0.0f);
    };

    /// <summary>
    /// A queued body mutation (P9). Opaque to users.
    /// </summary>
    struct body_command;

    /// <summary>
    /// What is switched off when a request about an entity is dropped (physics_world::first_dropped_request).
    /// </summary>
    enum class switched_off_part : u8 {
        RIGID_BODY = 0,
        CHARACTER,
        ENTITY          // disabled itself, or under a disabled parent
    };

    /// <summary>
    /// Counters for the profiler and tests.
    /// </summary>
    struct physics_stats {
        u32 bodies = 0;
        u32 activeBodies = 0;                 // active_body_count(): awake moving bodies, no static trigger
        u32 characters = 0;
        // entities without a body: waiting for colliders or an asset, or parked because their colliders cannot
        // make a shape (a parked one is tried again when a collider, its motion type or an asset its
        // colliders name changes)
        u32 bodiesWithoutShape = 0;
        u32 contactEvents = 0;                // events of the last collect_contact_events
        // cumulative: STAY events and raw records the budget kept out, and an ENTER or EXIT that had to wait,
        // once for each step it waited (a trigger pair that a full pair table kept out: once)
        u32 droppedContactEvents = 0;
        // cumulative: queue full, no body by the second push after the call, or a body that could not take it
        u32 droppedCommands = 0;
        u32 shapeCacheEntries = 0;
        u32 updateErrors = 0;                 // cumulative EPhysicsUpdateError != None
        // cumulative: scratch requests of a step that did not fit physics_settings::tempAllocatorBytes and
        // came from the heap. Above zero, the setting is too small for the scene: raise it.
        u32 tempAllocatorOverflows = 0;
        // cumulative: times a step needed more Jolt jobs at once than the pool held, so that the pool grew
        // inside the step. Above zero, raise physics_settings::maxJobs.
        u32 jobPoolGrowths = 0;
        u64 stepMicroseconds = 0;
        u64 pushMicroseconds = 0;
        u64 pullMicroseconds = 0;
    };

    /// <summary>
    /// One Jolt world bound to one ecs::world. Non-copyable and non-movable: the Jolt listeners hold
    /// its address. Owner-thread calls (the thread that constructed the world) are attach, detach, the
    /// step pipeline and the queued body API; queries run from any thread while no step runs.
    /// </summary>
    class CONJURE_API physics_world {
        private:
            struct state;

            std::unique_ptr<state> mState{};           // every Jolt object and the record tables

        public:
            /// <summary>
            /// Builds the Jolt system from validated settings (physics_settings::validate first; an invalid
            /// value is clamped with one ERROR) and sizes every buffer from them. Never fails.
            /// </summary>
            physics_world(const physics_settings &settings, core::jobs::job_system &jobs);

            /// <summary>
            /// Detaches when attached, destroys every body and releases the process-wide Jolt state.
            /// </summary>
            ~physics_world();

            physics_world(const physics_world &) = delete;
            physics_world &operator=(const physics_world &) = delete;
            physics_world(physics_world &&) = delete;
            physics_world &operator=(physics_world &&) = delete;

        public:
            /*---------------------------------------------------------------*/
            // ECS binding (owner thread of the ecs::world).

            /// <summary>
            /// Installs the component observers and queues every entity that already carries a body
            /// component. ALREADY_ATTACHED; INVALID_STATE when the registry lacks the physics or scene
            /// components (register_components / scene::register_components first); WRONG_THREAD (and an
            /// assert) off the owner thread.
            /// </summary>
            [[nodiscard]] core::result<void> attach(ecs::world &target);

            /// <summary>
            /// Removes the observers, destroys every body and removes the interpolated_transform components
            /// physics added; pending synthesised exits are discarded. The ECS world must not be locked.
            /// </summary>
            void detach();

            [[nodiscard]] bool is_attached() const noexcept;

            /// <summary>
            /// Builds an independent, read-only query world from the attached scene's current components and
            /// available shapes. Does not step, register observers, or write interpolation data. Call on the
            /// owner thread between steps. Discard the snapshot after edits or asset changes, before jobs stop.
            /// </summary>
            [[nodiscard]] core::result<std::unique_ptr<const physics_world>> query_snapshot() const;

            /// <summary>
            /// Builds the same read-only snapshot using the supplied layers for both body creation and queries.
            /// The simulation keeps its own layers and pending commands. Rejects an invalid table.
            /// </summary>
            [[nodiscard]] core::result<std::unique_ptr<const physics_world>> query_snapshot(
              const physics_layer_table &queryLayers
            ) const;

            /// <summary>
            /// Between sessions on the owner thread, rebuild an attached world's filters and bodies before
            /// gameplay starts. Drops queued commands and old contacts. An unchanged table does nothing.
            /// </summary>
            [[nodiscard]] core::result<void> replace_layers(const physics_layer_table &layers, f32 fixedDeltaTime);

            /*---------------------------------------------------------------*/
            // Step pipeline. The systems of register_systems call exactly these; tests call them directly.

            /// <summary>
            /// Clears the previous step's events (R6), creates pending bodies, applies rebuilds, pushes
            /// changed components and transforms into Jolt and applies the queued commands (3.4).
            /// 'deferred' receives the interpolated_transform add/remove of bodies that are created, that go
            /// or whose motion type changed; nullptr uses an internal buffer flushed when the world is
            /// unlocked. An entity whose rigid_body finds no body here (no usable collider, an asset that is
            /// not loaded, the body limit) loses its interpolated_transform, and gets it back with the body.
            /// It ends by waking the DYNAMIC bodies that rest on, or inside, a solid body it changed: one
            /// that was teleported, reshaped (a collider or the scale), made a trigger or solid again, put
            /// on another layer or removed, and a KINEMATIC body that starts to move. Without that they would
            /// hang where they rested: a body that is asleep, or awake with a sleep timer that has run out,
            /// falls only when a contact with a moving body wakes it. The bodies within the bounding box of the
            /// body before or after the change that collide with its layer are woken, so what sleeps on a
            /// floor that is edited in place reports its contacts again: ENTER when it wakes, EXIT when it
            /// sleeps. A body or entity removed outside this call wakes them at once. A character's own body
            /// is no such support. A DYNAMIC body is also woken when its own layer, gravityFactor or lock
            /// flags change.
            /// </summary>
            void push_transforms(f32 fixedDeltaTime, ecs::command_buffer *deferred = nullptr);

            /// <summary>
            /// Updates the characters, then PhysicsSystem::Update once (3.5). Owner thread.
            /// </summary>
            void step(f32 fixedDeltaTime);

            /// <summary>
            /// As above, dating contacts by the application's completed step count including this step.
            /// Zero or the one-argument overload advances the world's own count by one.
            /// </summary>
            void step(f32 fixedDeltaTime, u64 stepEnd);

            /// <summary>
            /// Writes Jolt poses and velocities into local_transform, interpolated_transform, rigid_body
            /// and character_controller (3.7). A rigid_body shows the velocity its body has after it: a
            /// KINEMATIC body that follows its transform the velocity of its last move, a STATIC body none,
            /// also when one was written to it. With a system_context the chunks run through
            /// parallel_for_chunks; nullptr runs the loop inline on the caller.
            /// </summary>
            void pull_transforms(ecs::system_context *context = nullptr);

            /// <summary>
            /// Merges and sorts the step's raw contacts into contact_events() (3.6).
            /// </summary>
            void collect_contact_events();

            /// <summary>
            /// The events of the last step, valid until the next push_transforms (R6).
            /// </summary>
            [[nodiscard]] std::span<const contact_event> contact_events() const noexcept;

            /// <summary>
            /// Completed step count of the latest sample, including trigger stays without a contact event.
            /// </summary>
            [[nodiscard]] u64 contact_step_end() const noexcept;

            /// <summary>
            /// After collection, continuing trigger pairs in body order, including sleeping overlaps. Enter and
            /// Exit steps are excluded. Has its own maxContactEventsPerStep limit. Read on the owner thread.
            /// The view expires at the next call or push.
            /// </summary>
            [[nodiscard]] std::span<const std::pair<ecs::entity, ecs::entity>> trigger_stays();

            /*---------------------------------------------------------------*/
            // Bodies (queued, applied at the next push_transforms). Owner thread. Every call below that takes
            // an entity checks, in this order: WRONG_THREAD (and an assert) off the owner thread;
            // INVALID_ARGUMENT (core) for a non-finite vector or rotation; NO_BODY when the entity has no body
            // and is not pending; WRONG_BODY_KIND when it has a body the command cannot act on (each summary
            // names the kinds it takes); COMMAND_QUEUE_FULL. A refused command is never queued.
            //
            // The kind of body is read from the entity's components at the call (character_controller, else
            // rigid_body::motionType and KINEMATIC_MOVES_WITH_TRANSFORM, else colliders alone, which make a
            // static body), not from the body the last push left: the next push applies those components before
            // the commands, so a force sent in the frame that makes a body DYNAMIC is accepted. Because the call
            // reads the target's rigid_body and character_controller, a system that sends body commands
            // declares both as reads (or is EXCLUSIVE), so the scheduler keeps it apart from a system that
            // writes them.
            //
            // An entity that is still pending has no kind to refuse by: its command is queued, and the push
            // that creates the body applies it, or drops it (counted in physics_stats::droppedCommands) when
            // the new body cannot take it. A command whose entity still has no body at the second push after
            // the call (no collider yet, an asset not loaded, the body limit) is dropped and counted too. The
            // same late, counted drop meets a command whose target changed kind between the call and the push.

            /// <summary>
            /// True when the entity has a body or a character now; false while it is still pending.
            /// </summary>
            [[nodiscard]] bool has_body(ecs::entity target) const noexcept;

            /// <summary>
            /// For a caller that drops what is asked of an entity because 'part' of it is switched off: true
            /// when the log should say so, which is once until the part was on again or the entity is gone. A
            /// script may ask in every fixed step.
            /// </summary>
            [[nodiscard]] bool first_dropped_request(ecs::entity target, switched_off_part part);

            /// <summary>
            /// A force at the centre of mass for the next fixed step. DYNAMIC bodies only: WRONG_BODY_KIND for
            /// a static or kinematic body and for a character.
            /// </summary>
            [[nodiscard]] core::result<void> add_force(ecs::entity target, const math::vec3 &force);

            /// <summary>
            /// A force at a world point for the next fixed step. DYNAMIC bodies only, as add_force.
            /// </summary>
            [[nodiscard]] core::result<void> add_force_at(
              ecs::entity target,
              const math::vec3 &force,
              const math::vec3 &point
            );

            /// <summary>
            /// An impulse at the centre of mass. DYNAMIC bodies only, as add_force.
            /// </summary>
            [[nodiscard]] core::result<void> add_impulse(ecs::entity target, const math::vec3 &impulse);

            /// <summary>
            /// An impulse at a world point. DYNAMIC bodies only, as add_force.
            /// </summary>
            [[nodiscard]] core::result<void> add_impulse_at(
              ecs::entity target,
              const math::vec3 &impulse,
              const math::vec3 &point
            );

            /// <summary>
            /// Accelerate a DYNAMIC body for one fixed step (m/s^2), at its centre of mass or a world point.
            /// The push converts to force using the mass after creation or a collider edit. If the result is
            /// non-finite the command is dropped and counted in physics_stats::droppedCommands.
            /// </summary>
            [[nodiscard]] core::result<void> add_acceleration(
              ecs::entity target,
              const math::vec3 &acceleration,
              std::optional<math::vec3> point = {}
            );

            /// <summary>
            /// Change a DYNAMIC body's velocity (m/s) at its centre of mass or a world point. The push
            /// converts to an impulse using the same mass and overflow rules as add_acceleration.
            /// </summary>
            [[nodiscard]] core::result<void> add_velocity_change(
              ecs::entity target,
              const math::vec3 &velocityChange,
              std::optional<math::vec3> point = {}
            );

            /// <summary>
            /// A torque for the next fixed step. DYNAMIC bodies only, as add_force.
            /// </summary>
            [[nodiscard]] core::result<void> add_torque(ecs::entity target, const math::vec3 &torque);

            /// <summary>
            /// An angular impulse. DYNAMIC bodies only, as add_force.
            /// </summary>
            [[nodiscard]] core::result<void> add_angular_impulse(ecs::entity target, const math::vec3 &impulse);

            /// <summary>
            /// Sets the linear velocity. DYNAMIC and KINEMATIC bodies: WRONG_BODY_KIND for a static body and
            /// for a character (character_move sets a character's velocity). A kinematic body that follows
            /// its transform takes it for one step: the next push moves it back to its local_transform.
            /// </summary>
            [[nodiscard]] core::result<void> set_linear_velocity(ecs::entity target, const math::vec3 &velocity);

            /// <summary>
            /// Sets the angular velocity. DYNAMIC and KINEMATIC bodies, as set_linear_velocity.
            /// </summary>
            [[nodiscard]] core::result<void> set_angular_velocity(ecs::entity target, const math::vec3 &velocity);

            /// <summary>
            /// Moves the body instantly; scale is ignored, velocities and the interpolated pose are reset.
            /// The entity's local_transform follows: at the next pull for bodies the pull writes, at the
            /// push that applies the command for static and KINEMATIC_MOVES_WITH_TRANSFORM bodies. Every kind
            /// of body takes it, characters included. A character keeps its own velocity (its component's)
            /// and loses what moving ground carried it with; the step after the teleport adds no horizontal
            /// ground velocity. The vertical part of that velocity is the ground's while it stands
            /// (character_controller.h), so a character teleported off ground that moves vertically takes that
            /// vertical velocity along.
            /// </summary>
            [[nodiscard]] core::result<void> teleport(ecs::entity target, const math::transform &pose);

            /// <summary>
            /// MoveKinematic towards the pose over the next fixed step (R49). The body stops there: the
            /// push after that step zeroes the velocity the move gave it. A velocity set after the move is
            /// kept, and so is the velocity of a body made dynamic before that push. KINEMATIC bodies without
            /// KINEMATIC_MOVES_WITH_TRANSFORM only: WRONG_BODY_KIND for a static or dynamic body, for a
            /// character, and for a kinematic body that follows its transform (write its local_transform).
            /// </summary>
            [[nodiscard]] core::result<void> move_kinematic(ecs::entity target, const math::transform &pose);

            /// <summary>
            /// Queued PhysicsSystem::SetGravity at the next push (R49). When the gravity that a push's calls
            /// leave differs from the one before them, that push wakes every DYNAMIC body, so that what sleeps
            /// falls the new way; a body that sleep() was called for in the same frame is woken with the rest.
            /// INVALID_ARGUMENT for a vector longer than MAX_GRAVITY_MAGNITUDE; the gravity stays.
            /// </summary>
            [[nodiscard]] core::result<void> set_gravity(const math::vec3 &gravity);

            /// <summary>
            /// The gravity in effect (after the last applied set_gravity, else settings().gravity).
            /// </summary>
            [[nodiscard]] math::vec3 gravity() const noexcept;

            /// <summary>
            /// Wakes a sleeping body at the next push. Every kind of body takes it; it does nothing on a
            /// static body, which is never awake (is_sleeping is true for it), and on a character, which
            /// never sleeps.
            /// </summary>
            [[nodiscard]] core::result<void> wake(ecs::entity target);

            /// <summary>
            /// Puts a body to sleep at the next push. Every kind of body takes it; it does nothing on a
            /// static body, which is never awake, and on a character, which never sleeps. A support that
            /// changes in the same push wakes the body again, and so does a new gravity. A change to the body
            /// itself in that push (a teleport, a new shape or layer) does not.
            /// </summary>
            [[nodiscard]] core::result<void> sleep(ecs::entity target);

            /// <summary>
            /// Lets one supported character or dynamic body pass through this platform's one-way pieces
            /// until clear. A joined child selects only its pieces. Owner thread, between steps. Returns
            /// true for an existing grant and false without a matching support. Gravity or the actor's
            /// own movement supplies the descent. A lower shelf still catches the actor, even on
            /// the same mesh. The grant ends early after half a second in which something else held
            /// the actor up, and after two seconds at the latest.
            /// </summary>
            [[nodiscard]] bool drop_through(ecs::entity actor, ecs::entity platform);

            /// <summary>
            /// Excludes a pair from simulation until restored, destroyed, or detached. A joined child names
            /// its pieces. A parent includes its descendants. Queries are unaffected. Returns false for
            /// invalid or equal handles, or during simulation.
            /// </summary>
            [[nodiscard]] bool ignore_collision(ecs::entity a, ecs::entity b, bool ignore = true);

            /// <summary>
            /// True when the body is inactive, which a static body always is (a static trigger too); false
            /// when the entity has no body.
            /// </summary>
            [[nodiscard]] bool is_sleeping(ecs::entity target) const noexcept;

            /// <summary>
            /// Sets the desired velocity of a character for the next step (it replaces the component's
            /// velocity for that step; the pull then writes the achieved velocity back). Like the component's
            /// velocity it is the character's own. The step adds the horizontal speed gained from the ground,
            /// limited by friction when sliding (character_controller.h). NOT_A_CHARACTER, in
            /// place of NO_BODY and WRONG_BODY_KIND, when the entity has no body and is not pending or has a
            /// body that is no character; the other refusals are those of the body commands, in their order.
            /// </summary>
            [[nodiscard]] core::result<void> character_move(ecs::entity target, const math::vec3 &velocity);

            /// <summary>
            /// Requests an upward speed in m/s for the next character sweep. Owner thread only. Returns
            /// false for a non-positive or non-finite speed, a duplicate, or no live, grounded character.
            /// A true result reserves the request. Losing support, dropping through, switching off, or
            /// teleporting cancels it. Steering still comes from character_move or the component. Platform
            /// speed at take-off depends on riding, sliding and whenLeavingAPlatform.
            /// </summary>
            [[nodiscard]] bool character_try_jump(ecs::entity target, f32 speed) noexcept;

            /// <summary>
            /// The ground state of a character, nullopt for anything else.
            /// </summary>
            [[nodiscard]] std::optional<ground_state> character_ground(ecs::entity target) const noexcept;

            /*---------------------------------------------------------------*/
            // Queries (3.8). Any thread while none of push_transforms, step and pull_transforms runs
            // (those mutate the row tables; STEP_IN_PROGRESS asserts and yields nothing meanwhile). In
            // the engine that means outside the PHYSICS_STEP and FIXED_END phases. Structural ECS changes on
            // the owner thread (adding or removing body components or parent, destroying a body entity) run
            // the physics observers, which edit the same tables; queries from other threads must not overlap
            // them either.

            /// <summary>
            /// Closest hit along the ray within maxDistance. maxDistance is clamped to 1e6 m (infinity means
            /// unlimited); a non-finite origin or direction hits nothing.
            /// </summary>
            [[nodiscard]] std::optional<raycast_hit> raycast(
              const math::ray &ray,
              f32 maxDistance,
              const query_filter &filter = {}
            ) const;

            /// <summary>
            /// The nearest hit per part, including triangle back faces, sorted by distance. Returns the number
            /// written. A result equal to out.size() may be truncated. maxDistance is clamped to 1e6 m
            /// (infinity means unlimited). A non-finite origin or direction hits nothing.
            /// </summary>
            [[nodiscard]] u32 raycast_all(
              const math::ray &ray,
              f32 maxDistance,
              std::span<raycast_hit> out,
              const query_filter &filter = {}
            ) const;

            /// <summary>
            /// Entities whose bodies overlap the sphere, one entry per body. Returns the number written, at most
            /// out.size(); a result equal to out.size() may be truncated.
            /// An optional parallel span receives the first overlapping part for each owner that fits,
            /// preferring the owner's own collider, then the lowest child entity handle.
            /// </summary>
            [[nodiscard]] u32 overlap_sphere(
              const math::vec3 &center,
              f32 radius,
              std::span<ecs::entity> out,
              const query_filter &filter = {},
              std::span<ecs::entity> parts = {}
            ) const;

            /// <summary>
            /// Entities whose bodies overlap the oriented box, one entry per body. Returns the number written, at
            /// most out.size(); a result equal to out.size() may be truncated.
            /// An optional parallel span receives the first overlapping part for each owner that fits,
            /// preferring the owner's own collider, then the lowest child entity handle.
            /// </summary>
            [[nodiscard]] u32 overlap_box(
              const math::vec3 &center,
              const math::vec3 &halfExtents,
              const math::quat &rotation,
              std::span<ecs::entity> out,
              const query_filter &filter = {},
              std::span<ecs::entity> parts = {}
            ) const;

            /// <summary>
            /// Sweeps the shape from start along direction for maxDistance metres, as raycast casts its ray; the
            /// closest hit, with hit.distance = hit.fraction * maxDistance. direction is normalised (its length
            /// does not matter; a nearly zero one sweeps along -z, math::ray's default direction) and
            /// maxDistance is clamped to 1e6 m (infinity means unlimited). A maxDistance that is not positive
            /// (zero, negative, or NaN) and a non-finite start or direction hit nothing. Touching the surface
            /// at the start of a sweep into it counts as a hit at distance zero. For initial overlaps the
            /// normal and penetration depth are approximate. A sweep away from the surface may miss it.
            /// Use overlap_sphere or overlap_box to test a starting position.
            /// </summary>
            [[nodiscard]] std::optional<shape_cast_hit> shape_cast(
              const cast_shape_desc &shape,
              const math::transform &start,
              const math::vec3 &direction,
              f32 maxDistance,
              const query_filter &filter = {}
            ) const;

            /// <summary>
            /// Sweeps as shape_cast does. For hits at distance zero, asks for the penetration depth separately
            /// and keeps the original hit when no depth is available. One nearest hit per part, ordered by
            /// distance, then greater penetration, full handles, and contact geometry. Returns the number written.
            /// </summary>
            [[nodiscard]] u32 shape_cast_all(
              const cast_shape_desc &shape,
              const math::transform &start,
              const math::vec3 &direction,
              f32 maxDistance,
              std::span<shape_cast_hit> out,
              const query_filter &filter = {}
            ) const;

            /*---------------------------------------------------------------*/
            // Assets, shapes, introspection.

            /// <summary>
            /// Marks bodies whose colliders reference the asset for a shape rebuild. Pass the published
            /// slot version to skip bodies that already used it or a later publish. Omit it to force a rebuild.
            /// </summary>
            void on_asset_reloaded(assets::asset_id id, std::optional<u32> version = {});

            /// <summary>
            /// Drops cached shapes no body references.
            /// </summary>
            void collect_shapes();

            [[nodiscard]] const physics_settings &settings() const noexcept;
            [[nodiscard]] const physics_layer_table &layers() const noexcept;
            [[nodiscard]] physics_stats stats() const noexcept;
            [[nodiscard]] u32 body_count() const noexcept;

            /// <summary>
            /// The dynamic and kinematic bodies that are awake, the inner bodies of characters among them.
            /// Static bodies never count, although every static trigger costs the step what an awake body
            /// costs: Jolt keeps it active so that it sees sleeping bodies (contact_events.h).
            /// </summary>
            [[nodiscard]] u32 active_body_count() const noexcept;

            /// <summary>
            /// A clear spawn position for a solid dynamic body in its current orientation. Pass a world
            /// position to check it as given, or a floor ray hit to stand the body 2 mm above that surface
            /// along +Y. Uses the whole installed shape, including child colliders, and the body's collision
            /// mask. Returns no position if the body is unavailable, obstructed or lacks the requested support.
            /// Does not move or wake the body.
            /// </summary>
            [[nodiscard]] std::optional<math::vec3> body_placement(
              ecs::entity target,
              const std::variant<math::vec3, raycast_hit> &destination
            ) const;

            /// <summary>
            /// The body's pose straight from Jolt (unit scale), nullopt without a body or while a push,
            /// step or pull runs.
            /// </summary>
            [[nodiscard]] std::optional<math::transform> body_pose(ecs::entity target) const noexcept;

            /// <summary>
            /// Read the current joint ends and neutral axes between steps on the owner thread.
            /// Empty while busy or when the holder has no live constraint.
            /// </summary>
            [[nodiscard]] std::optional<joint_placement> joint_pose(ecs::entity holder) const noexcept;

            /// <summary>
            /// Bounds of every body (PhysicsSystem::GetBounds; invalid when empty).
            /// </summary>
            [[nodiscard]] math::aabb bounds() const noexcept;

            /// <summary>
            /// Draws the bodies into the sink (3.10). Draws nothing when Jolt was built without its debug
            /// renderer (Distribution).
            /// </summary>
            void debug_draw(physics_debug_draw &sink, physics_debug_draw_flags flags) const;

            /// <summary>
            /// Checks that rows, entities and Jolt agree (14_physics.md 6); the message names the first
            /// violated invariant. UNKNOWN_LAYER for a body whose component names a missing layer.
            /// </summary>
            [[nodiscard]] core::result<void> validate() const;
    };
}
