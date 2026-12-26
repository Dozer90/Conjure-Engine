using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// The staged Moving Platforms scene. The courier walks automatically until the first movement key.
/// Use WASD to steer, and Space to knock the parcel off. Stop and Play to reset the demonstration.
/// </summary>
public sealed class PlatformRide : ScriptBehaviour
{
    private Entity _shuttle;
    private Entity _lift;
    private Entity _turntable;
    private Entity _parcel;
    private bool _steering;
    private float _seconds;

    protected override void OnStart()
    {
        _shuttle = Entity.Find("Shuttle");
        _lift = Entity.Find("Lift");
        _turntable = Entity.Find("Turntable");
        _parcel = Entity.Find("Parcel");
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Input.IsKeyPressed(Key.Space) && _parcel.IsAlive)
        {
            _parcel.Rigidbody.AddForce(new Vector3(3.0f, 2.0f, -2.0f), ForceMode.Impulse);
        }
    }

    protected override void OnFixedUpdate(float fixedDeltaTime)
    {
        // Let the stack settle before the first sharp start. Only the supports are driven.
        _seconds += fixedDeltaTime;
        if (_seconds < 1.5f)
        {
            return;
        }

        float time = _seconds - 1.5f;
        if (_shuttle.IsAlive)
        {
            Rigidbody shuttle = _shuttle.Rigidbody;
            shuttle.LinearVelocity = Vector3.UnitX * (MathF.Cos(time * MathF.PI / 2.0f) >= 0.0f ? 2.0f : -2.0f);
        }
        if (_lift.IsAlive)
        {
            Rigidbody lift = _lift.Rigidbody;
            lift.LinearVelocity = Vector3.UnitY * (time % 4.0f < 2.0f ? 1.2f : -1.2f);
        }
        if (_turntable.IsAlive)
        {
            Rigidbody turntable = _turntable.Rigidbody;
            turntable.AngularVelocity = Vector3.UnitY * 0.8f;
        }

        Vector3 direction = new Vector3(
            (Input.IsKeyDown(Key.D) ? 1 : 0) - (Input.IsKeyDown(Key.A) ? 1 : 0),
            0.0f,
            (Input.IsKeyDown(Key.S) ? 1 : 0) - (Input.IsKeyDown(Key.W) ? 1 : 0));
        if (direction != Vector3.Zero)
        {
            direction = Vector3.Normalize(direction);
            _steering = true;
        }
        if (!_steering)
        {
            direction = MathF.Cos(time * MathF.PI / 4.0f) >= 0.0f ? Vector3.UnitX : -Vector3.UnitX;
        }
        Entity.CharacterController.Move(direction * 2.0f);
    }
}
