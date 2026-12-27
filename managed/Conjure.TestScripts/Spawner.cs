using Conjure;

namespace Conjure.TestScripts;

/// <summary>
/// Creates an entity with a LifecycleProbe from OnUpdate; the probe's OnCreate runs in the same frame.
/// </summary>
public sealed class Spawner : ScriptBehaviour
{
    public Entity Spawned;
    public int SpawnedAlive;

    protected override void OnUpdate(float deltaTime)
    {
        if (!Spawned.IsNull)
        {
            return;
        }
        Spawned = Entity.Create("spawned");
        Spawned.AddScript<LifecycleProbe>();
        SpawnedAlive = Spawned.IsAlive ? 1 : 0;
    }
}

/// <summary>Queues a script for creation in the last update of the startup check.</summary>
public sealed class StartupSpawner : ScriptBehaviour
{
    private int _updates;

    protected override void OnUpdate(float deltaTime)
    {
        if (++_updates == 60)
        {
            Entity child = Entity.Create("last frame");
            child.AddScript<StartupChild>();
        }
    }
}

/// <summary>Shows the interval between the last flush and the next frame's start pass.</summary>
public sealed class StartupChild : ScriptBehaviour
{
    protected override void OnCreate()
    {
        Log.Warn("StartupChild.OnCreate");
    }

    protected override void OnStart()
    {
        Log.Warn("StartupChild.OnStart");
    }
}
