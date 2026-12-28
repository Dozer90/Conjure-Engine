using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On BouncySphere, a dynamic sphere: drives the rigid-body entries. Frame 1 checks the body and the world gravity
/// and writes a new gravity, which takes effect at the next fixed step (Physics.Gravity): frame 2 reads it back and
/// writes the original again, and frame 3 checks both reads. Frame 2 also writes both velocities and reads them back;
/// frame 3 applies an upward impulse, checked on frame 5; frame 10 an impulse off the centre and frame 20 a torque
/// impulse, each checked two frames later as a change of the angular velocity; frame 30 wakes the body, checked awake
/// on frame 31. Frame 2 also provokes the refusal of a force on the static Ground.
/// </summary>
public sealed class ForceApplier : FeatureScript
{
    private const string GroundName = "Ground";
    private const float ImpulseSpeed = 6.0f;
    private static readonly Vector3 WrittenGravity = new Vector3(0.0f, -5.0f, 0.0f);

    [SerializeField]
    [HideInInspector]
    private Vector3 _before;

    [SerializeField]
    [HideInInspector]
    private Vector3 _gravityBefore;

    [SerializeField]
    [HideInInspector]
    private Vector3 _gravityWritten;

    protected override void Tick(int frame, float deltaTime)
    {
        Rigidbody body = Entity.Rigidbody;
        switch (frame)
        {
            case 1:
                ReportSetup(body);
                _gravityBefore = Physics.Gravity;
                Physics.Gravity = WrittenGravity;
                break;
            case 2:
                _gravityWritten = Physics.Gravity;
                Physics.Gravity = _gravityBefore;
                // A body exists once a fixed step ran; until then a refused request is dropped, not refused.
                Entity ground = Entity.Find(GroundName);
                FeatureCheck.Run("ForceApplier.static_refuses_force", () => FeatureCheck.All(
                    FeatureCheck.Alive(ground, GroundName),
                    FeatureCheck.Throws<ArgumentException>(
                        "AddForce on the static Ground", () => ground.Rigidbody.AddForce(Vector3.UnitY))));
                FeatureCheck.Run("ForceApplier.velocity_round_trip", () =>
                {
                    Vector3 linear = new Vector3(1.5f, 0.0f, 0.0f);
                    Vector3 angular = new Vector3(0.0f, 2.0f, 0.0f);
                    body.LinearVelocity = linear;
                    body.AngularVelocity = angular;
                    return FeatureCheck.All(
                        FeatureCheck.Near("linear velocity", body.LinearVelocity, linear, 1e-5f),
                        FeatureCheck.Near("angular velocity", body.AngularVelocity, angular, 1e-5f));
                });
                break;
            case 3:
                ReportGravityRoundTrip(_gravityBefore, _gravityWritten);
                _before = body.LinearVelocity;
                body.AddForce(new Vector3(0.0f, ImpulseSpeed * Mass(body), 0.0f), ForceMode.Impulse);
                break;
            case 5:
                Vector3 after = body.LinearVelocity;
                FeatureCheck.Run("ForceApplier.impulse", () => FeatureCheck.AtLeast(
                    "vertical velocity gained", after.Y - _before.Y, 1.0f));
                break;
            case 10:
                _before = body.AngularVelocity;
                Vector3 centre = Entity.Transform.World.Position;
                body.AddForceAtPosition(
                    new Vector3(2.0f * Mass(body), 0.0f, 0.0f), centre + new Vector3(0.0f, 0.3f, 0.0f),
                    ForceMode.Impulse);
                break;
            case 12:
                Vector3 spunOffCentre = body.AngularVelocity;
                FeatureCheck.Run("ForceApplier.force_at_position", () => FeatureCheck.AtLeast(
                    "angular velocity change", Vector3.Distance(spunOffCentre, _before), 0.1f));
                break;
            case 20:
                _before = body.AngularVelocity;
                body.AddTorque(new Vector3(0.0f, Mass(body), 0.0f), ForceMode.Impulse);
                break;
            case 22:
                Vector3 twisted = body.AngularVelocity;
                FeatureCheck.Run("ForceApplier.torque", () => FeatureCheck.AtLeast(
                    "angular velocity change", Vector3.Distance(twisted, _before), 0.1f));
                break;
            case 28:
                body.Sleep();
                break;
            case 30:
                body.LinearVelocity = new Vector3(0.0f, 1.0f, 0.0f);
                body.WakeUp();
                break;
            case 31:
                bool sleeping = body.IsSleeping;
                FeatureCheck.Run("ForceApplier.awake_after_wake", () =>
                    FeatureCheck.Equal("IsSleeping one frame after WakeUp and a push", sleeping, false));
                break;
        }
    }

    private void ReportSetup(Rigidbody body)
    {
        FeatureCheck.Run("ForceApplier.body", () =>
        {
            RigidBodyData data = body.Data;
            return FeatureCheck.All(
                FeatureCheck.That(body.Exists, "BouncySphere has no rigid body"),
                FeatureCheck.Equal("motion type", data.MotionType, MotionType.Dynamic),
                FeatureCheck.AtLeast("mass", data.Mass, 0.0f));
        });
        FeatureCheck.Run("ForceApplier.gravity", () =>
        {
            Vector3 gravity = Physics.Gravity;
            return FeatureCheck.All(
                FeatureCheck.That(gravity.Y < 0.0f, "gravity " + FeatureCheck.Text(gravity) + " does not point down"),
                FeatureCheck.Near("horizontal gravity", new Vector3(gravity.X, 0.0f, gravity.Z), Vector3.Zero, 1e-6f));
        });
    }

    /// <summary>
    /// Reports the gravity written on frame 1 as read back on frame 2 and the original as read back now.
    /// </summary>
    private static void ReportGravityRoundTrip(Vector3 original, Vector3 readBack)
    {
        FeatureCheck.Run("ForceApplier.gravity_round_trip", () => FeatureCheck.All(
            FeatureCheck.Near("gravity read back after a fixed step", readBack, WrittenGravity, 1e-6f),
            FeatureCheck.Near("gravity restored after a fixed step", Physics.Gravity, original, 1e-6f)));
    }

    /// <summary>
    /// The body's mass in kilograms, 1 when the component leaves it to the shape (0).
    /// </summary>
    private static float Mass(Rigidbody body)
    {
        float mass = body.Data.Mass;
        return mass > 0.0f ? mass : 1.0f;
    }
}
