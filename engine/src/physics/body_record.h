#pragma once

#include "physics/jolt_include.h"

#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"

#include "conjure/core/enum_flags.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <Jolt/Core/Reference.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>

#include <optional>

// The entity <-> JPH::BodyID table (docs/design/14_physics.md 2.6, P7). Rows are indexed by
// BodyID::GetIndex(); the awake flags live in a separate atomic array because Jolt's activation listener
// writes them from job threads while the rows themselves move when the table grows.

namespace conjure::physics {

    enum class record_kind : u8 {
        BODY,
        CHARACTER
    };

    enum class record_dirty_flags : u8 {
        NONE = 0,
        SHAPE = 1 << 0,
        PROPERTIES = 1 << 1,
        LAYER = 1 << 2,
        MOTION = 1 << 3,
        RIGID_BODY_REMOVED = 1 << 4   // a surviving collider can keep the old row until rebuild
    };
    CONJURE_ENUM_FLAGS(record_dirty_flags);

    /// <summary>
    /// The collision-mesh slots read by one build attempt. A blocking load can make a version available to
    /// the push before the asset manager delivers its event. Each body may have seen a different version.
    /// </summary>
    struct collider_assets {
        core::uuid convexAsset = {};
        core::uuid meshAsset = {};
        u32 convexVersion = 0;
        u32 meshVersion = 0;

        [[nodiscard]] bool needs_rebuild(core::uuid id, std::optional<u32> version) const noexcept {
            // Two blocking loads separated by collect() can both be in the delivery queue. Ignore the
            // older event too. Compare the distance so a counter wrapping between pushes still works.
            const auto newer = [version](u32 used) {
                return !version.has_value() || static_cast<i32>(*version - used) > 0;
            };
            return (convexAsset == id && newer(convexVersion)) || (meshAsset == id && newer(meshVersion));
        }
    };

    /// <summary>
    /// One body or character known to the world. A free row has an invalid bodyId. The fields the pull
    /// reads and writes for every awake body (the flags, mirror and lastPulled) come first so a row costs
    /// the pull two cache lines; the character and asset fields it never touches follow.
    /// </summary>
    struct body_record {
        ecs::entity entity = {};
        JPH::BodyID bodyId = {};                     // invalid when the row is free
        record_kind kind = record_kind::BODY;
        motion_type motion = motion_type::STATIC;
        u8 layer = 0;
        bool isTrigger = false;
        bool hasParent = false;                      // scene::parent present: the pull writes it serially
        bool firstPull = true;                       // next pull writes previous = current = pose
        bool awaitingPull = false;                   // a teleport happened; push ignores local_transform until pulled
        bool movesWithTransform = false;             // KINEMATIC_MOVES_WITH_TRANSFORM
        bool implicitStatic = false;                 // colliders without a rigid_body
        bool hasDesiredVelocity = false;             // CHARACTER rows: a character_move waits in stepVelocity
        bool skipGroundCarry = false;                // CHARACTER rows: moved by a teleport since its last step (below)
        bool staticSensor = false;                   // a static trigger: an active kinematic sensor in Jolt (F408)
        // Entries of the contact pair table this row's body is part of (code sweep F416): kept by
        // track_pair / untrack_pair, so destroying a body that touches nothing looks at no pair.
        u32 activePairCount = 0;
        // BODY rows (L-hands-1): the linear / angular velocity a MOVE_KINEMATIC gave the body lasts one fixed
        // step, so the next push zeroes it (expire_kinematic_moves). A velocity set after the move, queued or
        // written into rigid_body, clears its flag: that velocity is the caller's, not the move's.
        bool moveExpiresLinear = false;
        bool moveExpiresAngular = false;
        // BODY rows, KINEMATIC only (#348): the linear / angular velocity the body last got, from a move or
        // from the caller, is fast enough that nothing riding on a body that keeps going that way can have
        // gone calm (state::note_kinematic_start). The push in which a flag turns true is the one in which
        // the body starts to move.
        bool movingLinear = false;
        bool movingAngular = false;
        // BODY rows, STATIC only (#358): the component shows a velocity and the body has none, because it
        // became STATIC while it moved or the velocity was written since. The entity is in frozenVelocities,
        // once, and the next pull writes zero (state::clear_frozen_velocities).
        bool showsLostVelocity = false;
        record_dirty_flags dirty = record_dirty_flags::NONE;
        // The last pull showed a one-step move in the component. Its speed still expires if the object
        // leaves before the next pull can show the stop, even if the push has already stopped the body.
        bool showsMoveLinear = false;
        bool showsMoveAngular = false;
        rigid_body mirror = {};                      // last pushed / pulled component value (field diffing)
        math::transform lastPulled = {};             // world pose written by the last pull (teleport detection)
        math::vec3 lastScale = math::vec3(1.0f);     // world scale the last shape build read
        u64 shapeKey = 0;                            // shape_cache key of the leaf (0 = per-entity compound)
        // BODY rows (code sweep F058): what the push compares when a collider or physics_material column of
        // the row's chunk was stamped. colliderSignature is collider_signature() of the colliders the last
        // shape build read, surface the friction and restitution Jolt holds (the defaults without a
        // physics_material).
        u64 colliderSignature = 0;
        // A sliding character uses this slot for the material that limits how fast it gains ground speed.
        physics_material surface = {};
        character_controller characterMirror = {};   // CHARACTER rows: last pushed authored fields
        // CHARACTER rows: the velocity queued by character_move until the step consumes it. Before Jolt
        // starts its jobs the step replaces it with the horizontal motion achieved, for contact friction.
        math::vec3 stepVelocity = math::vec3(0.0f);
        // CHARACTER rows: a positive speed reserves one jump, independent of the order of steering calls.
        f32 jumpSpeed = 0.0f;
        // CHARACTER rows (code sweep F421): the horizontal velocity gained from the ground, which the step adds to the
        // velocity it gives Jolt and the pull takes out again before it writes character_controller, so the
        // component keeps the character's own velocity. Refreshed by every step that starts ON_GROUND, kept
        // while the character is IN_AIR. By default ON_STEEP_GROUND and NOT_SUPPORTED clear it. The two
        // full-speed options keep it around a rounded edge only on the same supporting body. A
        // teleport to a new position clears it and sets skipGroundCarry: the step that follows does not
        // refresh it, because the character's ground state still describes the place it was teleported from.
        // A rotation alone written into local_transform does neither.
        math::vec3 carriedVelocity = math::vec3(0.0f);
        JPH::BodyID carrier = {};                   // Last body to lend its sideways motion.
        // Reload tracking: the assets the shape was built from, or after a build Jolt refused, which keeps the
        // shape, the assets the colliders name now.
        collider_assets sources = {};
        JPH::Ref<JPH::CharacterVirtual> character = {};   // CHARACTER rows only

        [[nodiscard]] bool is_free() const noexcept {
            return bodyId.IsInvalid();
        }

        /// <summary>
        /// The character can walk beneath this body. The normal points from the capsule to the body.
        /// Both the virtual sweep and the inner body's contact listener use the same slope and mass limits.
        /// </summary>
        [[nodiscard]] bool can_carry(const JPH::Body &body, JPH::Vec3Arg normal) const noexcept;
    };

    /// <summary>
    /// What an entity without a body was parked with (code sweep F061): its components ask for a body that
    /// cannot be built from them as they are, so nothing is tried again until one of these changes. The
    /// colliders by their signature, the motion type (a mesh_collider is refused on a DYNAMIC body) and the
    /// assets its convex and mesh colliders name, which a reload may have changed.
    /// </summary>
    struct parked_body {
        u64 colliderSignature = 0;
        motion_type motion = motion_type::STATIC;
        collider_assets sources = {};
    };
}
