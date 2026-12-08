using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On SpriteGridRoot: once its SpriteCell prefab is resident, instantiates CellCount copies under itself in one call
/// (prefab_instantiate_many) and lays them out in a grid of Columns columns, Spacing apart. The prefab is a serialised
/// reference, so an export takes it along. Frame 1 checks the reference and requests the prefab; frame 120 checks the
/// instances: their number, that each is a prefab root from SpriteCell (prefab_is_instance_root, prefab_source_of),
/// the grid and their sprites.
/// </summary>
public sealed class SpriteGridSpawner : FeatureScript
{
    private const int CellCount = 500;
    private const int ReportFrame = 120;

    public AssetRef<PrefabAsset> SpriteCell;
    public int Columns = 25;
    public float Spacing = 0.5f;

    [SerializeField]
    [HideInInspector]
    private int _childrenBefore;

    [SerializeField]
    [HideInInspector]
    private int _instantiated = -1;

    protected override void Tick(int frame, float deltaTime)
    {
        Prefab cell = new Prefab(SpriteCell);
        if (frame == 1)
        {
            FeatureCheck.Run("SpriteGridSpawner.prefab_reference", () =>
                FeatureCheck.That(cell.IsValid, "SpriteCell holds no prefab"));
            if (cell.IsValid)
            {
                cell.Load();
            }
        }
        if (_instantiated < 0 && frame < ReportFrame && cell.IsValid && cell.IsLoaded)
        {
            Spawn(cell);
        }
        if (frame == ReportFrame)
        {
            Report(cell);
        }
    }

    private void Spawn(Prefab cell)
    {
        Entity self = Entity;
        _childrenBefore = self.ChildCount;
        Entity[] roots = new Entity[CellCount];
        _instantiated = cell.InstantiateMany(CellCount, roots, self);
        for (int index = 0; index < _instantiated; ++index)
        {
            Transform placed = roots[index].Transform;
            placed.Position = GridPosition(index);
        }
    }

    private void Report(Prefab cell)
    {
        Entity self = Entity;
        int instantiated = _instantiated;
        int childrenBefore = _childrenBefore;
        Entity[] children = new Entity[childrenBefore + CellCount];
        int childCount = self.GetChildren(children);
        FeatureCheck.Run("SpriteGridSpawner.spawned", () => FeatureCheck.All(
            FeatureCheck.That(instantiated >= 0, "SpriteCell was not resident by frame " + ReportFrame),
            FeatureCheck.Equal("instances", instantiated, CellCount),
            FeatureCheck.Equal("children of SpriteGridRoot", childCount, childrenBefore + CellCount)));
        // The checks of the instances below fail with this text, rather than going unreported, without a grid.
        string? noGrid = instantiated == CellCount && childCount == childrenBefore + CellCount
            ? null
            : "no grid of " + CellCount + " instances to inspect";
        Entity first = noGrid == null ? children[childrenBefore] : Entity.Null;
        Entity last = noGrid == null ? children[childrenBefore + CellCount - 1] : Entity.Null;
        FeatureCheck.Run("SpriteGridSpawner.instance_roots", () => noGrid ?? FeatureCheck.All(
            FeatureCheck.Equal("first is an instance root", Prefab.IsInstanceRoot(first), true),
            FeatureCheck.Equal("last is an instance root", Prefab.IsInstanceRoot(last), true),
            FeatureCheck.Equal("source of the first", Prefab.SourceOf(first), cell.Asset)));
        FeatureCheck.Run("SpriteGridSpawner.grid", () => noGrid ?? FeatureCheck.All(
            FeatureCheck.Near("first cell", first.Transform.Position, GridPosition(0), 1e-5f),
            FeatureCheck.Near("last cell", last.Transform.Position, GridPosition(CellCount - 1), 1e-5f)));
        FeatureCheck.Run("SpriteGridSpawner.sprites", () => noGrid ?? FeatureCheck.All(
            FeatureCheck.Equal("first cell has a sprite", first.HasComponent<Sprite>(), true),
            FeatureCheck.Equal("last cell has a sprite", last.HasComponent<Sprite>(), true)));
    }

    private Vector3 GridPosition(int index)
    {
        int columns = Math.Max(1, Columns);
        return new Vector3(index % columns * Spacing, index / columns * Spacing, 0.0f);
    }
}
