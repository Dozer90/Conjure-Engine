using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Conjure;
using Conjure.Components;
using Conjure.Dod;

namespace Conjure.TestScripts;

// Probes of Entity.Spawn (wave 3 GAP-CSHARP 2.3), driven by tests/bindings/test_spawn_managed.cpp inside a
// headless application. Entity ids are reported as comma-separated packed ids, so the native test compares the
// spawned entities with the reference ones component by component; exceptions are reported by type name.

/// <summary>
/// A user component the spawn probes give one value per entity.
/// </summary>
[EcsComponent]
[StructLayout(LayoutKind.Sequential)]
public struct SpawnVelocity
{
    public float X;
    public float Y;
    public float Z;
}

/// <summary>
/// A user component the spawn probes give one value for every entity.
/// </summary>
[EcsComponent]
[StructLayout(LayoutKind.Sequential)]
public struct SpawnHealth
{
    public int Value;
    public int Maximum;
}

/// <summary>
/// A struct no attribute registers: Spawn cannot resolve it.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct SpawnUnregistered
{
    public int Value;
}

/// <summary>
/// The values and the id lists the spawn probes share.
/// </summary>
internal static class SpawnSamples
{
    public const int Count = 4;

    public static LocalTransform[] Transforms()
    {
        LocalTransform[] transforms = new LocalTransform[Count];
        for (int index = 0; index < Count; ++index)
        {
            transforms[index] = LocalTransform.Identity;
            transforms[index].Position = new Vector3(index + 1.0f, 2.0f, 3.0f);
        }
        return transforms;
    }

    public static SpawnVelocity[] Velocities()
    {
        SpawnVelocity[] velocities = new SpawnVelocity[Count];
        for (int index = 0; index < Count; ++index)
        {
            velocities[index] = new SpawnVelocity { X = 10.0f * (index + 1), Y = 0.5f, Z = -1.0f };
        }
        return velocities;
    }

    public static readonly SpawnHealth Wounded = new SpawnHealth { Value = 7, Maximum = 100 };

    /// <summary>
    /// The packed ids, comma separated.
    /// </summary>
    public static string Ids(ReadOnlySpan<Entity> entities)
    {
        string text = "";
        foreach (Entity entity in entities)
        {
            text += (text.Length == 0 ? "" : ",") + entity.Id;
        }
        return text;
    }
}

/// <summary>
/// Spawns four entities and makes four more by the reference sequence, once as bare entities and once as scene
/// entities under the probe's own entity, outside any query scope (Mode 0) or inside a ComponentQuery scope
/// (Mode 1), and reports both id lists of each kind; the native test compares them pair by pair. Inside a scope it
/// also reports whether the spawned ids were alive before the scope closed, and moves the first entity of each list
/// through Transform.Position while the scope is open: the facade keeps that write for the scope end only for an
/// entity the spawn noted as reserved (it throws for a dead one otherwise), and BareMoved / SceneMoved report
/// whether the spawned ones were moved once the scope closed.
/// </summary>
public sealed class SpawnEquivalenceProbe : ScriptBehaviour
{
    public int Mode;
    public string Errors = "";
    public int Ran;
    public int BareCount = -1;
    public int SceneCount = -1;
    public string BareSpawned = "";
    public string BareReference = "";
    public string SceneSpawned = "";
    public string SceneReference = "";
    public string SceneParent = "";
    public int AliveInScope = -1;
    public int AliveAfterScope = -1;
    public int BareMoved = -1;
    public int SceneMoved = -1;

    private static readonly Vector3 _moved = new Vector3(42.0f, 0.0f, 0.0f);

    private Entity[] _bare = Array.Empty<Entity>();
    private Entity[] _bareReference = Array.Empty<Entity>();
    private Entity[] _scene = Array.Empty<Entity>();
    private Entity[] _sceneReference = Array.Empty<Entity>();

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            if (Mode == 1)
            {
                RunInScope();
            }
            else
            {
                Run();
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void RunInScope()
    {
        using (ComponentQuery query = ComponentQuery.Begin<LocalTransform>())
        {
            Run();
            AliveInScope = _bare[0].IsAlive ? 1 : 0;
            // The same write on the spawned and on the reference entity keeps the pairs equal.
            Move(_bare[0]);
            Move(_bareReference[0]);
            Move(_scene[0]);
            Move(_sceneReference[0]);
        }
        AliveAfterScope = _bare[0].IsAlive ? 1 : 0;
        BareMoved = _bare[0].Transform.Position == _moved ? 1 : 0;
        SceneMoved = _scene[0].Transform.Position == _moved ? 1 : 0;
    }

    private static void Move(Entity entity)
    {
        Transform transform = entity.Transform;
        transform.Position = _moved;
    }

    private void Run()
    {
        LocalTransform[] transforms = SpawnSamples.Transforms();
        SpawnVelocity[] velocities = SpawnSamples.Velocities();
        SpawnHealth health = SpawnSamples.Wounded;

        _bare = new Entity[SpawnSamples.Count];
        BareCount = Entity.Spawn<LocalTransform, SpawnHealth, SpawnVelocity>(
            _bare, transforms, new ReadOnlySpan<SpawnHealth>(in health), velocities);
        BareSpawned = SpawnSamples.Ids(_bare);
        _bareReference = new Entity[SpawnSamples.Count];
        for (int index = 0; index < SpawnSamples.Count; ++index)
        {
            _bareReference[index] = Entity.Create();
            _bareReference[index].AddComponent(in transforms[index]);
            _bareReference[index].AddComponent(in health);
            _bareReference[index].AddComponent(in velocities[index]);
        }
        BareReference = SpawnSamples.Ids(_bareReference);

        Entity parent = Entity;
        SceneParent = SpawnSamples.Ids(new ReadOnlySpan<Entity>(in parent));
        _scene = new Entity[SpawnSamples.Count];
        SceneCount = Entity.Spawn<SpawnVelocity, LocalTransform>(
            _scene, velocities, transforms, SpawnOptions.SceneEntities, parent);
        SceneSpawned = SpawnSamples.Ids(_scene);
        _sceneReference = new Entity[SpawnSamples.Count];
        Entity.CreateMany(SpawnSamples.Count, _sceneReference, parent);
        for (int index = 0; index < SpawnSamples.Count; ++index)
        {
            _sceneReference[index].SetComponent(in transforms[index]);
            _sceneReference[index].AddComponent(in velocities[index]);
        }
        SceneReference = SpawnSamples.Ids(_sceneReference);
    }
}

/// <summary>
/// Every argument refusal of Entity.Spawn, each by its exception type name. With OnlyEmpty set it makes nothing
/// but the empty-span calls, which must not reach native.
/// </summary>
public sealed class SpawnArgumentProbe : ScriptBehaviour
{
    public int OnlyEmpty;
    public string Errors = "";
    public int Ran;
    public int EmptyResult = -1;
    public int EmptyWithValuesResult = -1;
    public string TooMany = "";
    public string Exactly65536 = "";
    public string ShortSpan = "";
    public string EmptyComponentSpan = "";
    public string RepeatedType = "";
    public string ParentWithoutScene = "";
    public string DeadParent = "";
    public string Maintained = "";
    public string CompanionBesideTransform = "";
    public string Unregistered = "";
    public string UnknownOption = "";
    public int RefusedWroteIds = -1;

    protected override void OnUpdate(float deltaTime)
    {
        if (Ran > 0)
        {
            return;
        }
        Ran = 1;
        try
        {
            Empty();
            if (OnlyEmpty == 0)
            {
                Refusals();
            }
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void Empty()
    {
        SpawnHealth health = SpawnSamples.Wounded;
        EmptyResult = Entity.Spawn<SpawnHealth>(Span<Entity>.Empty, ReadOnlySpan<SpawnHealth>.Empty);
        EmptyWithValuesResult = Entity.Spawn<SpawnHealth, SpawnUnregistered>(
            Span<Entity>.Empty, new ReadOnlySpan<SpawnHealth>(in health), ReadOnlySpan<SpawnUnregistered>.Empty);
    }

    private void Refusals()
    {
        SpawnHealth health = SpawnSamples.Wounded;
        Entity[] three = new Entity[3];
        SpawnHealth[] two = new SpawnHealth[2];
        TooMany = Try(() => Entity.Spawn<SpawnHealth>(
            new Entity[Entity.MaxSpawnCount + 1], new ReadOnlySpan<SpawnHealth>(in health)));
        Exactly65536 = Try(() => Entity.Spawn<SpawnHealth>(
            new Entity[Entity.MaxSpawnCount], new ReadOnlySpan<SpawnHealth>(in health)));
        ShortSpan = Try(() => Entity.Spawn<SpawnHealth>(three, two));
        EmptyComponentSpan = Try(() => Entity.Spawn<SpawnHealth>(three, ReadOnlySpan<SpawnHealth>.Empty));
        RepeatedType = Try(() => Entity.Spawn<SpawnHealth, SpawnHealth>(
            three, new ReadOnlySpan<SpawnHealth>(in health), new ReadOnlySpan<SpawnHealth>(in health)));
        ParentWithoutScene = Try(() => Entity.Spawn<SpawnHealth>(
            three, new ReadOnlySpan<SpawnHealth>(in health), SpawnOptions.None, Entity));
        DeadParent = Try(() => Entity.Spawn<SpawnHealth>(
            three, new ReadOnlySpan<SpawnHealth>(in health), SpawnOptions.SceneEntities, ProbeSupport.Dead));
        Inactive inactive = default;
        Maintained = Try(() => Entity.Spawn<Inactive>(three, new ReadOnlySpan<Inactive>(in inactive)));
        WorldTransform world = default;
        LocalTransform transform = LocalTransform.Identity;
        CompanionBesideTransform = Try(() => Entity.Spawn<LocalTransform, WorldTransform>(
            three, new ReadOnlySpan<LocalTransform>(in transform), new ReadOnlySpan<WorldTransform>(in world)));
        SpawnUnregistered unregistered = default;
        Unregistered = Try(() => Entity.Spawn<SpawnUnregistered>(
            three, new ReadOnlySpan<SpawnUnregistered>(in unregistered)));
        UnknownOption = Try(() => Entity.Spawn<SpawnHealth>(
            three, new ReadOnlySpan<SpawnHealth>(in health), (SpawnOptions)4));
        // No refused call wrote an id.
        RefusedWroteIds = three[0].IsNull && three[2].IsNull ? 0 : 1;
    }

    private static string Try(Func<int> spawn)
    {
        try
        {
            return "returned " + spawn();
        }
        catch (Exception exception)
        {
            return exception.GetType().Name;
        }
    }
}

/// <summary>
/// The bullet pattern: 34 entities with three components per update (a strided LocalTransform, a broadcast
/// SpawnHealth and a strided SpawnVelocity), destroying the previous update's. After WarmFrames updates it adds
/// what the spawn calls allocated on the managed heap (GC.GetAllocatedBytesForCurrentThread around them) to
/// AllocatedBytes.
/// </summary>
public sealed class SpawnAllocationProbe : ScriptBehaviour
{
    public const int PerFrame = 34;
    public const int WarmFrames = 5;

    public string Errors = "";
    public int Frames;
    public int MeasuredFrames;
    public long AllocatedBytes;
    public int Spawned;

    private readonly Entity[] _bullets = new Entity[PerFrame];
    private readonly LocalTransform[] _transforms = new LocalTransform[PerFrame];
    private readonly SpawnVelocity[] _velocities = new SpawnVelocity[PerFrame];
    private SpawnHealth _health = SpawnSamples.Wounded;

    protected override void OnUpdate(float deltaTime)
    {
        try
        {
            Step();
        }
        catch (Exception exception)
        {
            Errors += exception.GetType().Name + ": " + exception.Message + "\n";
        }
    }

    private void Step()
    {
        foreach (Entity bullet in _bullets)
        {
            if (!bullet.IsNull)
            {
                bullet.Destroy();
            }
        }
        for (int index = 0; index < PerFrame; ++index)
        {
            _transforms[index] = LocalTransform.Identity;
            _transforms[index].Position = new Vector3(index, Frames, 0.0f);
            _velocities[index] = new SpawnVelocity { X = index, Y = 1.0f, Z = 0.0f };
        }
        long before = GC.GetAllocatedBytesForCurrentThread();
        int spawned = Entity.Spawn<LocalTransform, SpawnHealth, SpawnVelocity>(
            _bullets, _transforms, new ReadOnlySpan<SpawnHealth>(in _health), _velocities);
        long allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        Spawned += spawned;
        ++Frames;
        if (Frames > WarmFrames)
        {
            AllocatedBytes += allocated;
            ++MeasuredFrames;
        }
    }
}
