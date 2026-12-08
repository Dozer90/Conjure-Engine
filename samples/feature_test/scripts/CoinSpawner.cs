using System;
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// On CoinSpawner: once its Coin prefab is resident, instantiates CoinCount coins one by one under itself on a ring
/// (prefab_instantiate with a pose), overrides the first coin's scale, duplicates the first coin (entity_duplicate),
/// and destroys every coin and the copy LifetimeSeconds after they appeared. The prefab is a serialised reference, so
/// an export takes it along. Frame 1 checks the reference and requests the prefab; frame 100 checks the coins, the
/// override and the copy; frame 590 checks that everything went once its lifetime was up. The coins, the copy and the
/// authored scale are serialised with the progress, so a hot reload keeps the handles the destroy and the checks use.
/// </summary>
public sealed class CoinSpawner : FeatureScript
{
    private const int CoinCount = 50;
    private const int ReportFrame = 100;
    private const int DestroyReportFrame = 590;
    private const float OverrideScale = 1.5f;

    public AssetRef<PrefabAsset> Coin;
    public float RingRadius = 3.0f;
    public float LifetimeSeconds = 2.0f;

    [SerializeField]
    [HideInInspector]
    private Entity[] _coins = Array.Empty<Entity>();

    [SerializeField]
    [HideInInspector]
    private Entity _copy;

    [SerializeField]
    [HideInInspector]
    private Vector3 _authoredScale = Vector3.One;

    [SerializeField]
    [HideInInspector]
    private int _spawned = -1;

    [SerializeField]
    [HideInInspector]
    private float _age;

    [SerializeField]
    [HideInInspector]
    private bool _destroyed;

    [SerializeField]
    [HideInInspector]
    private float _destroyedAtAge;

    protected override void Tick(int frame, float deltaTime)
    {
        Prefab coin = new Prefab(Coin);
        if (frame == 1)
        {
            FeatureCheck.Run("CoinSpawner.prefab_reference", () =>
                FeatureCheck.That(coin.IsValid, "Coin holds no prefab"));
            if (coin.IsValid)
            {
                coin.Load();
            }
        }
        if (_spawned < 0 && frame < ReportFrame && coin.IsValid && coin.IsLoaded)
        {
            Spawn(coin);
        }
        if (frame == ReportFrame)
        {
            Report(coin);
        }
        if (_spawned >= 0 && !_destroyed)
        {
            _age += deltaTime;
            if (_age >= LifetimeSeconds)
            {
                DestroyAll();
            }
        }
        if (frame == DestroyReportFrame)
        {
            ReportDestroyed();
        }
    }

    private void Spawn(Prefab coin)
    {
        Entity self = Entity;
        _coins = new Entity[CoinCount];
        _spawned = 0;
        for (int index = 0; index < CoinCount; ++index)
        {
            float angle = 2.0f * MathF.PI * index / CoinCount;
            TransformData pose = TransformData.Identity;
            pose.Position = new Vector3(MathF.Cos(angle) * RingRadius, 0.5f, MathF.Sin(angle) * RingRadius);
            _coins[index] = coin.Instantiate(self, pose);
            ++_spawned;
        }
        Transform first = _coins[0].Transform;
        _authoredScale = first.Scale;
        first.Scale = new Vector3(OverrideScale);
        _copy = _coins[0].Duplicate();
    }

    private void Report(Prefab coin)
    {
        Entity[] coins = _coins;
        Entity copy = _copy;
        int spawned = _spawned;
        Vector3 authoredScale = _authoredScale;
        FeatureCheck.Run("CoinSpawner.prefab_loaded", () => FeatureCheck.All(
            FeatureCheck.Equal("IsValid", coin.IsValid, true),
            FeatureCheck.Equal("IsLoaded", coin.IsLoaded, true)));
        FeatureCheck.Run("CoinSpawner.spawned", () =>
        {
            string? failure = FeatureCheck.Equal("coins instantiated", spawned, CoinCount);
            if (failure != null)
            {
                return failure;
            }
            for (int index = 0; index < CoinCount; ++index)
            {
                Entity instance = coins[index];
                failure = FeatureCheck.All(
                    FeatureCheck.Equal("coin " + index + " alive", instance.IsAlive, true),
                    FeatureCheck.Equal("coin " + index + " is an instance root", Prefab.IsInstanceRoot(instance), true),
                    FeatureCheck.Equal("source of coin " + index, Prefab.SourceOf(instance), coin.Asset),
                    FeatureCheck.Equal("parent of coin " + index, instance.Parent, Entity));
                if (failure != null)
                {
                    return failure;
                }
            }
            return null;
        });
        FeatureCheck.Run("CoinSpawner.override", () => spawned != CoinCount || coins.Length != CoinCount
            ? "no coins to inspect"
            : FeatureCheck.All(
                FeatureCheck.Near("scale of coin 0", coins[0].Transform.Scale, new Vector3(OverrideScale), 1e-6f),
                FeatureCheck.Near("scale of coin 1", coins[1].Transform.Scale, authoredScale, 1e-6f),
                FeatureCheck.Equal("source of coin 0 after the override", Prefab.SourceOf(coins[0]), coin.Asset)));
        FeatureCheck.Run("CoinSpawner.duplicate", () => spawned != CoinCount || coins.Length != CoinCount
            ? "no coins to inspect"
            : FeatureCheck.All(
                FeatureCheck.Equal("copy alive", copy.IsAlive, true),
                FeatureCheck.That(copy != coins[0], "the copy is the original"),
                FeatureCheck.Equal("name of the copy", copy.Name, coins[0].Name),
                FeatureCheck.Equal("children of the copy", copy.ChildCount, coins[0].ChildCount),
                FeatureCheck.Near("scale of the copy", copy.Transform.Scale, new Vector3(OverrideScale), 1e-6f)));
    }

    private void DestroyAll()
    {
        foreach (Entity instance in _coins)
        {
            instance.Destroy();
        }
        _copy.Destroy();
        _destroyed = true;
        _destroyedAtAge = _age;
    }

    private void ReportDestroyed()
    {
        Entity[] coins = _coins;
        Entity copy = _copy;
        bool destroyed = _destroyed;
        float destroyedAtAge = _destroyedAtAge;
        FeatureCheck.Run("CoinSpawner.destroyed_after_lifetime", () =>
        {
            string? failure = FeatureCheck.All(
                FeatureCheck.Equal("destroyed by frame " + DestroyReportFrame, destroyed, true),
                FeatureCheck.Equal("coins held", coins.Length, CoinCount),
                FeatureCheck.AtLeast("age at the destroy in seconds", destroyedAtAge, LifetimeSeconds),
                FeatureCheck.Equal("copy alive", copy.IsAlive, false));
            if (failure != null)
            {
                return failure;
            }
            for (int index = 0; index < coins.Length; ++index)
            {
                if (coins[index].IsAlive)
                {
                    return "coin " + index + " is still alive";
                }
            }
            return null;
        });
    }
}
