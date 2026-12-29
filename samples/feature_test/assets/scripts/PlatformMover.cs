using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On KinematicPlatform, a kinematic body that does not follow its transform: moves it to and fro along X with
/// Rigidbody.MoveKinematic every update except frames 120..122. Frame 1 checks the body; frame 60 checks the platform
/// left its start and follows its targets; frame 120 teleports it back to its start, checked on frame 122. Frame 2
/// provokes the refusal of MoveKinematic on the dynamic BouncySphere.
/// </summary>
public sealed class PlatformMover : FeatureScript
{
    private const int MoveReportFrame = 60;
    private const int TeleportFrame = 120;
    private const int TeleportReportFrame = 122;
    private const string DynamicName = "BouncySphere";

    public float Amplitude = 2.0f;
    public float PeriodSeconds = 4.0f;

    [SerializeField]
    [HideInInspector]
    private Vector3 _start;

    [SerializeField]
    [HideInInspector]
    private Quaternion _startRotation = Quaternion.Identity;

    [SerializeField]
    [HideInInspector]
    private Vector3 _startScale = Vector3.One;

    [SerializeField]
    [HideInInspector]
    private Vector3 _lastTarget;

    [SerializeField]
    [HideInInspector]
    private double _seconds;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity self = Entity;
        Rigidbody body = self.Rigidbody;
        if (frame == 1)
        {
            TransformData start = self.Transform.World;
            _start = start.Position;
            _startRotation = start.Rotation;
            _startScale = start.Scale;
            _lastTarget = _start;
            FeatureCheck.Run("PlatformMover.kinematic", () => FeatureCheck.Equal(
                "motion type", body.Data.MotionType, MotionType.Kinematic));
        }
        if (frame == 2)
        {
            Entity sphere = Entity.Find(DynamicName);
            FeatureCheck.Run("PlatformMover.dynamic_refuses_move", () => FeatureCheck.All(
                FeatureCheck.Alive(sphere, DynamicName),
                FeatureCheck.Throws<ArgumentException>(
                    "MoveKinematic on a dynamic body", () => sphere.Rigidbody.MoveKinematic(Pose(Vector3.Zero)))));
        }
        if (frame == MoveReportFrame)
        {
            Vector3 position = self.Transform.World.Position;
            FeatureCheck.Run("PlatformMover.moves", () => FeatureCheck.All(
                FeatureCheck.AtLeast("distance from the start", Vector3.Distance(position, _start), 0.1f),
                FeatureCheck.Near("position against the last target", position, _lastTarget, 0.25f)));
        }
        if (frame == TeleportFrame)
        {
            body.Teleport(Pose(_start));
        }
        if (frame == TeleportReportFrame)
        {
            Vector3 position = self.Transform.World.Position;
            FeatureCheck.Run("PlatformMover.teleport", () =>
                FeatureCheck.Near("position after the teleport", position, _start, 0.01f));
            _seconds = 0.0;
        }
        if (frame >= TeleportFrame && frame <= TeleportReportFrame)
        {
            return;
        }
        _seconds += deltaTime;
        float offset = Amplitude * (float)Math.Sin(2.0 * Math.PI * _seconds / PeriodSeconds);
        _lastTarget = _start + new Vector3(offset, 0.0f, 0.0f);
        body.MoveKinematic(Pose(_lastTarget));
    }

    private TransformData Pose(Vector3 position)
    {
        return new TransformData
        {
            Position = position,
            Rotation = _startRotation,
            Scale = _startScale,
        };
    }
}
