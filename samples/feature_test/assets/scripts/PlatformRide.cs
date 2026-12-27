using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On Player in the Moving Platforms scene (commands/moving_platforms.json builds it). Drives the platforms, and
/// walks the player with WASD, jumps with Space, and knocks the parcel off its head with E. Shuttle and Plain Shuttle
/// move alike; only the first carries the Moving Platform component, which shows what it does for the crates.
/// </summary>
public sealed class PlatformRide : ScriptBehaviour
{
    private const float SettleSeconds = 1.5f;

    public float ShuttleSpeed = 2.0f;
    public float LiftSpeed = 1.2f;
    public float TurnSpeed = 0.8f;
    public float WalkSpeed = 3.0f;
    public float JumpSpeed = 5.0f;

    private Entity _shuttle;
    private Entity _plainShuttle;
    private Entity _lift;
    private Entity _turntable;
    private Entity _parcel;
    private bool _jump;
    private float _seconds;

    protected override void OnStart()
    {
        _shuttle = Entity.Find("Shuttle");
        _plainShuttle = Entity.Find("Plain Shuttle");
        _lift = Entity.Find("Lift");
        _turntable = Entity.Find("Turntable");
        _parcel = Entity.Find("Parcel");
    }

    protected override void OnUpdate(float deltaTime)
    {
        _jump |= Input.IsKeyPressed(Key.Space);
        if (Input.IsKeyPressed(Key.E) && _parcel.IsAlive)
        {
            _parcel.Rigidbody.AddForce(new Vector3(3.0f, 2.0f, -2.0f), ForceMode.VelocityChange);
        }
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        _seconds += fixedDeltaTime;
        if (_seconds >= SettleSeconds)
        {
            DrivePlatforms(_seconds - SettleSeconds);
        }
        Walk();
    }

    /// <summary>
    /// Every platform starts, stops, and turns round at once, the hardest case for what stands on it.
    /// </summary>
    private void DrivePlatforms(float time)
    {
        Vector3 across = Vector3.UnitX * (MathF.Cos(time * MathF.PI / 2.0f) >= 0.0f ? ShuttleSpeed : -ShuttleSpeed);
        if (_shuttle.IsAlive)
        {
            Rigidbody shuttle = _shuttle.Rigidbody;
            shuttle.LinearVelocity = across;
        }
        if (_plainShuttle.IsAlive)
        {
            Rigidbody plain = _plainShuttle.Rigidbody;
            plain.LinearVelocity = across;
        }
        if (_lift.IsAlive)
        {
            Rigidbody lift = _lift.Rigidbody;
            lift.LinearVelocity = Vector3.UnitY * (time % 4.0f < 2.0f ? LiftSpeed : -LiftSpeed);
        }
        if (_turntable.IsAlive)
        {
            Rigidbody turntable = _turntable.Rigidbody;
            turntable.AngularVelocity = Vector3.UnitY * TurnSpeed;
        }
    }

    private void Walk()
    {
        CharacterController controller = Entity.CharacterController;
        Vector3 direction = new Vector3(
            (Input.IsKeyDown(Key.D) ? 1 : 0) - (Input.IsKeyDown(Key.A) ? 1 : 0),
            0.0f,
            (Input.IsKeyDown(Key.S) ? 1 : 0) - (Input.IsKeyDown(Key.W) ? 1 : 0));
        if (direction != Vector3.Zero)
        {
            direction = Vector3.Normalize(direction);
        }
        // The controller adds gravity, and the ground's own speed. Only a jump sets the vertical speed.
        float vertical = _jump && controller.IsGrounded ? JumpSpeed : controller.Velocity.Y;
        _jump = false;
        controller.Move(direction * WalkSpeed + Vector3.UnitY * vertical);
    }
}
