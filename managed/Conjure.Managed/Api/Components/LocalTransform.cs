using System.Numerics;
using System.Runtime.InteropServices;

namespace Conjure.Components;

// Mirrors scene::local_transform (40 bytes); the bindings add the other mirrors.
/// <summary>
/// An entity's transform relative to its parent: position, rotation (x, y, z, w) and scale.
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
