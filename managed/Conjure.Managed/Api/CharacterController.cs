using System;
using System.Numerics;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Controls an entity's movement and reports the ground under its feet. Without CharacterControllerData,
/// IsGrounded and TryJump return false, Move and Velocity throw ConjureNativeException(ComponentMissing),
/// and Data throws InvalidOperationException through Entity.GetComponent or Entity.SetComponent.
/// On an entity reserved by Entity.Create or Prefab.Instantiate in a ComponentQuery, Move and the Data
/// setter wait until the scope closes and the entity exists. They run in call order and log a failure
/// at ERROR. Velocity and the Data getter throw EntityNotAliveException until then.
/// </summary>
public readonly struct CharacterController
{
    public readonly Entity Entity;

    public CharacterController(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>
    /// True when the entity carries a character controller; false in a world without the physics components (a
    /// build without physics), where Entity.HasComponent&lt;CharacterControllerData&gt; throws.
    /// </summary>
    public bool Exists =>
        ComponentType<CharacterControllerData>.Id != 0 && Entity.HasComponent<CharacterControllerData>();

    /// <summary>
    /// The character controller's own switch. Returns false if absent. Writes during a query take effect when
    /// its outermost scope closes. Setting it throws EntityNotAliveException for a dead entity or
    /// InvalidOperationException if the component is missing.
    /// </summary>
    public bool Enabled
    {
        get => Entity.IsComponentEnabled<CharacterControllerData>();
        set => Entity.SetComponentEnabled<CharacterControllerData>(value);
    }

    /// <summary>
    /// Sets the character's own velocity for the next fixed step. With RideMovingGround on, the ground
    /// adds its sideways speed, so Vector3.Zero lets a platform carry the character. WhenLeavingAPlatform
    /// chooses how much speed a jump keeps. KeepSidewaysSpeed is the default. KeepAllSpeed includes a
    /// lift's rise and fall, KeepAllButDownwardSpeed leaves out the fall, and DropSpeed keeps none.
    /// Turning RideMovingGround off stops the carry regardless of that choice.
    /// </summary>
    public unsafe void Move(Vector3 velocity)
    {
        if (Defer((this, velocity), static state => state.Item1.Move(state.Item2)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsCharacterMove, NativeFunction.PhysicsCharacterMove);
        NativeCheck.ThrowIfFailed(api->PhysicsCharacterMove(Entity.Id, &velocity), NativeFunction.PhysicsCharacterMove);
    }

    /// <summary>
    /// Requests a jump at speed metres per second straight up. Returns true if the last fixed step
    /// left you on walkable ground and this is the first request for the next step. Returns false
    /// in the air or without a live controller. A zero, negative, or non-finite speed throws
    /// ArgumentOutOfRangeException. Call from OnUpdate or OnFixedUpdate. Move still steers sideways
    /// in either order. WhenLeavingAPlatform chooses how much of the platform's current speed to add
    /// if RideMovingGround is on. Losing support, dropping through, switching off, or teleporting can
    /// cancel a request before take-off. A ceiling can still stop you.
    /// </summary>
    public unsafe bool TryJump(float speed)
    {
        if (!float.IsFinite(speed) || speed <= 0f)
        {
            throw new ArgumentOutOfRangeException(nameof(speed));
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsCharacterTryJump, NativeFunction.PhysicsCharacterTryJump);
        return api->PhysicsCharacterTryJump(Entity.Id, speed) > 0;
    }

    /// <summary>
    /// True when the last step left the character on walkable ground; false otherwise, for a dead entity
    /// and for an entity without a controller.
    /// </summary>
    public unsafe bool IsGrounded
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsCharacterIsGrounded, NativeFunction.PhysicsCharacterIsGrounded);
            return api->PhysicsCharacterIsGrounded(Entity.Id) > 0;
        }
    }

    /// <summary>
    /// The velocity the last step achieved, excluding any sideways speed the ground added or the character
    /// kept on leaving it. With RideMovingGround on, standing still on a platform moving horizontally reads
    /// Vector3.Zero. With the default settings, a character standing on a rising lift or one sinking slower
    /// than 0.1 m/s reads the lift's vertical velocity. If it sinks faster, the vertical part stays unchanged
    /// (zero at rest) and CharacterFlags.StickToFloor follows the lift down one step behind.
    /// </summary>
    public unsafe Vector3 Velocity
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsCharacterVelocity, NativeFunction.PhysicsCharacterVelocity);
            Vector3 value = Vector3.Zero;
            NativeCheck.ThrowIfFailed(api->PhysicsCharacterVelocity(Entity.Id, &value), NativeFunction.PhysicsCharacterVelocity);
            return value;
        }
    }

    /// <summary>
    /// The character_controller component itself; the setter writes it back through component_set. Both throw
    /// EntityNotAliveException for a dead entity and InvalidOperationException when the entity has no character
    /// controller (Entity.GetComponent / SetComponent).
    /// </summary>
    public CharacterControllerData Data
    {
        get => Entity.GetComponent<CharacterControllerData>();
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
    /// Keeps a write for the end of the ComponentQuery scope that reserved the entity (ReservedWrites); false when
    /// the entity is not reserved and the caller writes now.
    /// </summary>
    private bool Defer<TState>(TState state, Action<TState> write) => ReservedWrites.TryDefer(Entity, state, write);
}
