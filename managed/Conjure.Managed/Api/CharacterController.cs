using System;
using System.Numerics;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The character controller facade of an entity: the desired velocity and the step's ground report through
/// physics_character_*, which need a CharacterControllerData on the entity
/// (ConjureNativeException(ComponentMissing) otherwise; Data goes through Entity.GetComponent / SetComponent and throws
/// InvalidOperationException instead). IsGrounded never throws. On an entity Entity.Create or Prefab.Instantiate
/// reserved in the current ComponentQuery scope Move and the Data setter never throw: they are kept and made in call
/// order once the scope closed and the entity exists (a failure then is logged at ERROR); Velocity and the Data getter
/// throw EntityNotAliveException until then.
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
