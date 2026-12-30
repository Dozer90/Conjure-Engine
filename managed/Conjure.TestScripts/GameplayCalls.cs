using System;
using System.Numerics;
using Conjure;

namespace Conjure.TestScripts;

/// <summary>Read back both the object and the travelled distance of each sweep.</summary>
public sealed class SweepListProbe : ScriptBehaviour
{
    public long SphereEntity;
    public long BoxEntity;
    public long CapsuleEntity;
    public float SphereDistance;
    public float BoxDistance;
    public float CapsuleDistance;
    public float SidewaysDistance;

    protected override void OnUpdate(float deltaTime)
    {
        Span<RaycastHit> hits = stackalloc RaycastHit[1];
        Vector3 start = new Vector3(0.0f, 5.0f, 0.0f);
        Vector3 down = -Vector3.UnitY;
        if (Physics.SphereCastAll(start, 0.25f, down, 8.0f, hits) == 1)
        {
            SphereEntity = (long)hits[0].Entity.Id;
            SphereDistance = hits[0].Distance;
        }

        if (Physics.BoxCastAll(start, new Vector3(0.5f), Quaternion.Identity, down, 8.0f, hits) == 1)
        {
            BoxEntity = (long)hits[0].Entity.Id;
            BoxDistance = hits[0].Distance;
        }

        if (Physics.CapsuleCastAll(start, 0.25f, 0.75f, Quaternion.Identity, down, 8.0f, hits) == 1)
        {
            CapsuleEntity = (long)hits[0].Entity.Id;
            CapsuleDistance = hits[0].Distance;
        }

        Quaternion sideways = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI * 0.5f);
        if (Physics.CapsuleCastAll(start, 0.25f, 0.75f, sideways, down, 8.0f, hits) == 1)
        {
            SidewaysDistance = hits[0].Distance;
        }
    }
}

/// <summary>Ignore one deck and report where the player ends up.</summary>
public sealed class IgnoreDeckProbe : ScriptBehaviour
{
    public float Height;

    protected override void OnStart()
    {
        Physics.IgnoreCollision(Entity, Conjure.Entity.Find("deck"));
    }

    protected override void OnUpdate(float deltaTime)
    {
        Height = Entity.Transform.World.Position.Y;
    }
}

/// <summary>Read the volume while a timed fade is playing.</summary>
public sealed class TimedSoundProbe : ScriptBehaviour
{
    public float ReadBack;

    protected override void OnStart()
    {
        AudioSource speaker = new AudioSource(Entity);
        speaker.Play();
        speaker.FadeTo(0.375f, 0.5f);
    }

    protected override void OnUpdate(float deltaTime)
    {
        ReadBack = new AudioSource(Entity).Volume;
    }
}

/// <summary>Check the result after a physics step has consumed the request.</summary>
public sealed class SleepProbe : ScriptBehaviour
{
    public int Asleep;

    protected override void OnStart()
    {
        new Rigidbody(Entity).Sleep();
    }

    protected override void OnUpdate(float deltaTime)
    {
        Asleep = new Rigidbody(Entity).IsSleeping ? 1 : 0;
    }
}

/// <summary>Ask for a level and share the answer with a script that will appear there.</summary>
public sealed class LevelRequestProbe : ScriptBehaviour
{
    internal static SceneLoad? Answer;
    private SceneLoad? _first;
    public int Keep;
    public int Repeat;
    public string EarlierReason = "";
    public int Refusals;
    public int Waiting;
    public int Ready;
    public string Reason = "";

    protected override void OnStart()
    {
        if (Keep != 0)
        {
            Scene.Keep(Entity);
        }
        Scene.Load("assets://scenes/unknown.scene.json", out var missing);
        Scene.Load(default(AssetRef<SceneAsset>), out var empty);
        Scene.Load("00000000-0000-0000-0000-000000000000", out var unnamed);
        if (missing.IsDone
            && missing.Error == "Could not find 'assets://scenes/unknown.scene.json'. Check the path and try again."
            && empty.IsDone && empty.Error == "No level selected. Choose a scene and try again."
            && unnamed.IsDone && unnamed.Error == "Could not find the level. Choose a scene file and try again.")
        {
            Refusals = 1;
        }
        if (Repeat != 0)
        {
            Scene.Load("assets://scenes/a.scene.json", out _first);
        }
        Scene.Load("assets://scenes/a.scene.json", out var load);
        Answer = load;
        Waiting = !load.IsDone && load.Error == null ? 1 : 0;
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (_first is { IsDone: true, Error: string earlier })
        {
            EarlierReason = earlier;
        }
        if (Answer is { IsDone: true } done)
        {
            Reason = done.Error ?? "";
            Ready = done.Error == null ? 1 : 0;
        }
    }
}

/// <summary>Observe a load on both sides of the first script start boundary.</summary>
public sealed class LevelResultProbe : ScriptBehaviour
{
    public int WaitingAtStart;
    public int ReadyAtFirstTick;
    public string Reason = "";
    private bool _read;

    protected override void OnStart()
    {
        WaitingAtStart = LevelRequestProbe.Answer is { IsDone: false } ? 1 : 0;
    }

    protected override void OnFixedUpdate(float deltaTime) => Read();
    protected override void OnUpdate(float deltaTime) => Read();

    private void Read()
    {
        if (_read)
        {
            return;
        }
        _read = true;
        if (LevelRequestProbe.Answer is { IsDone: true } done)
        {
            ReadyAtFirstTick = done.Error == null ? 1 : 0;
            Reason = done.Error ?? "";
        }
    }
}

/// <summary>Keep this root through the host's next real replacement.</summary>
public sealed class KeepRootProbe : ScriptBehaviour
{
    public int Updates;

    protected override void OnStart()
    {
        Scene.Keep(Entity);
    }

    protected override void OnUpdate(float deltaTime)
    {
        ++Updates;
    }
}

/// <summary>Keep a root at creation and expose how many updates this instance has seen.</summary>
public sealed class KeepOnCreateProbe : ScriptBehaviour
{
    public int Creates;
    public int Updates;
    private int _updates;

    protected override void OnCreate()
    {
        ++Creates;
        Scene.Keep(Entity);
    }

    protected override void OnUpdate(float deltaTime)
    {
        Updates = ++_updates;
    }
}

/// <summary>Change a source volume and freeze only the named group.</summary>
public sealed class SoundCallsProbe : ScriptBehaviour
{
    public float ReadBack;

    protected override void OnStart()
    {
        Audio.SetGroupPaused("probe", true);
        AudioSource speaker = new AudioSource(Entity);
        speaker.FadeTo(0.375f, 0.0f);
        ReadBack = speaker.Volume;
    }
}
