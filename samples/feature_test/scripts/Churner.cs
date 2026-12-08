using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On Churner: every update until frame 590 destroys the entities it made the update before and makes BatchSize anew
/// in each of three ways (entity_create, entity_create_many, entity_spawn with a LocalTransform), so 300 entities are
/// created and 300 destroyed per frame; on frame 590 it destroys the last batch and stops. Frame 120 checks the
/// batch it made the update before (alive, named, the spawned transform) and that destroying it leaves none alive.
/// The batches and the spawned position are serialised, so a hot reload keeps the handles: the next update destroys
/// the batch of that moment and frame 120 checks the real batch.
/// </summary>
public sealed class Churner : FeatureScript
{
    private const int BatchSize = 100;
    private const int ReportFrame = 120;
    private const int StopFrame = 590;
    private const string ChurnName = "Churn";

    [SerializeField]
    [HideInInspector]
    private Entity[] _created = Array.Empty<Entity>();

    [SerializeField]
    [HideInInspector]
    private Entity[] _createdMany = Array.Empty<Entity>();

    [SerializeField]
    [HideInInspector]
    private Entity[] _spawned = Array.Empty<Entity>();

    [SerializeField]
    [HideInInspector]
    private Vector3 _spawnedPosition;

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame > StopFrame)
        {
            return;
        }
        if (frame != ReportFrame)
        {
            DestroyBatch();
        }
        else
        {
            Entity[] created = (Entity[])_created.Clone();
            Entity[] createdMany = (Entity[])_createdMany.Clone();
            Entity[] spawned = (Entity[])_spawned.Clone();
            ReportBatch(created, spawned);
            FeatureCheck.Run("Churner.created", () => FeatureCheck.All(
                FeatureCheck.Equal("created", created.Length, BatchSize),
                FeatureCheck.Equal("created in one call", createdMany.Length, BatchSize),
                FeatureCheck.Equal("spawned", spawned.Length, BatchSize),
                FirstAlive("created", created, true),
                FirstAlive("created in one call", createdMany, true),
                FirstAlive("spawned", spawned, true)));
            DestroyBatch();
            FeatureCheck.Run("Churner.destroyed", () => FeatureCheck.All(
                FirstAlive("created", created, false),
                FirstAlive("created in one call", createdMany, false),
                FirstAlive("spawned", spawned, false)));
        }
        if (frame == StopFrame)
        {
            return;
        }
        MakeBatch(frame);
    }

    private void MakeBatch(int frame)
    {
        if (_created.Length != BatchSize)
        {
            _created = new Entity[BatchSize];
            _createdMany = new Entity[BatchSize];
            _spawned = new Entity[BatchSize];
        }
        for (int index = 0; index < BatchSize; ++index)
        {
            _created[index] = Entity.Create(ChurnName);
        }
        Entity.CreateMany(BatchSize, _createdMany);
        _spawnedPosition = new Vector3(0.0f, -100.0f, frame);
        LocalTransform pose = LocalTransform.Identity;
        pose.Position = _spawnedPosition;
        Entity.Spawn(_spawned, new ReadOnlySpan<LocalTransform>(in pose));
    }

    private void DestroyBatch()
    {
        foreach (Entity[] batch in new[] { _created, _createdMany, _spawned })
        {
            for (int index = 0; index < batch.Length; ++index)
            {
                batch[index].Destroy();
                batch[index] = Entity.Null;
            }
        }
    }

    private void ReportBatch(Entity[] created, Entity[] spawned)
    {
        Vector3 spawnedPosition = _spawnedPosition;
        FeatureCheck.Run("Churner.named", () => FeatureCheck.All(
            FeatureCheck.Equal("name of the first created", created[0].Name, ChurnName),
            FeatureCheck.Equal("name of the last created", created[BatchSize - 1].Name, ChurnName)));
        FeatureCheck.Run("Churner.spawn_values", () => FeatureCheck.All(
            FeatureCheck.Equal("first spawned position", spawned[0].GetComponent<LocalTransform>().Position,
                spawnedPosition),
            FeatureCheck.Equal("last spawned position", spawned[BatchSize - 1].GetComponent<LocalTransform>().Position,
                spawnedPosition)));
    }

    /// <summary>
    /// Null when IsAlive of every entity in 'batch' equals 'alive', otherwise the first that differs.
    /// </summary>
    private static string? FirstAlive(string what, Entity[] batch, bool alive)
    {
        for (int index = 0; index < batch.Length; ++index)
        {
            if (batch[index].IsAlive != alive)
            {
                return what + " entity " + index + ": alive " + (!alive) + ", expected " + alive;
            }
        }
        return null;
    }
}
