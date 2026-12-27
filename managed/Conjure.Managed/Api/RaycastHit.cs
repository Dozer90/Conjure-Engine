using System.Numerics;
using System.Runtime.InteropServices;

namespace Conjure;

// The native query fills these spans directly. Keep the 56-byte stride of conjure_raycast_hit.
/// <summary>
/// One hit of a physics query. IsTrigger is true for a trigger volume, which a query hits only with
/// QueryFlags.IncludeTriggers.
/// </summary>
[StructLayout(LayoutKind.Sequential, Size = 56)]
public readonly struct RaycastHit
{
    /// <summary>
    /// The object that owns the body. For a compound this can be a parent of the object you hit.
    /// </summary>
    public readonly Entity Entity;
    public readonly Vector3 Point;
    public readonly Vector3 Normal;
    public readonly float Distance;
    public readonly int Layer;

    private readonly byte _isTrigger;

    /// <summary>
    /// The object whose collider was hit. This is Entity itself for the body's own colliders.
    /// </summary>
    public readonly Entity Part;

    public RaycastHit(Entity entity, Vector3 point, Vector3 normal, float distance, int layer)
    {
        Entity = entity;
        Part = entity;
        Point = point;
        Normal = normal;
        Distance = distance;
        Layer = layer;
        _isTrigger = 0;
    }

    /// <summary>
    /// True when the body hit is a trigger volume.
    /// </summary>
    public bool IsTrigger => _isTrigger != 0;

    public override string ToString() => Entity + " at " + Point + " (" + Distance + ")";
}
