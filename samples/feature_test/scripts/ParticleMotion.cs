using System.Runtime.InteropServices;
using Conjure;

namespace Game;

/// <summary>
/// The sample's own ECS component, registered when the game assembly loads: the drift of one particle.
/// ParticleSpawner adds it to each of its 1,000 particles, DodSpanMover moves them through a ComponentQuery span over
/// LocalTransform and it, and ComponentApi takes it through the typed component API, so a managed component type is
/// present in the sample's world.
/// </summary>
[EcsComponent]
[StructLayout(LayoutKind.Sequential)]
public struct ParticleMotion
{
    public float VelocityX;
    public float VelocityY;
    public float VelocityZ;
    public float Age;
}
