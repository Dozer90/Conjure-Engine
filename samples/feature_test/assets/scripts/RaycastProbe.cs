using System;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// On Raycaster, an entity above open Ground: on frame 60, once every body exists and the scene has settled, it
/// queries the physics world straight down (physics_raycast, physics_raycast_all, physics_shape_cast for a sphere, a
/// box and a capsule, physics_overlap_sphere and physics_overlap_box) and checks the hits against each other, the
/// layer masks and the trigger flag (a ray down onto TriggerVolume from 10 m above it).
/// </summary>
public sealed class RaycastProbe : FeatureScript
{
    private const int ReportFrame = 60;
    private const float Range = 100.0f;
    private const float CastRadius = 0.25f;
    private const string GroundName = "Ground";
    private const string TriggerName = "TriggerVolume";

    protected override void Tick(int frame, float deltaTime)
    {
        if (frame != ReportFrame)
        {
            return;
        }
        Entity ground = Entity.Find(GroundName);
        Physics.IgnoreCollision(Entity, ground);
        Physics.IgnoreCollision(ground, Entity, false);
        Vector3 origin = Entity.Transform.World.Position;
        Vector3 down = -Vector3.UnitY;
        bool groundHit = Physics.Raycast(origin, down, Range, out RaycastHit hit);
        FeatureCheck.Run("RaycastProbe.ground_hit", () => FeatureCheck.All(
            FeatureCheck.Alive(ground, GroundName),
            FeatureCheck.Equal("hit", groundHit, true),
            FeatureCheck.Equal("entity hit", hit.Entity, ground),
            FeatureCheck.Equal("ordinary ground stays solid", Physics.DropThrough(Entity, ground), false),
            FeatureCheck.AtLeast("normal y", hit.Normal.Y, 0.9f),
            FeatureCheck.Near("distance against the hit point", hit.Distance, origin.Y - hit.Point.Y, 1e-3f)));
        FeatureCheck.Run("RaycastProbe.raycast_all_sorted", () =>
        {
            Span<RaycastHit> hits = stackalloc RaycastHit[8];
            int count = Physics.RaycastAll(origin, down, Range, hits);
            if (count < 1)
            {
                return "count: actual " + count + ", expected at least 1";
            }
            for (int index = 1; index < Math.Min(count, hits.Length); ++index)
            {
                if (hits[index].Distance < hits[index - 1].Distance)
                {
                    return "hit " + index + " at " + FeatureCheck.Text(hits[index].Distance) + " before hit "
                        + (index - 1) + " at " + FeatureCheck.Text(hits[index - 1].Distance);
                }
            }
            return FeatureCheck.Near("nearest distance", hits[0].Distance, hit.Distance, 1e-3f);
        });
        FeatureCheck.Run("RaycastProbe.miss_upward", () =>
            FeatureCheck.Equal("hit above", Physics.Raycast(origin, Vector3.UnitY, Range, out _), false));
        FeatureCheck.Run("RaycastProbe.mask_none", () => FeatureCheck.Equal(
            "hit with LayerMask.None", Physics.Raycast(origin, down, Range, out _, LayerMask.None), false));
        FeatureCheck.Run("RaycastProbe.mask_excludes_layer", () =>
        {
            LayerMask others = ~LayerMask.FromIndex(hit.Layer);
            bool masked = Physics.Raycast(origin, down, Range, out RaycastHit other, others);
            return FeatureCheck.That(
                !masked || other.Layer != hit.Layer,
                "a ray masking layer " + hit.Layer + " hit layer " + other.Layer);
        });
        FeatureCheck.Run("RaycastProbe.sphere_cast", () =>
        {
            bool cast = Physics.SphereCast(origin, CastRadius, down, Range, out RaycastHit swept);
            return FeatureCheck.All(
                FeatureCheck.AtLeast("swept hits", Physics.SphereCastAll(
                    origin, CastRadius, down, Range, Span<RaycastHit>.Empty), 1),
                FeatureCheck.Equal("hit", cast, true),
                FeatureCheck.Equal("entity hit", swept.Entity, ground),
                FeatureCheck.Near("distance", swept.Distance, hit.Distance - CastRadius, 0.05f));
        });
        FeatureCheck.Run("RaycastProbe.box_cast", () =>
        {
            Vector3 halfExtents = new Vector3(CastRadius);
            bool cast = Physics.BoxCast(origin, halfExtents, Quaternion.Identity, down, Range, out RaycastHit swept);
            return FeatureCheck.All(
                FeatureCheck.AtLeast("swept hits", Physics.BoxCastAll(
                    origin, halfExtents, Quaternion.Identity, down, Range, Span<RaycastHit>.Empty), 1),
                FeatureCheck.Equal("hit", cast, true),
                FeatureCheck.Near("distance", swept.Distance, hit.Distance - CastRadius, 0.05f));
        });
        FeatureCheck.Run("RaycastProbe.capsule_cast", () =>
        {
            bool cast = Physics.CapsuleCast(
                origin, CastRadius, 0.5f, Quaternion.Identity, down, Range, out RaycastHit swept);
            return FeatureCheck.All(
                FeatureCheck.AtLeast("swept hits", Physics.CapsuleCastAll(
                    origin, CastRadius, 0.5f, Quaternion.Identity, down, Range, Span<RaycastHit>.Empty), 1),
                FeatureCheck.Equal("hit", cast, true),
                FeatureCheck.Near("distance", swept.Distance, hit.Distance - CastRadius - 0.5f, 0.05f));
        });
        FeatureCheck.Run("RaycastProbe.overlap_sphere", () =>
        {
            Span<Entity> found = stackalloc Entity[16];
            int count = Physics.OverlapSphere(hit.Point, 0.5f, found);
            return FeatureCheck.That(Contains(found, count, ground), "Ground not among " + count + " overlaps");
        });
        FeatureCheck.Run("RaycastProbe.overlap_box", () =>
        {
            Span<Entity> found = stackalloc Entity[16];
            int count = Physics.OverlapBox(hit.Point, new Vector3(0.5f), Quaternion.Identity, found);
            return FeatureCheck.That(Contains(found, count, ground), "Ground not among " + count + " overlaps");
        });
        Entity trigger = Entity.Find(TriggerName);
        FeatureCheck.Run("RaycastProbe.triggers_on_request", () =>
        {
            string? missing = FeatureCheck.Alive(trigger, TriggerName);
            if (missing != null)
            {
                return missing;
            }
            Vector3 above = trigger.Transform.World.Position + new Vector3(0.0f, 10.0f, 0.0f);
            bool withTriggers = Physics.Raycast(above, down, Range, out RaycastHit seen, QueryFlags.IncludeTriggers);
            bool withoutTriggers = Physics.Raycast(above, down, Range, out RaycastHit solid);
            return FeatureCheck.All(
                FeatureCheck.Equal("hit with IncludeTriggers", withTriggers, true),
                FeatureCheck.Equal("entity hit with IncludeTriggers", seen.Entity, trigger),
                FeatureCheck.Equal("IsTrigger", seen.IsTrigger, true),
                FeatureCheck.That(!withoutTriggers || solid.Entity != trigger, "the default query hit the trigger"));
        });
    }

    private static bool Contains(Span<Entity> found, int count, Entity wanted)
    {
        int limit = Math.Min(count, found.Length);
        for (int index = 0; index < limit; ++index)
        {
            if (found[index] == wanted)
            {
                return true;
            }
        }
        return false;
    }
}
