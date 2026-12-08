using System;
using System.Numerics;
using Conjure;
using Conjure.Interop;

namespace Game;

/// <summary>
/// On DeepChain_0, the root of the chain DeepChain_0..7 (each the only child of the one before): wiggles the seven
/// children about their Z axes every update. Frame 2 walks the chain (entity_get_children, entity_get_parent,
/// entity_get_root), checks the native world pose against the locals composed here, reparents DeepChain_7 keeping its
/// world pose and back (transform_set_parent_ex), inserts a child at sibling index 0 and reads the interpolated pose
/// of an entity physics does not drive. Frame 30 reads the interpolated pose of BouncySphere, which physics drives.
/// </summary>
public sealed class ChainWiggle : FeatureScript
{
    private const int ChainLength = 8;
    private const int ReportFrame = 2;
    private const int InterpolatedFrame = 30;
    private const string PhysicsDrivenName = "BouncySphere";

    public float AmplitudeRadians = 0.15f;
    public float FrequencyHertz = 0.5f;

    [SerializeField]
    [HideInInspector]
    private float _seconds;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity[] chain = FindChain();
        if (frame == ReportFrame)
        {
            ReportChainChecks(chain);
        }
        if (frame == InterpolatedFrame)
        {
            Entity driven = Entity.Find(PhysicsDrivenName);
            FeatureCheck.Run("ChainWiggle.interpolated_physics", () =>
            {
                string? missing = FeatureCheck.Alive(driven, PhysicsDrivenName);
                if (missing != null)
                {
                    return missing;
                }
                TransformData interpolated = driven.Transform.Interpolated;
                Vector3 world = driven.Transform.World.Position;
                return FeatureCheck.That(
                    Vector3.Distance(interpolated.Position, world) < 1.0f,
                    "interpolated position " + FeatureCheck.Text(interpolated.Position) + ", expected within 1 m of "
                        + FeatureCheck.Text(world));
            });
        }
        _seconds += deltaTime;
        Wiggle(chain);
    }

    /// <summary>
    /// DeepChain_0..7 as far as the chain exists: entry i is Null when DeepChain_i is not the first child of entry i-1.
    /// </summary>
    private Entity[] FindChain()
    {
        Entity[] chain = new Entity[ChainLength];
        chain[0] = Entity;
        Span<Entity> children = stackalloc Entity[1];
        for (int index = 1; index < ChainLength; ++index)
        {
            if (chain[index - 1].IsNull || chain[index - 1].GetChildren(children) < 1)
            {
                break;
            }
            chain[index] = children[0];
        }
        return chain;
    }

    /// <summary>
    /// Turns each child of the chain about its local Z axis by a sine of the time, keeping its position.
    /// </summary>
    private void Wiggle(Entity[] chain)
    {
        for (int index = 1; index < ChainLength; ++index)
        {
            if (chain[index].IsNull)
            {
                return;
            }
            Transform link = chain[index].Transform;
            TransformData local = link.Local;
            float angle = AmplitudeRadians * MathF.Sin(2.0f * MathF.PI * FrequencyHertz * _seconds + index);
            local.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, angle);
            link.Local = local;
        }
    }

    private void ReportChainChecks(Entity[] chain)
    {
        Entity self = Entity;
        Entity last = chain[ChainLength - 1];
        Entity beforeLast = chain[ChainLength - 2];
        FeatureCheck.Run("ChainWiggle.chain_depth", () =>
        {
            for (int index = 1; index < ChainLength; ++index)
            {
                string expected = "DeepChain_" + index;
                if (chain[index].IsNull)
                {
                    return "chain ends after " + index + " entities, expected " + ChainLength;
                }
                string? failure = FeatureCheck.All(
                    FeatureCheck.Equal("child of DeepChain_" + (index - 1), chain[index].Name, expected),
                    FeatureCheck.Equal("children of DeepChain_" + (index - 1), chain[index - 1].ChildCount, 1));
                if (failure != null)
                {
                    return failure;
                }
            }
            return FeatureCheck.Equal("children of DeepChain_7", last.ChildCount, 0);
        });
        FeatureCheck.Run("ChainWiggle.parent_links", () => FeatureCheck.All(
            FeatureCheck.That(!last.IsNull, "DeepChain_7 not found"),
            FeatureCheck.Equal("Entity.Parent of DeepChain_7", last.Parent, beforeLast),
            FeatureCheck.Equal("Transform.Parent of DeepChain_7", last.Transform.Parent, beforeLast)));
        FeatureCheck.Run("ChainWiggle.root", () => FeatureCheck.All(
            FeatureCheck.That(!last.IsNull, "DeepChain_7 not found"),
            FeatureCheck.Equal("Root of DeepChain_7", last.Root, self.Root),
            FeatureCheck.That(!self.Root.IsNull, "DeepChain_0 has no root")));
        FeatureCheck.Run("ChainWiggle.world_composes", () =>
        {
            if (last.IsNull)
            {
                return "DeepChain_7 not found";
            }
            TransformData composed = self.Transform.World;
            for (int index = 1; index < ChainLength; ++index)
            {
                composed = Compose(composed, chain[index].Transform.Local);
            }
            return FeatureCheck.Near("world position of DeepChain_7", last.Transform.World.Position,
                composed.Position, 1e-3f);
        });
        FeatureCheck.Run("ChainWiggle.reparent_keeps_world", () =>
        {
            if (last.IsNull)
            {
                return "DeepChain_7 not found";
            }
            Entity middle = chain[3];
            Transform moved = last.Transform;
            TransformData world = moved.World;
            TransformData local = moved.Local;
            moved.SetParent(middle, keepWorld: true);
            Entity parentAfterMove = moved.Parent;
            Vector3 worldAfterMove = moved.World.Position;
            moved.SetParent(beforeLast, keepWorld: true);
            return FeatureCheck.All(
                FeatureCheck.Equal("parent after the move", parentAfterMove, middle),
                FeatureCheck.Near("world position after the move", worldAfterMove, world.Position, 1e-3f),
                FeatureCheck.Equal("parent after moving back", moved.Parent, beforeLast),
                FeatureCheck.Near("local position after moving back", moved.Local.Position, local.Position, 1e-3f));
        });
        FeatureCheck.Run("ChainWiggle.sibling_index", () =>
        {
            if (last.IsNull)
            {
                return "DeepChain_7 not found";
            }
            Span<Entity> created = stackalloc Entity[1];
            Entity.CreateMany(1, created, beforeLast);
            Entity inserted = created[0];
            inserted.Transform.SetParent(beforeLast, keepWorld: false, index: 0);
            Span<Entity> children = stackalloc Entity[2];
            int count = beforeLast.GetChildren(children);
            string? failure = FeatureCheck.All(
                FeatureCheck.Equal("children of DeepChain_6", count, 2),
                FeatureCheck.Equal("first child", children[0], inserted),
                FeatureCheck.Equal("second child", children[1], last));
            inserted.Destroy();
            return failure;
        });
        FeatureCheck.Run("ChainWiggle.interpolated_not_driven", () =>
            FeatureCheck.Throws<ConjureNativeException>(
                "Interpolated of an entity physics does not drive", () => _ = self.Transform.Interpolated));
    }

    /// <summary>
    /// The world pose of a child: its local pose carried by the parent's world pose (scale, then rotation, then
    /// translation).
    /// </summary>
    private static TransformData Compose(TransformData parent, TransformData local)
    {
        return new TransformData
        {
            Position = parent.Position + Vector3.Transform(parent.Scale * local.Position, parent.Rotation),
            Rotation = Quaternion.Normalize(parent.Rotation * local.Rotation),
            Scale = parent.Scale * local.Scale,
        };
    }
}
