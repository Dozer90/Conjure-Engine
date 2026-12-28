using System;
using Conjure;

namespace Game;

/// <summary>
/// On ParticleRoot: once its Particle prefab is resident, instantiates ParticleCount particles under itself in one
/// call and gives each a ParticleMotion (the sample's own ECS component) with a drift of its own; DodSpanMover, on the
/// same entity, moves them. The prefab is a serialised reference, so an export takes it along. Frame 1 checks the
/// reference and requests the prefab; frame 150 checks the particles and their motion. The particles are serialised
/// with the progress, so a hot reload keeps the handles the checks read.
/// </summary>
public sealed class ParticleSpawner : FeatureScript
{
    /// <summary>
    /// The number of particles spawned.
    /// </summary>
    public const int ParticleCount = 1000;

    private const int ReportFrame = 150;

    public AssetRef<PrefabAsset> Particle;
    public float DriftSpeed = 0.5f;

    [SerializeField]
    [HideInInspector]
    private Entity[] _particles = Array.Empty<Entity>();

    [SerializeField]
    [HideInInspector]
    private int _spawned = -1;

    /// <summary>
    /// The particles instantiated so far: -1 until the prefab was resident, then ParticleCount.
    /// </summary>
    public int Spawned => _spawned;

    protected override void Tick(int frame, float deltaTime)
    {
        Prefab particle = new Prefab(Particle);
        if (frame == 1)
        {
            Particles.Emit(Entity, 1);
            FeatureCheck.Run("ParticleSpawner.prefab_reference", () =>
                FeatureCheck.That(particle.IsValid, "Particle holds no prefab"));
            if (particle.IsValid)
            {
                particle.Load();
            }
        }
        if (_spawned < 0 && frame < ReportFrame && particle.IsValid && particle.IsLoaded)
        {
            Spawn(particle);
        }
        if (frame == ReportFrame)
        {
            Report();
        }
    }

    private void Spawn(Prefab particle)
    {
        Entity self = Entity;
        _particles = new Entity[ParticleCount];
        int count = particle.InstantiateMany(ParticleCount, _particles, self);
        for (int index = 0; index < count; ++index)
        {
            float angle = index * 2.399963f;
            ParticleMotion motion = new ParticleMotion
            {
                VelocityX = MathF.Cos(angle) * DriftSpeed,
                VelocityY = DriftSpeed * 0.25f * (index % 7) / 7.0f,
                VelocityZ = MathF.Sin(angle) * DriftSpeed,
                Age = 0.0f,
            };
            _particles[index].AddComponent(motion);
        }
        _spawned = count;
    }

    private void Report()
    {
        Entity self = Entity;
        Entity[] particles = _particles;
        int spawned = _spawned;
        FeatureCheck.Run("ParticleSpawner.spawned", () => FeatureCheck.All(
            FeatureCheck.That(spawned >= 0, "Particle was not resident by frame " + ReportFrame),
            FeatureCheck.Equal("particles", spawned, ParticleCount),
            FeatureCheck.AtLeast("children of ParticleRoot", self.ChildCount, ParticleCount)));
        FeatureCheck.Run("ParticleSpawner.motion", () =>
        {
            if (spawned != ParticleCount || particles.Length != ParticleCount)
            {
                return "no particles to inspect";
            }
            for (int index = 0; index < ParticleCount; ++index)
            {
                if (!particles[index].HasComponent<ParticleMotion>())
                {
                    return "particle " + index + " has no ParticleMotion";
                }
            }
            return null;
        });
    }
}
