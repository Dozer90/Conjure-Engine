using System;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Conjure.Components;

// The physics component mirrors (docs/design/15_bindings.md 2.6, 14_physics.md 2.3, R48). Fields named Pad*
// only make the managed layout agree with the C++ one and take no part in the layout hash (R61).

/// <summary>
/// The motion allowed between two bodies.
/// </summary>
public enum JointKind : byte
{
    Hinge,
    Slider,
    Fixed,
    Distance,
}

/// <summary>
/// A free joint, a spring returning to its starting pose, or a motor driving at a set speed.
/// </summary>
public enum JointDrive : byte
{
    Off,
    Spring,
    Speed,
}

/// <summary>
/// Which body supplies the pivot and axis of a joint.
/// </summary>
public enum JointBody : byte
{
    Self,
    Parent,
}

/// <summary>
/// A local joint. Set ToWorld to false when choosing another body.
/// A missing partner leaves the joint inactive. Angles use radians, travel uses metres.
/// Speeds use the same units per second. Zero MaxForce leaves the motor uncapped.
/// </summary>
[NativeComponent("conjure.physics.joint")]
[StructLayout(LayoutKind.Sequential)]
public struct JointData : IComponent
{
    public EntityHandle Other;
    public JointBody Body;
    public NativeBool ToWorld;
    public NativeBool CollideConnected;
    public JointKind Kind;
    public Vector3 Anchor;
    public Vector3 Axis;

    public NativeBool Limits;
    public JointDrive Drive;
    public NativeBool Spring;
    public byte Pad1;
    public float MinimumAngle;
    public float MaximumAngle;
    public float MinimumTravel;
    public float MaximumTravel;
    public float AngularSpeed;
    public float Speed;
    public float Frequency;
    public float Damping;
    public float MaxForce;
    public float MinimumLength;
    public float MaximumLength;
    public Vector3 OtherAnchor;
    public Vector3 WorldOffset;

    public static JointData Default => new()
    {
        ToWorld = true,
        Axis = Vector3.UnitY,
        MinimumAngle = -1.57079633f,
        MaximumAngle = 1.57079633f,
        MaximumTravel = 1.0f,
        MaximumLength = 1.0f,
        WorldOffset = Vector3.UnitY,
        Frequency = 2.0f,
        Damping = 0.8f,
    };
}

// Mirrors physics::motion_type.
/// <summary>
/// How a rigid body moves: Static never moves, Kinematic follows its transform or velocity and pushes dynamic
/// bodies aside, Dynamic is simulated (forces, gravity and collisions move it).
/// </summary>
public enum MotionType : byte
{
    Static,
    Kinematic,
    Dynamic,
}

// Mirrors physics::rigid_body_flags.
/// <summary>
/// Switches of a rigid body: continuous collision for fast bodies, a kinematic body that follows its transform
/// instead of its velocity, sleeping, starting asleep, rotation and translation locks, and gyroscopic force.
/// </summary>
[Flags]
public enum RigidBodyFlags : ushort
{
    None = 0,
    ContinuousCollision = 1 << 0,
    KinematicMovesWithTransform = 1 << 1,
    AllowSleeping = 1 << 2,
    StartAsleep = 1 << 3,
    LockRotation = 1 << 4,
    LockRotationX = 1 << 5,
    LockRotationY = 1 << 6,
    LockRotationZ = 1 << 7,
    LockTranslationX = 1 << 8,
    LockTranslationY = 1 << 9,
    LockTranslationZ = 1 << 10,
    UseGyroscopicForce = 1 << 11,
}

// Mirrors physics::ground_state.
/// <summary>
/// Where a character stands: on walkable ground, on ground too steep to walk, touching something that does not
/// hold it up, or in the air.
/// </summary>
public enum GroundState : byte
{
    OnGround,
    OnSteepGround,
    NotSupported,
    InAir,
}

// Mirrors physics::character_flags.
/// <summary>
/// Switches of a character: stick to the floor when stepping down, walk up stairs, apply gravity while not on the
/// ground, and keep walking while an object no heavier than the character lies on its head.
/// </summary>
[Flags]
public enum CharacterFlags : byte
{
    None = 0,
    StickToFloor = 1 << 0,
    WalkStairs = 1 << 1,
    ApplyGravity = 1 << 2,
    WalkUnderObjects = 1 << 3,
}

// 52 bytes.
/// <summary>
/// A rigid body: how the entity moves (MotionType), its mass, damping, gravity factor and speed limit. LinearVelocity,
/// AngularVelocity and IsSleeping are written back by every physics step; change them through the Rigidbody facade. The
/// velocities are the ones the body has: zero while it is Static, and the velocity of its last move while it is
/// Kinematic and follows its transform. A Static body that is released starts at rest, unless a velocity is set with
/// the change (in the same data, or through Rigidbody after it); one written into a Static body's data is dropped. A
/// carried body that is let go keeps the velocity of its last move, as a thrown thing does, unless another is set with
/// the change; from the step after a teleport it shows no velocity, and let go then it starts at rest where it was put
/// (a Dynamic body then falls as usual). A body asleep on something that is moved, resized, made a trigger, put on
/// another layer or destroyed wakes and falls, and so does one resting on a Kinematic body that starts to move.
/// </summary>
[NativeComponent("conjure.physics.rigid_body")]
[StructLayout(LayoutKind.Sequential)]
public struct RigidBodyData : IComponent
{
    public MotionType MotionType;
    public byte Layer;
    public RigidBodyFlags Flags;
    public float Mass;
    public float LinearDamping;
    public float AngularDamping;
    public float GravityFactor;
    public float MaxLinearVelocity;
    public Vector3 LinearVelocity;
    public Vector3 AngularVelocity;
    public NativeBool IsSleeping;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;

    /// <summary>
    /// The engine's defaults: a dynamic 1 kg body that may sleep.
    /// </summary>
    public static RigidBodyData Default => new RigidBodyData
    {
        MotionType = MotionType.Dynamic,
        Flags = RigidBodyFlags.AllowSleeping,
        Mass = 1.0f,
        LinearDamping = 0.05f,
        AngularDamping = 0.05f,
        GravityFactor = 1.0f,
        MaxLinearVelocity = 500.0f,
    };
}

// 44 bytes.
/// <summary>
/// A box collider: HalfExtents are its half-sizes in metres, placed at Offset and turned by Rotation in the entity's
/// space. IsTrigger makes it a trigger volume, which other bodies pass through.
/// </summary>
[NativeComponent("conjure.physics.box_collider")]
[StructLayout(LayoutKind.Sequential)]
public struct BoxColliderData : IComponent
{
    public Vector3 HalfExtents;
    public Vector3 Offset;
    public Quaternion Rotation;
    public NativeBool IsTrigger;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;

    public static BoxColliderData Default => new BoxColliderData
    {
        HalfExtents = new Vector3(0.5f),
        Rotation = Quaternion.Identity,
    };
}

// 20 bytes.
/// <summary>
/// A sphere collider of Radius metres, centred at Offset in the entity's space. IsTrigger makes it a trigger volume,
/// which other bodies pass through.
/// </summary>
[NativeComponent("conjure.physics.sphere_collider")]
[StructLayout(LayoutKind.Sequential)]
public struct SphereColliderData : IComponent
{
    public float Radius;
    public Vector3 Offset;
    public NativeBool IsTrigger;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;

    public static SphereColliderData Default => new SphereColliderData { Radius = 0.5f };
}

// 40 bytes.
/// <summary>
/// A capsule collider along the entity's Y axis: Radius and HalfHeight (metres) make a total height of 2 * (HalfHeight
/// + Radius), placed at Offset and turned by Rotation. IsTrigger makes it a trigger volume, which other bodies pass
/// through.
/// </summary>
[NativeComponent("conjure.physics.capsule_collider")]
[StructLayout(LayoutKind.Sequential)]
public struct CapsuleColliderData : IComponent
{
    public float Radius;
    public float HalfHeight;
    public Vector3 Offset;
    public Quaternion Rotation;
    public NativeBool IsTrigger;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;

    public static CapsuleColliderData Default => new CapsuleColliderData
    {
        Radius = 0.5f,
        HalfHeight = 0.5f,
        Rotation = Quaternion.Identity,
    };
}

// 64 bytes.
/// <summary>
/// A convex collider: the convex hull of Mesh, a collision mesh asset, placed at Offset and turned by Rotation;
/// ConvexRadius (metres) rounds the hull's corners. IsTrigger makes it a trigger volume, which other bodies pass
/// through. Clearing Mesh while the game runs takes the hull out of the body; a body left with no other collider is
/// removed until one gives it a shape again.
/// </summary>
[NativeComponent("conjure.physics.convex_collider")]
[StructLayout(LayoutKind.Sequential)]
public struct ConvexColliderData : IComponent
{
    public AssetRef<CollisionMeshAsset> Mesh;
    public Vector3 Offset;
    public Quaternion Rotation;
    public float ConvexRadius;
    public NativeBool IsTrigger;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
    public uint Pad3;

    public static ConvexColliderData Default => new ConvexColliderData
    {
        Rotation = Quaternion.Identity,
        ConvexRadius = 0.05f,
    };
}

// 32 bytes.
/// <summary>
/// A mesh collider: the triangles of Mesh, a collision mesh asset. Only static and kinematic bodies use it: a body made
/// dynamic leaves it out until it is static or kinematic again. IsTrigger makes it a trigger volume, which other bodies
/// pass through. Clearing Mesh while the game runs, like making the body dynamic, removes a body that has no other
/// collider until one gives it a shape again.
/// </summary>
[NativeComponent("conjure.physics.mesh_collider")]
[StructLayout(LayoutKind.Sequential)]
public struct MeshColliderData : IComponent
{
    public AssetRef<CollisionMeshAsset> Mesh;
    public NativeBool IsTrigger;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
    public uint Pad3;
}

// 8 bytes.
/// <summary>
/// Surface properties for the entity's colliders: Friction and Restitution (bounciness). Two touching bodies combine
/// them as sqrt(f1 * f2) for friction and max(r1, r2) for restitution.
/// </summary>
[NativeComponent("conjure.physics.physics_material")]
[StructLayout(LayoutKind.Sequential)]
public struct PhysicsMaterialData : IComponent
{
    public float Friction;
    public float Restitution;

    public static PhysicsMaterialData Default => new PhysicsMaterialData { Friction = 0.5f };
}

// 68 bytes.
/// <summary>
/// A character controller: the capsule a character moves as, with its slope and step limits, and the ground report of
/// the last physics step. The CharacterController facade moves it.
/// </summary>
[NativeComponent("conjure.physics.character_controller")]
[StructLayout(LayoutKind.Sequential)]
public struct CharacterControllerData : IComponent
{
    public float Radius;
    public float Height;

    /// <summary>
    /// The steepest walkable ground, in radians (the editor shows it in degrees).
    /// </summary>
    public float MaxSlopeAngleRadians;
    public float StepHeight;
    public float Mass;
    public float MaxStrength;
    public float Padding;
    public byte Layer;
    public CharacterFlags Flags;
    public byte Pad0;
    public byte Pad1;
    public Vector3 Velocity;
    public GroundState Ground;
    public byte Pad2;
    public byte Pad3;
    public byte Pad4;
    public Vector3 GroundNormal;
    public EntityHandle GroundEntity;

    public static CharacterControllerData Default => new CharacterControllerData
    {
        Radius = 0.3f,
        Height = 1.8f,
        MaxSlopeAngleRadians = MathF.PI / 4.0f,
        StepHeight = 0.4f,
        Mass = 70.0f,
        MaxStrength = 100.0f,
        Padding = 0.02f,
        Flags = CharacterFlags.StickToFloor | CharacterFlags.WalkStairs | CharacterFlags.ApplyGravity
            | CharacterFlags.WalkUnderObjects,
        Ground = GroundState.InAir,
        GroundNormal = Vector3.UnitY,
    };
}
