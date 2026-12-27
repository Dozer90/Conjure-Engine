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
    /// <summary>
    /// Turns about Axis, like a door or a wheel.
    /// </summary>
    Hinge,

    /// <summary>
    /// Moves along Axis without turning, like a drawer or a lift.
    /// </summary>
    Slider,

    /// <summary>
    /// Holds the two bodies together as they stood when the joint was made.
    /// </summary>
    Fixed,

    /// <summary>
    /// Keeps the two anchors between MinimumLength and MaximumLength: a rope, a rod, or a spring.
    /// </summary>
    Distance,
}

/// <summary>
/// A free joint, a spring returning to its starting pose, or a motor driving at a set speed.
/// </summary>
public enum JointDrive : byte
{
    /// <summary>
    /// Moves freely, within the limits.
    /// </summary>
    Off,

    /// <summary>
    /// Pulls back to the starting pose with Frequency and Damping.
    /// </summary>
    Spring,

    /// <summary>
    /// Drives at AngularSpeed (Hinge) or Speed (Slider), with at most MaxForce.
    /// </summary>
    Speed,
}

/// <summary>
/// Which body supplies the pivot and axis of a joint.
/// </summary>
public enum JointBody : byte
{
    /// <summary>
    /// The body of the entity that holds the joint.
    /// </summary>
    Self,

    /// <summary>
    /// The body of that entity's parent, so one body can have several joints on its children.
    /// </summary>
    Parent,
}

/// <summary>
/// Helps loose objects ride this body when it starts, turns, or stops.
/// </summary>
[NativeComponent("conjure.physics.moving_platform")]
[StructLayout(LayoutKind.Sequential)]
public struct MovingPlatformData : IComponent
{
    /// <summary>
    /// Reserved for the engine: leave it 0.
    /// </summary>
    public byte Reserved;
}

/// <summary>
/// A joint between two bodies, or between a body and the world. Set ToWorld to false when choosing another body.
/// A missing partner leaves the joint inactive. Angles use radians, travel uses metres.
/// Speeds use the same units per second. Zero MaxForce leaves the motor uncapped.
/// </summary>
[NativeComponent("conjure.physics.joint")]
[StructLayout(LayoutKind.Sequential)]
public struct JointData : IComponent
{
    /// <summary>
    /// The other body. Without one, and with ToWorld set, the joint holds the body to the world.
    /// </summary>
    public EntityHandle Other;

    /// <summary>
    /// Which body the joint belongs to: this entity's, or its parent's.
    /// </summary>
    public JointBody Body;

    /// <summary>
    /// Holds the body to the world while Other is empty. False with an empty Other leaves the joint inactive.
    /// </summary>
    public NativeBool ToWorld;

    /// <summary>
    /// Lets the two bodies touch each other while they are connected.
    /// </summary>
    public NativeBool CollideConnected;

    /// <summary>
    /// The motion the joint allows.
    /// </summary>
    public JointKind Kind;

    /// <summary>
    /// The pivot, in metres in the entity's own space, before its scale.
    /// </summary>
    public Vector3 Anchor;

    /// <summary>
    /// The direction a Hinge turns about or a Slider moves along, in the entity's own space. Not zero.
    /// </summary>
    public Vector3 Axis;

    /// <summary>
    /// Stops a Hinge at its two angles, or a Slider at its two travel distances.
    /// </summary>
    public NativeBool Limits;

    /// <summary>
    /// What moves a Hinge or a Slider: nothing, a spring, or a set speed.
    /// </summary>
    public JointDrive Drive;

    /// <summary>
    /// Lets a Distance joint of one length stretch and compress, with Frequency and Damping.
    /// </summary>
    public NativeBool Spring;

    /// <summary>
    /// Unused: keeps the layout equal to the engine's.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// The lower stop of a Hinge, in radians from the starting angle: zero or less.
    /// </summary>
    public float MinimumAngle;

    /// <summary>
    /// The upper stop of a Hinge, in radians from the starting angle: zero or more.
    /// </summary>
    public float MaximumAngle;

    /// <summary>
    /// The lower stop of a Slider, in metres from the starting point.
    /// </summary>
    public float MinimumTravel;

    /// <summary>
    /// The upper stop of a Slider, in metres from the starting point.
    /// </summary>
    public float MaximumTravel;

    /// <summary>
    /// The speed of a driven Hinge, in radians per second about Axis. A negative speed turns the other way.
    /// </summary>
    public float AngularSpeed;

    /// <summary>
    /// The speed of a driven Slider, in metres per second along Axis. A negative speed moves the other way.
    /// </summary>
    public float Speed;

    /// <summary>
    /// How fast a spring swings, in hertz: higher is stiffer.
    /// </summary>
    public float Frequency;

    /// <summary>
    /// How soon a spring comes to rest: 1 stops it without a swing, 0 lets it swing on.
    /// </summary>
    public float Damping;

    /// <summary>
    /// The most a drive may push: a torque in N m for a Hinge, a force in N for a Slider. Zero means no limit.
    /// </summary>
    public float MaxForce;

    /// <summary>
    /// The shortest length of a Distance joint in metres: zero for a rope, MaximumLength for a rod or a spring.
    /// </summary>
    public float MinimumLength;

    /// <summary>
    /// The longest length of a Distance joint, in metres. More than zero.
    /// </summary>
    public float MaximumLength;

    /// <summary>
    /// The end of a Distance joint on Other, in metres in that entity's own space, before its scale.
    /// </summary>
    public Vector3 OtherAnchor;

    /// <summary>
    /// The end of a Distance joint held to the world, in metres from where the pivot started.
    /// </summary>
    public Vector3 WorldOffset;

    /// <summary>
    /// The engine's defaults: a free Hinge to the world about the entity's own up.
    /// </summary>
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
    /// <summary>
    /// A fixed object, such as a wall or the floor.
    /// </summary>
    Static,

    /// <summary>
    /// A body you move by script, such as a lift that carries other objects.
    /// </summary>
    Kinematic,

    /// <summary>
    /// A body that responds to gravity, forces, and collisions.
    /// </summary>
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
    /// <summary>
    /// Leave all the optional body switches off.
    /// </summary>
    None = 0,

    /// <summary>
    /// Check the path between positions to help fast bodies hit thin obstacles.
    /// </summary>
    ContinuousCollision = 1 << 0,

    /// <summary>
    /// Move a kinematic body to its new transform over the physics step so it can push other objects.
    /// </summary>
    KinematicMovesWithTransform = 1 << 1,

    /// <summary>
    /// Let the body sleep when it comes to rest.
    /// </summary>
    AllowSleeping = 1 << 2,

    /// <summary>
    /// Start the body asleep until something wakes it.
    /// </summary>
    StartAsleep = 1 << 3,

    /// <summary>
    /// Stop the body turning around any axis.
    /// </summary>
    LockRotation = 1 << 4,

    /// <summary>
    /// Stop the body turning around the world's X axis.
    /// </summary>
    LockRotationX = 1 << 5,

    /// <summary>
    /// Stop the body turning around the world's Y axis.
    /// </summary>
    LockRotationY = 1 << 6,

    /// <summary>
    /// Stop the body turning around the world's Z axis.
    /// </summary>
    LockRotationZ = 1 << 7,

    /// <summary>
    /// Prevent movement along the world's X axis.
    /// </summary>
    LockTranslationX = 1 << 8,

    /// <summary>
    /// Prevent movement along the world's Y axis.
    /// </summary>
    LockTranslationY = 1 << 9,

    /// <summary>
    /// Prevent movement along the world's Z axis.
    /// </summary>
    LockTranslationZ = 1 << 10,

    /// <summary>
    /// Include the gyroscopic effect when the body spins.
    /// </summary>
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

    /// <summary>
    /// Walks on at its full speed while an object no heavier than the character lies on its head. Without it, the
    /// object holds the character back as it would any other body.
    /// </summary>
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
    /// <summary>
    /// Choose whether the body stays fixed, follows your script, or moves under forces.
    /// </summary>
    public MotionType MotionType;

    /// <summary>
    /// The collision layer number. Set which layers meet under Layers in Project Settings.
    /// </summary>
    public byte Layer;

    /// <summary>
    /// Combine RigidBodyFlags to control sleeping, fast collisions, and which axes can move or turn.
    /// Leave at least one direction of movement or rotation free or all the locks are ignored.
    /// </summary>
    public RigidBodyFlags Flags;

    /// <summary>
    /// Mass in kilograms. Set it to zero to calculate the mass from the colliders.
    /// </summary>
    public float Mass;

    /// <summary>
    /// How quickly the body loses speed on its own, per second. Zero turns off this drag.
    /// </summary>
    public float LinearDamping;

    /// <summary>
    /// How quickly the body loses spin on its own, per second. Zero turns off this drag.
    /// </summary>
    public float AngularDamping;

    /// <summary>
    /// Multiply gravity for this body. Use 1 for normal gravity or 0 for weightlessness.
    /// </summary>
    public float GravityFactor;

    /// <summary>
    /// The speed limit in metres per second, 500 by default. Zero holds the body in place instead of removing the
    /// limit.
    /// </summary>
    public float MaxLinearVelocity;

    /// <summary>
    /// Velocity along the three axes in metres per second. Use Rigidbody to change it during play.
    /// </summary>
    public Vector3 LinearVelocity;

    /// <summary>
    /// Spin around the three axes in radians per second. Use Rigidbody to change it during play.
    /// </summary>
    public Vector3 AngularVelocity;

    /// <summary>
    /// True while a moving body rests. The running game fills it in, so writing it changes nothing. Use Rigidbody.Sleep
    /// or Rigidbody.WakeUp instead.
    /// </summary>
    public NativeBool IsSleeping;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad0;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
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
    /// <summary>
    /// Half the size of the box along each axis, in metres before the object's scale applies.
    /// </summary>
    public Vector3 HalfExtents;

    /// <summary>
    /// Where the centre of the box sits relative to the object, in metres before scaling.
    /// </summary>
    public Vector3 Offset;

    /// <summary>
    /// How the box is turned relative to the object.
    /// </summary>
    public Quaternion Rotation;

    /// <summary>
    /// Let other bodies pass through the box and report overlaps to scripts. For a separate trigger
    /// on a solid object, put this box on a child.
    /// </summary>
    public NativeBool IsTrigger;
    /// <summary>The side that stops bodies. Triggers detect both ways regardless of this choice.</summary>
    public OneWayFace OneWay;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
    public byte Pad1;

    /// <summary>
    /// Reserved. Leave at zero.
    /// </summary>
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
    /// <summary>The side that stops bodies. Triggers detect both ways regardless of this choice.</summary>
    public OneWayFace OneWay;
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
    /// <summary>The side that stops bodies. Triggers detect both ways regardless of this choice.</summary>
    public OneWayFace OneWay;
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
    /// <summary>The side that stops bodies. Triggers detect both ways regardless of this choice.</summary>
    public OneWayFace OneWay;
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
    /// <summary>The side that stops bodies. Triggers detect both ways regardless of this choice.</summary>
    public OneWayFace OneWay;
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

/// <summary>
/// How much of the ground's speed a character keeps on a jump or a step off the edge.
/// </summary>
public enum PlatformLeave : byte
{
    /// <summary>
    /// Keeps the ground's speed along the ground, not its rise or fall. The default.
    /// </summary>
    KeepSidewaysSpeed,

    /// <summary>
    /// Keeps the ground's whole speed: a rising lift throws a jump higher, a sinking one holds it back.
    /// </summary>
    KeepAllSpeed,

    /// <summary>
    /// Keeps the ground's speed except its fall, so a sinking lift never makes a jump lower.
    /// </summary>
    KeepAllButDownwardSpeed,

    /// <summary>
    /// Keeps none of the ground's speed.
    /// </summary>
    DropSpeed,
}

// 72 bytes.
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
    /// <summary>Follow the ground under the character. On by default.</summary>
    public NativeBool RideMovingGround;
    /// <summary>Choose how much of the platform's speed to keep when leaving it.</summary>
    public PlatformLeave WhenLeavingAPlatform;
    public Vector3 Velocity;
    public GroundState Ground;
    /// <summary>Let friction limit how fast the character picks up or loses the ground's sideways speed.</summary>
    public NativeBool SlideOnMovingGround;
    public byte Pad3;
    public byte Pad4;
    public Vector3 GroundNormal;
    public EntityHandle GroundEntity;
    /// <summary>
    /// How much walking works against a slide: 0 leaves the slide alone, 1 stops it at once.
    /// </summary>
    public float CounterSlide;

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
        RideMovingGround = true,
        WhenLeavingAPlatform = PlatformLeave.KeepSidewaysSpeed,
        Ground = GroundState.InAir,
        GroundNormal = Vector3.UnitY,
        CounterSlide = 0.5f,
    };
}

/// <summary>Choose which local face blocks movement. The collider's rotation turns the face with it.</summary>
public enum OneWayFace : byte
{
    /// <summary>Block from either side.</summary>
    Off,
    /// <summary>Block from local +Y.</summary>
    Up,
    /// <summary>Block from local -Y.</summary>
    Down,
    /// <summary>Block from local +X.</summary>
    Right,
    /// <summary>Block from local -X.</summary>
    Left,
    /// <summary>Block from local -Z.</summary>
    Forward,
    /// <summary>Block from local +Z.</summary>
    Back,
}
