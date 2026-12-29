#pragma once

#include "conjure/physics/collision_mesh_asset.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"

#include <cstddef>
#include <optional>
#include <type_traits>

// The body components (docs/design/14_physics.md 2.3, P7). Plain reflected structs with camelCase fields
// (R31) named "conjure.physics.<struct name>"; registered by physics::register_components (register.h). Jolt ids
// live only inside physics_world, so components copy into prefabs, archives and world_hash without Jolt
// knowledge. Fields marked [runtime] are read-only in the inspector but serialised (a saved scene reopens
// with its velocities); the C# mirrors of 15_bindings.md 2.6 restate these field lists byte for byte (R48).

namespace conjure::ecs {
    class world;
}

namespace conjure::physics {

    /// <summary>
    /// How a body moves. STATIC never moves, KINEMATIC follows its transform or velocity and pushes
    /// dynamic bodies, DYNAMIC is simulated.
    /// </summary>
    enum class motion_type : u8 {
        STATIC,
        KINEMATIC,
        DYNAMIC
    };

    /// <summary>
    /// Per-body switches.
    /// </summary>
    enum class rigid_body_flags : u16 {
        NONE = 0,
        CONTINUOUS_COLLISION = 1 << 0,            // EMotionQuality::LinearCast
        KINEMATIC_MOVES_WITH_TRANSFORM = 1 << 1,  // kinematic follows local_transform; else velocity driven
        ALLOW_SLEEPING = 1 << 2,
        START_ASLEEP = 1 << 3,                    // created deactivated
        LOCK_ROTATION = 1 << 4,                   // translation only
        LOCK_ROTATION_X = 1 << 5,
        LOCK_ROTATION_Y = 1 << 6,
        LOCK_ROTATION_Z = 1 << 7,
        LOCK_TRANSLATION_X = 1 << 8,
        LOCK_TRANSLATION_Y = 1 << 9,
        LOCK_TRANSLATION_Z = 1 << 10,
        USE_GYROSCOPIC_FORCE = 1 << 11
    };
    CONJURE_ENUM_FLAGS(rigid_body_flags);

    /// <summary>
    /// A rigid body. "conjure.physics.rigid_body", 52 bytes, 4-aligned; mirrored by C# RigidBodyData.
    /// </summary>
    struct rigid_body {
        motion_type motionType = motion_type::DYNAMIC;
        u8 layer = 0;                                     // index into physics_layer_table
        rigid_body_flags flags = rigid_body_flags::ALLOW_SLEEPING;
        f32 mass = 1.0f;                                  // kg; 0 = derive from the shape volume
        f32 linearDamping = 0.05f;                        // 1/s
        f32 angularDamping = 0.05f;
        f32 gravityFactor = 1.0f;
        f32 maxLinearVelocity = 500.0f;                   // m/s
        // [runtime] The velocity the body has, written by every pull: the simulated one, the one of its last
        // move while it follows its transform, and zero while it is STATIC. A value written here before a step
        // is given to the body. A STATIC body takes none: write it together with the change from STATIC.
        math::vec3 linearVelocity = math::vec3(0.0f);     // [runtime] m/s
        math::vec3 angularVelocity = math::vec3(0.0f);    // [runtime] radians/s
        bool isSleeping = false;                          // [runtime]

        [[nodiscard]] bool operator==(const rigid_body &) const = default;
    };

    /// <summary>
    /// The freedom left between the connected bodies.
    /// </summary>
    enum class joint_kind : u8 {
        HINGE,
        SLIDER,
        FIXED,
        DISTANCE
    };

    /// <summary>
    /// Give touching loads a change in support velocity. Switching this component off leaves only friction.
    /// </summary>
    struct moving_platform {
        u8 reserved = 0;   // Switchable components need storage even without public settings.
    };

    /// <summary>
    /// How the joint moves around or along its axis.
    /// </summary>
    enum class joint_drive : u8 {
        OFF,
        SPRING,
        SPEED
    };

    /// <summary>
    /// The body that carries the pivot. A child can hold an extra joint for its parent.
    /// </summary>
    enum class joint_body : u8 {
        SELF,
        PARENT
    };

    /// <summary>
    /// Connect a body's local pivot to the world or a second body. If toWorld is false
    /// an empty Other means the chosen partner is missing and the joint waits.
    /// </summary>
    struct CONJURE_API joint {
        ecs::entity other = ecs::NULL_ENTITY;
        joint_body body = joint_body::SELF;
        bool toWorld = true;
        bool collideConnected = false;
        joint_kind kind = joint_kind::HINGE;
        math::vec3 anchor = math::vec3(0.0f);
        math::vec3 axis = math::vec3(0.0f, 1.0f, 0.0f);

        bool limits = false;
        joint_drive drive = joint_drive::OFF;
        bool spring = false;                                // Optional compliance of a distance rod
        f32 minimumAngle = -1.57079633f;
        f32 maximumAngle = 1.57079633f;
        f32 minimumTravel = 0.0f;
        f32 maximumTravel = 1.0f;
        f32 angularSpeed = 0.0f;
        f32 speed = 0.0f;
        f32 frequency = 2.0f;
        f32 damping = 0.8f;
        f32 maxForce = 0.0f;
        f32 minimumLength = 0.0f;
        f32 maximumLength = 1.0f;
        math::vec3 otherAnchor = math::vec3(0.0f);
        math::vec3 worldOffset = math::vec3(0.0f, 1.0f, 0.0f);

        /// <summary>
        /// Whether the authored settings can safely be applied to the solver.
        /// </summary>
        [[nodiscard]] bool valid() const noexcept;

        /// <summary>
        /// The first rule the settings break, or null when the joint is valid.
        /// </summary>
        [[nodiscard]] const char *validation_error() const noexcept;

        /// <summary>
        /// Local unit vector perpendicular to a valid axis, shared by preview and simulation.
        /// </summary>
        [[nodiscard]] math::vec3 local_normal() const noexcept;

        [[nodiscard]] bool operator==(const joint &) const = default;
    };

    /// <summary>
    /// Local outward normal of the solid side. It holds what comes from there and lets everything else pass.
    /// Off blocks both ways.
    /// </summary>
    enum class one_way_face : u8 {
        OFF,
        UP,
        DOWN,
        RIGHT,
        LEFT,
        FORWARD,
        BACK
    };

    /// <summary>
    /// Axis-aligned box in entity space. "conjure.physics.box_collider".
    /// </summary>
    struct box_collider {
        math::vec3 halfExtents = math::vec3(0.5f);
        math::vec3 offset = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        bool isTrigger = false;
        one_way_face oneWay = one_way_face::OFF;

        [[nodiscard]] bool operator==(const box_collider &) const = default;
    };

    /// <summary>
    /// Sphere in entity space. "conjure.physics.sphere_collider".
    /// </summary>
    struct sphere_collider {
        f32 radius = 0.5f;
        math::vec3 offset = math::vec3(0.0f);
        bool isTrigger = false;
        one_way_face oneWay = one_way_face::OFF;

        [[nodiscard]] bool operator==(const sphere_collider &) const = default;
    };

    /// <summary>
    /// Capsule along the entity's Y axis; total height 2 * (halfHeight + radius).
    /// "conjure.physics.capsule_collider".
    /// </summary>
    struct capsule_collider {
        f32 radius = 0.5f;
        f32 halfHeight = 0.5f;
        math::vec3 offset = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        bool isTrigger = false;
        one_way_face oneWay = one_way_face::OFF;

        [[nodiscard]] bool operator==(const capsule_collider &) const = default;
    };

    /// <summary>
    /// Convex hull of a collision mesh asset. "conjure.physics.convex_collider".
    /// </summary>
    struct convex_collider {
        assets::asset_ref<collision_mesh_asset> mesh = {};
        math::vec3 offset = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        f32 convexRadius = 0.05f;                         // ConvexHullShapeSettings inMaxConvexRadius
        bool isTrigger = false;
        one_way_face oneWay = one_way_face::OFF;
    };

    /// <summary>
    /// Triangle mesh of a collision mesh asset; STATIC and KINEMATIC bodies only.
    /// "conjure.physics.mesh_collider".
    /// </summary>
    struct mesh_collider {
        assets::asset_ref<collision_mesh_asset> mesh = {};
        bool isTrigger = false;
        one_way_face oneWay = one_way_face::OFF;
    };

    /// <summary>
    /// Optional surface properties; combined as sqrt(f1 * f2) and max(r1, r2). "conjure.physics.physics_material".
    /// </summary>
    struct physics_material {
        f32 friction = 0.5f;
        f32 restitution = 0.0f;

        [[nodiscard]] bool operator==(const physics_material &) const = default;
    };

    static_assert(sizeof(rigid_body) == 52, "rigid_body is the 52-byte C# RigidBodyData mirror (R48)");
    static_assert(alignof(rigid_body) == 4, "rigid_body is 4-aligned");
    static_assert(std::is_trivially_copyable_v<rigid_body>, "rigid_body must be trivially copyable");
    static_assert(sizeof(box_collider) == 44, "box_collider is the 44-byte BoxColliderData mirror");
    static_assert(sizeof(sphere_collider) == 20, "sphere_collider is the 20-byte SphereColliderData mirror");
    static_assert(sizeof(capsule_collider) == 40, "capsule_collider is the 40-byte CapsuleColliderData mirror");
    static_assert(sizeof(convex_collider) == 64, "convex_collider is the 64-byte ConvexColliderData mirror");
    static_assert(sizeof(mesh_collider) == 32, "mesh_collider is the 32-byte MeshColliderData mirror");
    static_assert(sizeof(physics_material) == 8, "physics_material is two floats");
    static_assert(std::is_trivially_copyable_v<convex_collider>, "convex_collider must be trivially copyable");
    static_assert(std::is_trivially_copyable_v<mesh_collider>, "mesh_collider must be trivially copyable");

    /// <summary>
    /// The colliders of one entity, null for a kind it has none of (an entity holds one of each at most).
    /// </summary>
    struct CONJURE_API collider_set {
        const box_collider *box = nullptr;
        const sphere_collider *sphere = nullptr;
        const capsule_collider *capsule = nullptr;
        const convex_collider *convex = nullptr;
        const mesh_collider *mesh = nullptr;

        /// <summary>
        /// Only the sensors or only the solids on this object.
        /// </summary>
        [[nodiscard]] collider_set matching(bool triggers) const noexcept;

        /// <summary>
        /// True if at least one collider is present, including one waiting for its asset.
        /// </summary>
        [[nodiscard]] bool any() const noexcept {
            return box != nullptr || sphere != nullptr || capsule != nullptr || convex != nullptr || mesh != nullptr;
        }
    };

    /// <summary>
    /// The rotation physics uses for an authored pose or collider, empty for an invalid placement.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<math::quat> collider_rotation(const math::quat &value) noexcept;

    /// <summary>
    /// Composes a body's pose with the same rotations used to simulate it, including each parent.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<math::transform> collider_pose(
      const ecs::world &world,
      ecs::entity target
    ) noexcept;

    /// <summary>
    /// Placement under the nearest rigid body. Only solid parts join, in the owner's rigid frame.
    /// The scale already includes the owner's. A trigger owner keeps the child's own body separate.
    /// </summary>
    struct child_collider_plan {
        ecs::entity owner = {};
        motion_type motion = motion_type::STATIC;
        math::vec3 position = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        math::vec3 scale = math::vec3(1.0f);
        bool joined = false;
        bool sensor = false;
        bool unscaled = false;
        bool invalid = false;

        [[nodiscard]] bool operator==(const child_collider_plan &) const = default;
    };

    /// <summary>
    /// What the physics world builds of an entity's colliders (14_physics.md 3.3), as its shape builder decides it:
    /// which colliders become part of the body; whether the body waits for a collision mesh to load (then nothing is
    /// built); whether it is a trigger (every collider is one); and whether the entity's scale applies to it (true for
    /// a unit scale; false where a collider cannot carry the scale, so the body is built unscaled).
    /// </summary>
    struct collider_body_plan {
        bool box = false;
        bool sphere = false;
        bool capsule = false;
        bool convex = false;
        bool mesh = false;
        bool pending = false;
        bool isTrigger = false;
        bool scaled = true;

        /// <summary>
        /// True when a body is built: no collision mesh is pending and at least one collider is kept.
        /// </summary>
        [[nodiscard]] bool builds() const noexcept {
            return !pending && (box || sphere || capsule || convex || mesh);
        }

        [[nodiscard]] bool operator==(const collider_body_plan &) const = default;
    };

    /// <summary>
    /// What the physics world builds of 'colliders' on a body of 'motion' (a rigid_body's motionType, STATIC without
    /// one) at the entity's world 'scale', decided without building anything, so an editor draws the body the world
    /// collides with. A convex or mesh collider without a mesh is left out, and so is a mesh collider on a DYNAMIC
    /// body; one whose collision mesh is not loaded makes the body pending. With mixed trigger flags the body is no
    /// trigger. A scale applies when every kept collider can carry it as Jolt's shapes take one: never a zero
    /// component, a sphere or capsule only uniformly, and a collider turned within the body only by a scale its turn
    /// keeps axis-aligned. A convex collider whose points make no hull is left out by the world but kept here (the
    /// plan builds no hull). An entity with a character_controller has no body of its colliders at all
    /// (character_capsule_of).
    /// </summary>
    [[nodiscard]] CONJURE_API collider_body_plan plan_collider_body(
      const collider_set &colliders,
      motion_type motion,
      const math::vec3 &scale
    ) noexcept;

    /// <summary>
    /// Resolve the active path at the current authored transforms for physics and the Scene overlay.
    /// A null owner leaves the object's existing body rules in effect.
    /// </summary>
    [[nodiscard]] CONJURE_API child_collider_plan plan_child_colliders(
      const ecs::world &world,
      ecs::entity entity,
      const collider_set &colliders
    ) noexcept;
}

CONJURE_REFLECT_ENUM(conjure::physics::motion_type, "conjure.physics.motion_type", STATIC, KINEMATIC, DYNAMIC);
CONJURE_REFLECT_FLAGS(conjure::physics::rigid_body_flags, "conjure.physics.rigid_body_flags",
    NONE,
    CONTINUOUS_COLLISION,
    KINEMATIC_MOVES_WITH_TRANSFORM,
    ALLOW_SLEEPING,
    START_ASLEEP,
    LOCK_ROTATION,
    LOCK_ROTATION_X,
    LOCK_ROTATION_Y,
    LOCK_ROTATION_Z,
    LOCK_TRANSLATION_X,
    LOCK_TRANSLATION_Y,
    LOCK_TRANSLATION_Z,
    USE_GYROSCOPIC_FORCE);

CONJURE_REFLECT_STRUCT(conjure::physics::rigid_body, "conjure.physics.rigid_body",
    CONJURE_FIELD(motionType),
    CONJURE_FIELD(layer, .min = 0.0, .max = 31.0),
    CONJURE_FIELD(flags),
    CONJURE_FIELD(mass, .min = 0.0),
    CONJURE_FIELD(linearDamping, .min = 0.0),
    CONJURE_FIELD(angularDamping, .min = 0.0),
    CONJURE_FIELD(gravityFactor),
    CONJURE_FIELD(maxLinearVelocity, .min = 0.0),
    CONJURE_FIELD(linearVelocity, .readOnly = true),
    CONJURE_FIELD(angularVelocity, .readOnly = true),
    CONJURE_FIELD(isSleeping, .readOnly = true));
CONJURE_REFLECT_ENUM(conjure::physics::one_way_face, "conjure.physics.one_way_face",
    OFF, UP, DOWN, RIGHT, LEFT, FORWARD, BACK);

CONJURE_REFLECT_STRUCT(conjure::physics::box_collider, "conjure.physics.box_collider",
    CONJURE_FIELD(halfExtents),
    CONJURE_FIELD(offset),
    CONJURE_FIELD(rotation),
    CONJURE_FIELD(isTrigger),
    CONJURE_FIELD(oneWay));
CONJURE_REFLECT_STRUCT(conjure::physics::sphere_collider, "conjure.physics.sphere_collider",
    CONJURE_FIELD(radius, .min = 0.0),
    CONJURE_FIELD(offset),
    CONJURE_FIELD(isTrigger),
    CONJURE_FIELD(oneWay));
CONJURE_REFLECT_STRUCT(conjure::physics::capsule_collider, "conjure.physics.capsule_collider",
    CONJURE_FIELD(radius, .min = 0.0),
    CONJURE_FIELD(halfHeight, .min = 0.0),
    CONJURE_FIELD(offset),
    CONJURE_FIELD(rotation),
    CONJURE_FIELD(isTrigger),
    CONJURE_FIELD(oneWay));
CONJURE_REFLECT_STRUCT(conjure::physics::convex_collider, "conjure.physics.convex_collider",
    CONJURE_FIELD(mesh),
    CONJURE_FIELD(offset),
    CONJURE_FIELD(rotation),
    CONJURE_FIELD(convexRadius, .min = 0.0),
    CONJURE_FIELD(isTrigger),
    CONJURE_FIELD(oneWay));
CONJURE_REFLECT_STRUCT(conjure::physics::mesh_collider, "conjure.physics.mesh_collider",
    CONJURE_FIELD(mesh),
    CONJURE_FIELD(isTrigger),
    CONJURE_FIELD(oneWay));
CONJURE_REFLECT_STRUCT(conjure::physics::physics_material, "conjure.physics.physics_material",
    CONJURE_FIELD(friction, .min = 0.0),
    CONJURE_FIELD(restitution, .min = 0.0));

CONJURE_COMPONENT(conjure::physics::rigid_body, "conjure.physics.rigid_body");
CONJURE_COMPONENT(conjure::physics::box_collider, "conjure.physics.box_collider");
CONJURE_COMPONENT(conjure::physics::sphere_collider, "conjure.physics.sphere_collider");
CONJURE_COMPONENT(conjure::physics::capsule_collider, "conjure.physics.capsule_collider");
CONJURE_COMPONENT(conjure::physics::convex_collider, "conjure.physics.convex_collider");
CONJURE_COMPONENT(conjure::physics::mesh_collider, "conjure.physics.mesh_collider");
CONJURE_COMPONENT(conjure::physics::physics_material, "conjure.physics.physics_material");

CONJURE_REFLECT_ENUM(conjure::physics::joint_kind, "conjure.physics.joint_kind", HINGE, SLIDER, FIXED, DISTANCE);
CONJURE_REFLECT_ENUM(conjure::physics::joint_drive, "conjure.physics.joint_drive", OFF, SPRING, SPEED);
CONJURE_REFLECT_ENUM(conjure::physics::joint_body, "conjure.physics.joint_body", SELF, PARENT);
CONJURE_REFLECT_STRUCT(conjure::physics::joint, "conjure.physics.joint",
    CONJURE_FIELD(other),
    CONJURE_FIELD(body),
    CONJURE_FIELD(toWorld),
    CONJURE_FIELD(collideConnected),
    CONJURE_FIELD(kind),
    CONJURE_FIELD(anchor),
    CONJURE_FIELD(axis),
    CONJURE_FIELD(limits),
    CONJURE_FIELD(drive),
    CONJURE_FIELD(spring),
    CONJURE_FIELD(minimumAngle, .min = -3.14159265, .max = 0.0, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(maximumAngle, .min = 0.0, .max = 3.14159265, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(minimumTravel, .max = 0.0),
    CONJURE_FIELD(maximumTravel, .min = 0.0),
    CONJURE_FIELD(angularSpeed, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(speed),
    CONJURE_FIELD(frequency, .min = 0.01, .max = 1000.0),
    CONJURE_FIELD(damping, .min = 0.0, .max = 100.0),
    CONJURE_FIELD(maxForce, .min = 0.0),
    CONJURE_FIELD(minimumLength, .min = 0.0),
    CONJURE_FIELD(maximumLength, .min = 0.0),
    CONJURE_FIELD(otherAnchor),
    CONJURE_FIELD(worldOffset));
CONJURE_COMPONENT(conjure::physics::joint, "conjure.physics.joint");

CONJURE_REFLECT_STRUCT(conjure::physics::moving_platform, "conjure.physics.moving_platform",
    CONJURE_FIELD_HIDDEN(reserved));
CONJURE_COMPONENT(conjure::physics::moving_platform, "conjure.physics.moving_platform");
