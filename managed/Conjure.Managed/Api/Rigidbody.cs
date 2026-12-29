using System;
using System.Numerics;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The rigid body facade of an entity: velocities, forces and kinematic moves through the physics_* entries, which need
/// a RigidBodyData on the entity (ConjureNativeException(ComponentMissing) otherwise; Data goes through
/// Entity.GetComponent / SetComponent and throws InvalidOperationException instead) and a physics world
/// (NotSupportedException when physics is off). A request the entity's kind of body cannot take is an ArgumentException
/// (native WRONG_BODY_KIND): a force or torque on a body that is not dynamic, a velocity on a static body,
/// MoveKinematic on anything but a kinematic body that does not follow its transform, and all of these on an entity
/// that also carries a character controller. The kind is the one the rigid_body component describes now, so a motion
/// type set this frame already counts; a body the engine has not created yet (added since the last fixed step) accepts
/// every request and drops, with a count, what it cannot take. IsSleeping never throws. On an entity Entity.Create or
/// Prefab.Instantiate reserved in the current ComponentQuery scope the requests and setters never throw: they are kept
/// and made in call order once the scope closed and the entity exists (a failure then is logged at ERROR); the getters
/// throw EntityNotAliveException until then.
/// </summary>
public readonly struct Rigidbody
{
    /// <summary>
    /// The entity whose rigid body you move or read through this Rigidbody.
    /// </summary>
    public readonly Entity Entity;

    public Rigidbody(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>
    /// True when the entity carries a rigid body; false in a world without the physics components (a build
    /// without physics), where Entity.HasComponent&lt;RigidBodyData&gt; throws.
    /// </summary>
    public bool Exists => ComponentType<RigidBodyData>.Id != 0 && Entity.HasComponent<RigidBodyData>();

    /// <summary>
    /// The rigid body's own switch. Returns false if absent. Writes during a query take effect when
    /// its outermost scope closes. Setting it throws EntityNotAliveException for a dead entity or
    /// InvalidOperationException if the component is missing.
    /// </summary>
    public bool Enabled
    {
        get => Entity.IsComponentEnabled<RigidBodyData>();
        set => Entity.SetComponentEnabled<RigidBodyData>(value);
    }

    public unsafe Vector3 LinearVelocity
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsGetLinearVelocity, NativeFunction.PhysicsGetLinearVelocity);
            Vector3 value = Vector3.Zero;
            NativeCheck.ThrowIfFailed(api->PhysicsGetLinearVelocity(Entity.Id, &value), NativeFunction.PhysicsGetLinearVelocity);
            return value;
        }
        set
        {
            if (Defer((this, value), static state => state.Item1.LinearVelocity = state.Item2))
            {
                return;
            }
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsSetLinearVelocity, NativeFunction.PhysicsSetLinearVelocity);
            NativeCheck.ThrowIfFailed(api->PhysicsSetLinearVelocity(Entity.Id, &value), NativeFunction.PhysicsSetLinearVelocity);
        }
    }

    public unsafe Vector3 AngularVelocity
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsGetAngularVelocity, NativeFunction.PhysicsGetAngularVelocity);
            Vector3 value = Vector3.Zero;
            NativeCheck.ThrowIfFailed(api->PhysicsGetAngularVelocity(Entity.Id, &value), NativeFunction.PhysicsGetAngularVelocity);
            return value;
        }
        set
        {
            if (Defer((this, value), static state => state.Item1.AngularVelocity = state.Item2))
            {
                return;
            }
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsSetAngularVelocity, NativeFunction.PhysicsSetAngularVelocity);
            NativeCheck.ThrowIfFailed(api->PhysicsSetAngularVelocity(Entity.Id, &value), NativeFunction.PhysicsSetAngularVelocity);
        }
    }

    /// <summary>
    /// Applies a force, impulse, velocity change or acceleration at the centre of mass in the next fixed
    /// step. All four modes work when the collider supplies the mass, even on the frame you create the body.
    /// Dynamic bodies only (ArgumentException otherwise).
    /// </summary>
    public unsafe void AddForce(Vector3 force, ForceMode mode = ForceMode.Force)
    {
        if (Defer((this, force, mode), static state => state.Item1.AddForce(state.Item2, state.Item3)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsAddForce, NativeFunction.PhysicsAddForce);
        NativeCheck.ThrowIfFailed(api->PhysicsAddForce(Entity.Id, &force, (byte)mode), NativeFunction.PhysicsAddForce);
    }

    /// <summary>
    /// Applies a force at a world point, which can also produce torque. All four modes work when the
    /// collider supplies the mass. Dynamic bodies only (ArgumentException otherwise).
    /// </summary>
    public unsafe void AddForceAtPosition(Vector3 force, Vector3 worldPoint, ForceMode mode = ForceMode.Force)
    {
        if (Defer(
            (this, force, worldPoint, mode),
            static state => state.Item1.AddForceAtPosition(state.Item2, state.Item3, state.Item4)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsAddForceAt, NativeFunction.PhysicsAddForceAt);
        NativeCheck.ThrowIfFailed(
            api->PhysicsAddForceAt(Entity.Id, &force, &worldPoint, (byte)mode),
            NativeFunction.PhysicsAddForceAt);
    }

    /// <summary>
    /// Applies a torque (Force or Impulse only; the other modes are ArgumentException). Dynamic bodies only
    /// (ArgumentException otherwise).
    /// </summary>
    public unsafe void AddTorque(Vector3 torque, ForceMode mode = ForceMode.Force)
    {
        if (Defer((this, torque, mode), static state => state.Item1.AddTorque(state.Item2, state.Item3)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsAddTorque, NativeFunction.PhysicsAddTorque);
        NativeCheck.ThrowIfFailed(api->PhysicsAddTorque(Entity.Id, &torque, (byte)mode), NativeFunction.PhysicsAddTorque);
    }

    /// <summary>
    /// Moves a kinematic body to 'target' over the next fixed step (velocity-driven, pushes dynamic bodies). The body
    /// stops at 'target' after that step: the velocity the move gave it is zeroed, unless a velocity is set (or a new
    /// move made) after this call, or the body is made dynamic before the next step.
    /// ArgumentException for a static or dynamic body and for a kinematic body with
    /// KINEMATIC_MOVES_WITH_TRANSFORM, which is moved by writing its Transform.
    /// Throws ArgumentException if any component is non-finite or the rotation length is at most 1e-6.
    /// Rotations outside the unit tolerance are normalised.
    /// </summary>
    public unsafe void MoveKinematic(in TransformData target)
    {
        if (Defer((this, target), static state => state.Item1.MoveKinematic(in state.Item2)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsMoveKinematic, NativeFunction.PhysicsMoveKinematic);
        fixed (TransformData* pinned = &target)
        {
            NativeCheck.ThrowIfFailed(api->PhysicsMoveKinematic(Entity.Id, pinned), NativeFunction.PhysicsMoveKinematic);
        }
    }

    /// <summary>
    /// Sets the body pose at once, without sweeping. Works for every kind of body.
    /// Throws ArgumentException if any component is non-finite or the rotation length is at most 1e-6.
    /// Rotations outside the unit tolerance are normalised.
    /// </summary>
    public unsafe void Teleport(in TransformData target)
    {
        if (Defer((this, target), static state => state.Item1.Teleport(in state.Item2)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsTeleport, NativeFunction.PhysicsTeleport);
        fixed (TransformData* pinned = &target)
        {
            NativeCheck.ThrowIfFailed(api->PhysicsTeleport(Entity.Id, pinned), NativeFunction.PhysicsTeleport);
        }
    }

    /// <summary>
    /// True when the body is asleep; false for a dead entity or one without a body.
    /// </summary>
    public unsafe bool IsSleeping
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsIsSleeping, NativeFunction.PhysicsIsSleeping);
            return api->PhysicsIsSleeping(Entity.Id) > 0;
        }
    }

    /// <summary>
    /// Requests sleep at the next physics step. A later WakeUp, a change of gravity, or movement of a
    /// support can wake the body again. Static bodies are already asleep.
    /// </summary>
    public unsafe void Sleep()
    {
        if (Defer(this, static facade => facade.Sleep()))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsSleep, NativeFunction.PhysicsSleep);
        NativeCheck.ThrowIfFailed(api->PhysicsSleep(Entity.Id), NativeFunction.PhysicsSleep);
    }

    /// <summary>
    /// Wakes a sleeping body; does nothing for a static body, which cannot be woken (IsSleeping stays true).
    /// </summary>
    public unsafe void WakeUp()
    {
        if (Defer(this, static facade => facade.WakeUp()))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsWake, NativeFunction.PhysicsWake);
        NativeCheck.ThrowIfFailed(api->PhysicsWake(Entity.Id), NativeFunction.PhysicsWake);
    }

    /// <summary>
    /// The rigid_body component itself (mass, damping, flags, runtime velocities); the setter writes it back
    /// through component_set. Both throw EntityNotAliveException for a dead entity and
    /// InvalidOperationException when the entity has no rigid body (Entity.GetComponent / SetComponent).
    /// </summary>
    public RigidBodyData Data
    {
        get => Entity.GetComponent<RigidBodyData>();
        set
        {
            if (Defer((this, value), static state => state.Item1.Data = state.Item2))
            {
                return;
            }
            Entity.SetComponent(in value);
        }
    }

    /// <summary>
    /// Keeps a request for the end of the ComponentQuery scope that reserved the entity (ReservedWrites); false
    /// when the entity is not reserved and the caller makes the request now.
    /// </summary>
    private bool Defer<TState>(TState state, Action<TState> write) => ReservedWrites.TryDefer(Entity, state, write);
}

// Mirrors conjure_force_mode.
/// <summary>
/// How Rigidbody.AddForce and AddForceAtPosition apply their vector. Force and Acceleration act over the
/// next fixed step. Impulse and VelocityChange apply at its start. Force and Impulse depend on the body's
/// mass. Acceleration and VelocityChange specify the change in motion directly. They use the mass set
/// at the call or, if RigidBodyData.Mass is zero, the mass of the collider at the next physics step.
/// AddTorque takes Force and Impulse only.
/// </summary>
public enum ForceMode : byte
{
    Force,
    Impulse,
    VelocityChange,
    Acceleration,
}
