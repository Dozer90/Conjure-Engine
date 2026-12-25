using System;
using System.Numerics;
using Conjure;
using Conjure.Components;
using Conjure.Dod;

namespace Game;

/// <summary>
/// On ParticleRoot, beside ParticleSpawner: every update, once the particles exist, moves all of them through one
/// ComponentQuery over LocalTransform and ParticleMotion (query_begin, query_end), writing the columns as spans.
/// Frame 1 checks it finds its ParticleSpawner (script_get_slots). Frame 200 checks the rows the query visited, that a
/// position written through the span is what the transform facade reads once the scope closed, and that a
/// Prefab.Instantiate inside the scope is deferred to the scope's end (the routing path), after which the instance is
/// destroyed again.
/// </summary>
public sealed class DodSpanMover : FeatureScript
{
    private const int ReportFrame = 200;

    protected override void Tick(int frame, float deltaTime)
    {
        ParticleSpawner? spawner = GetScript<ParticleSpawner>();
        if (frame == 1)
        {
            FeatureCheck.Run("DodSpanMover.finds_spawner", () =>
                FeatureCheck.That(spawner != null, "no ParticleSpawner on ParticleRoot"));
        }
        if (spawner == null || spawner.Spawned != ParticleSpawner.ParticleCount)
        {
            if (frame == ReportFrame)
            {
                FeatureCheck.Fail("DodSpanMover.rows", "the particles did not exist by frame " + ReportFrame);
                FeatureCheck.Fail("DodSpanMover.span_write_visible", "no particles to move");
                FeatureCheck.Fail("DodSpanMover.instantiate_in_scope", "no particles to move");
            }
            return;
        }
        if (frame != ReportFrame)
        {
            Move(deltaTime, null);
            return;
        }
        AssetRef<PrefabAsset> particle = spawner.Particle;
        Entity root = Entity;
        Entity sampled = Entity.Null;
        Vector3 written = Vector3.Zero;
        Entity deferred = Entity.Null;
        bool aliveInScope = true;
        int rows = Move(deltaTime, (Entity first, Vector3 position) =>
        {
            sampled = first;
            written = position;
            deferred = new Prefab(particle).Instantiate(root);
            aliveInScope = deferred.IsAlive;
        });
        FeatureCheck.Run("DodSpanMover.rows", () => FeatureCheck.Equal(
            "rows visited", rows, ParticleSpawner.ParticleCount));
        FeatureCheck.Run("DodSpanMover.span_write_visible", () => FeatureCheck.All(
            FeatureCheck.That(!sampled.IsNull, "no row was visited"),
            FeatureCheck.Equal("position read after the scope", sampled.Transform.Position, written)));
        bool aliveAfterScope = deferred.IsAlive;
        FeatureCheck.Run("DodSpanMover.instantiate_in_scope", () => FeatureCheck.All(
            FeatureCheck.That(!deferred.IsNull, "Instantiate inside the scope returned no id"),
            FeatureCheck.Equal("alive inside the scope", aliveInScope, false),
            FeatureCheck.Equal("alive after the scope", aliveAfterScope, true)));
        deferred.Destroy();
    }

    /// <summary>
    /// Moves every particle by its drift for 'deltaTime' and ages it; returns the rows visited. 'insideScope', when
    /// given, runs once inside the open scope with the first row's entity and the position just written to it.
    /// </summary>
    private static int Move(float deltaTime, Action<Entity, Vector3>? insideScope)
    {
        int rows = 0;
        using ComponentQuery query = ComponentQuery.Begin<LocalTransform, ParticleMotion>();
        while (query.NextChunk(out ChunkView chunk))
        {
            Span<LocalTransform> transforms = chunk.Get<LocalTransform>(0);
            Span<ParticleMotion> motions = chunk.Get<ParticleMotion>(1);
            for (int index = 0; index < chunk.Count; ++index)
            {
                ref ParticleMotion motion = ref motions[index];
                Vector3 velocity = new Vector3(motion.VelocityX, motion.VelocityY, motion.VelocityZ);
                transforms[index].Position += velocity * deltaTime;
                motion.Age += deltaTime;
            }
            if (insideScope != null && rows == 0 && chunk.Count > 0)
            {
                insideScope(chunk.Entities[0], transforms[0].Position);
                insideScope = null;
            }
            rows += chunk.Count;
        }
        return rows;
    }
}
