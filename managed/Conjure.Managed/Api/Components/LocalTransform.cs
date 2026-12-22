using System.Numerics;
using System.Runtime.InteropServices;

namespace Conjure.Components;

// Mirrors scene::local_transform (40 bytes); the bindings add the other mirrors.
/// <summary>
/// An entity's transform relative to its parent: position, rotation (x, y, z, w) and scale.
/// Start with LocalTransform.Identity. The default struct has a zero rotation. AddComponent, SetComponent and
/// Spawn require finite fields and a rotation longer than 1e-6. Direct writes through a ComponentQuery span
/// bypass these checks.
/// </summary>
[NativeComponent("conjure.scene.local_transform")]
[StructLayout(LayoutKind.Sequential)]
public struct LocalTransform : IComponent
{
    public Vector3 Position;
    public Quaternion Rotation;
    public Vector3 Scale;

    public static LocalTransform Identity => new LocalTransform
    {
        Position = Vector3.Zero,
        Rotation = Quaternion.Identity,
        Scale = Vector3.One,
    };
}
