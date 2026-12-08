using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On TriggerVolume, a trigger box: counts OnTriggerEnter and OnTriggerExit. To make both happen at known frames it
/// spawns its own probe on frame 10 (entity_spawn: a dynamic sphere without gravity or sleep, 50 m above the volume),
/// teleports the probe into the volume on frame 20 and back out on frame 40, then checks on frame 60 that exactly one
/// enter and one exit, both naming the probe, were heard, and destroys the probe.
/// </summary>
public sealed class TriggerLogger : FeatureScript
{
    private const int SpawnFrame = 10;
    private const int EnterFrame = 20;
    private const int ExitFrame = 40;
    private const int ReportFrame = 60;
    private const float ParkHeight = 50.0f;

    [SerializeField]
    [HideInInspector]
    private Entity _probe;

    [SerializeField]
    [HideInInspector]
    private int _enters;

    [SerializeField]
    [HideInInspector]
    private int _exits;

    [SerializeField]
    [HideInInspector]
    private Entity _lastEntered;

    [SerializeField]
    [HideInInspector]
    private Entity _lastExited;

    protected override void Tick(int frame, float deltaTime)
    {
        Vector3 centre = Entity.Transform.World.Position;
        Vector3 parked = centre + new Vector3(0.0f, ParkHeight, 0.0f);
        if (frame == SpawnFrame)
        {
            _probe = SpawnProbe(parked);
        }
        if (frame == EnterFrame && _probe.IsAlive)
        {
            _probe.Rigidbody.Teleport(Pose(centre));
        }
        if (frame == ExitFrame && _probe.IsAlive)
        {
            _probe.Rigidbody.Teleport(Pose(parked));
        }
        if (frame != ReportFrame)
        {
            return;
        }
        Entity probe = _probe;
        FeatureCheck.Run("TriggerLogger.enter", () => FeatureCheck.All(
            FeatureCheck.That(probe.IsAlive, "the probe was not spawned"),
            FeatureCheck.Equal("enters", _enters, 1),
            FeatureCheck.Equal("entered entity", _lastEntered, probe)));
        FeatureCheck.Run("TriggerLogger.exit", () => FeatureCheck.All(
            FeatureCheck.Equal("exits", _exits, 1),
            FeatureCheck.Equal("exited entity", _lastExited, probe)));
        probe.Destroy();
    }

    protected override void OnTriggerEnter(Entity other)
    {
        ++_enters;
        _lastEntered = other;
    }

    protected override void OnTriggerExit(Entity other)
    {
        ++_exits;
        _lastExited = other;
    }

    /// <summary>
    /// One scene entity holding a dynamic sphere that neither falls nor sleeps, at 'position'.
    /// </summary>
    private static Entity SpawnProbe(Vector3 position)
    {
        Span<Entity> spawned = stackalloc Entity[1];
        LocalTransform pose = LocalTransform.Identity;
        pose.Position = position;
        RigidBodyData body = RigidBodyData.Default;
        body.MotionType = MotionType.Dynamic;
        body.GravityFactor = 0.0f;
        body.Flags = RigidBodyFlags.None;
        SphereColliderData sphere = SphereColliderData.Default;
        sphere.Radius = 0.25f;
        Entity.Spawn<LocalTransform, RigidBodyData, SphereColliderData>(
            spawned, new ReadOnlySpan<LocalTransform>(in pose), new ReadOnlySpan<RigidBodyData>(in body),
            new ReadOnlySpan<SphereColliderData>(in sphere), SpawnOptions.SceneEntities);
        Entity probe = spawned[0];
        probe.Name = "TriggerProbe";
        return probe;
    }

    private static TransformData Pose(Vector3 position)
    {
        return new TransformData
        {
            Position = position,
            Rotation = Quaternion.Identity,
            Scale = Vector3.One,
        };
    }
}
