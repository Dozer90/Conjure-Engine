using System;
using System.Numerics;
using Conjure.Interop;

namespace Conjure;

// Mirrors conjure_query_flags.
/// <summary>
/// What a physics query hits besides the default: without a flag a query skips trigger
/// volumes and includes static bodies.
/// </summary>
[Flags]
public enum QueryFlags : uint
{
    /// <summary>
    /// Triggers skipped, static bodies hit.
    /// </summary>
    None = 0,

    /// <summary>
    /// Trigger volumes are hit too (RaycastHit.IsTrigger tells them apart).
    /// </summary>
    IncludeTriggers = 1,

    /// <summary>
    /// Static bodies are skipped.
    /// </summary>
    ExcludeStatic = 2,
}

/// <summary>
/// Scene queries, gravity and the layer table through the physics_* entries. NotSupportedException when the build or
/// the configuration has no physics. Queries return what they hit and never throw for "nothing hit"; a short span
/// truncates and the full count comes back. A query without a mask tests every layer; an explicit mask is used as
/// given, so LayerMask.None hits nothing. Each query has an overload with a required QueryFlags (right after the hit or
/// result parameter) that can include trigger volumes or exclude static bodies; the overloads without it skip trigger
/// volumes and include static bodies (QueryFlags.None). A QueryFlags value outside the defined bits throws
/// ArgumentException. Pass a body in 'ignore' to skip the whole body. Passing a joined child skips only
/// that child's solid colliders and its own trigger volume. Other parts of the body still count.
/// </summary>
public static unsafe class Physics
{
    /// <summary>
    /// Turns off contacts and triggers between two different live objects from the next physics step.
    /// Pass false to restore normal layer and joint rules. Either order works. A body includes all its
    /// colliders. A parent includes its children, even with separate bodies. Queries still see them.
    /// The setting lasts until you restore collisions, either object is destroyed, or the engine shuts down.
    /// </summary>
    public static void IgnoreCollision(Entity a, Entity b, bool ignore = true)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsIgnoreCollision, NativeFunction.PhysicsIgnoreCollision);
        int status = api->PhysicsIgnoreCollision(a.Id, b.Id, ignore ? 1 : 0);
        NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsIgnoreCollision);
    }

    /// <summary>
    /// Lets a supported character or dynamic body pass through the platform's one-way colliders until
    /// clear. Pass a joined child to select only that child's colliders. Returns true for a drop
    /// already granted and false for Entity.Null or no matching support. A destroyed entity throws
    /// EntityNotAliveException. Gravity or your movement takes the actor through. A lower shelf
    /// still catches the actor, even when both shelves belong to one mesh. The permission ends early
    /// after half a second in which something else held the actor up, and after two seconds at the latest.
    /// </summary>
    public static bool DropThrough(Entity actor, Entity platform)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsDropThrough, NativeFunction.PhysicsDropThrough);
        int result = api->PhysicsDropThrough(actor.Id, platform.Id);
        NativeCheck.ThrowIfFailed(result, NativeFunction.PhysicsDropThrough);
        return result > 0;
    }

    /// <summary>
    /// The closest hit along a ray; false when nothing is hit within 'maxDistance'. Skips trigger volumes.
    /// Throws ArgumentException if any component of 'origin' is non-finite.
    /// </summary>
    public static bool Raycast(
        Vector3 origin,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return Raycast(origin, direction, maxDistance, out hit, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// The closest hit along a ray, with 'flags' choosing whether trigger volumes and static bodies count; false
    /// when nothing is hit within 'maxDistance'.
    /// Throws ArgumentException if any component of 'origin' is non-finite.
    /// </summary>
    public static bool Raycast(
        Vector3 origin,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsRaycast, NativeFunction.PhysicsRaycast);
        RayQuery query = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        RaycastHit result = default;
        int status = api->PhysicsRaycast(&query, (Interop.RaycastHit*)&result);
        NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsRaycast);
        hit = result;
        return status > 0;
    }

    /// <summary>
    /// Writes the nearest hit per part, closest first, up to 'hits.Length'. A ray inside a mesh can hit
    /// the back of a triangle. A ray through the mesh counts the entry only. Skips trigger volumes.
    /// Returns the hit count up to the larger of 1024 and 'hits.Length'. Pass an empty span to count only.
    /// Throws ArgumentException if any component of 'origin' is non-finite.
    /// </summary>
    public static int RaycastAll(
        Vector3 origin,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return RaycastAll(origin, direction, maxDistance, hits, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// RaycastAll with 'flags' choosing whether trigger volumes and static bodies count.
    /// Throws ArgumentException if any component of 'origin' is non-finite.
    /// </summary>
    public static int RaycastAll(
        Vector3 origin,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsRaycastAll, NativeFunction.PhysicsRaycastAll);
        RayQuery query = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        fixed (RaycastHit* pinned = hits)
        {
            int status = api->PhysicsRaycastAll(&query, (Interop.RaycastHit*)pinned, hits.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsRaycastAll);
            return status;
        }
    }

    /// <summary>
    /// Sweeps a sphere along a ray; false when nothing is hit. Skips trigger volumes. ArgumentException for a
    /// non-finite origin or radius.
    /// </summary>
    public static bool SphereCast(
        Vector3 origin,
        float radius,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return SphereCast(origin, radius, direction, maxDistance, out hit, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// SphereCast with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static bool SphereCast(
        Vector3 origin,
        float radius,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Sphere;
        query.Radius = radius;
        query.Rotation = Quaternion.Identity;
        return ShapeCast(in query, out hit);
    }

    /// <summary>
    /// Like SphereCast, writing the nearest hits first and skipping triggers. Returns the number found up to
    /// the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance,
    /// deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.
    /// </summary>
    public static int SphereCastAll(
        Vector3 origin,
        float radius,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return SphereCastAll(origin, radius, direction, maxDistance, hits, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// SphereCastAll with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static int SphereCastAll(
        Vector3 origin,
        float radius,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Sphere;
        query.Radius = radius;
        query.Rotation = Quaternion.Identity;
        return ShapeCastAll(in query, hits);
    }

    /// <summary>
    /// Sweeps an oriented box along a ray; false when nothing is hit. Skips trigger volumes. ArgumentException for
    /// a non-finite origin or half extents, or a rotation that is not a unit quaternion (such as default(Quaternion);
    /// a slightly drifted one is accepted and normalised).
    /// </summary>
    public static bool BoxCast(
        Vector3 origin,
        Vector3 halfExtents,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return BoxCast(origin, halfExtents, rotation, direction, maxDistance, out hit, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// BoxCast with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static bool BoxCast(
        Vector3 origin,
        Vector3 halfExtents,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Box;
        query.HalfExtents = halfExtents;
        query.Rotation = rotation;
        return ShapeCast(in query, out hit);
    }

    /// <summary>
    /// Like BoxCast, writing the nearest hits first and skipping triggers. Returns the number found up to
    /// the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance,
    /// deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.
    /// </summary>
    public static int BoxCastAll(
        Vector3 origin,
        Vector3 halfExtents,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return BoxCastAll(
            origin, halfExtents, rotation, direction, maxDistance, hits, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// BoxCastAll with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static int BoxCastAll(
        Vector3 origin,
        Vector3 halfExtents,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Box;
        query.HalfExtents = halfExtents;
        query.Rotation = rotation;
        return ShapeCastAll(in query, hits);
    }

    /// <summary>
    /// Sweeps a Y-axis capsule (total height 2 * (halfHeight + radius)) along a ray; false when nothing is hit.
    /// Skips trigger volumes. ArgumentException for a non-finite origin, radius or half height, or a rotation that is
    /// not a unit quaternion (such as default(Quaternion); a slightly drifted one is accepted and normalised).
    /// </summary>
    public static bool CapsuleCast(
        Vector3 origin,
        float radius,
        float halfHeight,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return CapsuleCast(
            origin, radius, halfHeight, rotation, direction, maxDistance, out hit, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// CapsuleCast with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static bool CapsuleCast(
        Vector3 origin,
        float radius,
        float halfHeight,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        out RaycastHit hit,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Capsule;
        query.Radius = radius;
        query.HalfExtents = new Vector3(0.0f, halfHeight, 0.0f);
        query.Rotation = rotation;
        return ShapeCast(in query, out hit);
    }

    /// <summary>
    /// Like CapsuleCast, writing the nearest hits first and skipping triggers. Returns the number found up to
    /// the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance,
    /// deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.
    /// </summary>
    public static int CapsuleCastAll(
        Vector3 origin,
        float radius,
        float halfHeight,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return CapsuleCastAll(
            origin, radius, halfHeight, rotation, direction, maxDistance, hits, QueryFlags.None, mask, ignore);
    }

    /// <summary>
    /// CapsuleCastAll with 'flags' choosing whether trigger volumes and static bodies count.
    /// </summary>
    public static int CapsuleCastAll(
        Vector3 origin,
        float radius,
        float halfHeight,
        Quaternion rotation,
        Vector3 direction,
        float maxDistance,
        Span<RaycastHit> hits,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        ShapeQuery query = default;
        query.Ray = MakeRay(origin, direction, maxDistance, flags, mask, ignore);
        query.Shape = (byte)CastShape.Capsule;
        query.Radius = radius;
        query.HalfExtents = new Vector3(0.0f, halfHeight, 0.0f);
        query.Rotation = rotation;
        return ShapeCastAll(in query, hits);
    }

    /// <summary>
    /// The bodies overlapping a sphere, up to 'entities.Length'; returns the total count (exact up to 1024 for
    /// a count query with an empty span; a longer span is always filled completely). Skips trigger volumes.
    /// ArgumentException for a non-finite center, or a negative or non-finite radius.
    /// </summary>
    public static int OverlapSphere(Vector3 center, float radius, Span<Entity> entities, LayerMask? mask = null)
    {
        return OverlapSphere(center, radius, entities, QueryFlags.None, mask, default);
    }

    /// <summary>
    /// OverlapSphere with 'flags' choosing whether trigger volumes and static bodies count, and an entity left
    /// out of the result ('ignore', typically the caller's own).
    /// </summary>
    public static int OverlapSphere(
        Vector3 center,
        float radius,
        Span<Entity> entities,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return OverlapSphere(center, radius, entities, default, flags, mask, ignore);
    }

    /// <summary>
    /// Returns one result per body. The matching entry in parts names the first overlapping collider object,
    /// preferring the body itself, then the child with the lowest entity ID. Pass an empty span to omit parts.
    /// A nonempty parts span must be at least as long as entities and separate from it.
    /// </summary>
    public static int OverlapSphere(
        Vector3 center,
        float radius,
        Span<Entity> entities,
        Span<Entity> parts,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        CheckParts(entities, parts);
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsOverlapSphere, NativeFunction.PhysicsOverlapSphere);
        uint flagBits = FlagBits(flags);
        fixed (Entity* pinned = entities)
        fixed (Entity* contributors = parts)
        {
            int status = api->PhysicsOverlapSphere(
                &center, radius, MaskBits(mask), flagBits, ignore.Id, (ulong*)pinned, entities.Length,
                (ulong*)contributors);
            NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsOverlapSphere);
            return status;
        }
    }

    /// <summary>
    /// The bodies overlapping an oriented box, up to 'entities.Length'; returns the total count (exact up to
    /// 1024 for a count query with an empty span; a longer span is always filled completely). Skips trigger
    /// volumes. ArgumentException for a non-finite center or half extents, or a rotation that is not a unit
    /// quaternion (such as default(Quaternion); a slightly drifted one is accepted and normalised).
    /// </summary>
    public static int OverlapBox(
        Vector3 center,
        Vector3 halfExtents,
        Quaternion rotation,
        Span<Entity> entities,
        LayerMask? mask = null)
    {
        return OverlapBox(center, halfExtents, rotation, entities, QueryFlags.None, mask, default);
    }

    /// <summary>
    /// OverlapBox with 'flags' choosing whether trigger volumes and static bodies count, and an entity left out
    /// of the result ('ignore', typically the caller's own).
    /// </summary>
    public static int OverlapBox(
        Vector3 center,
        Vector3 halfExtents,
        Quaternion rotation,
        Span<Entity> entities,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        return OverlapBox(center, halfExtents, rotation, entities, default, flags, mask, ignore);
    }

    /// <summary>
    /// Returns one result per body. The matching entry in parts names the first overlapping collider object,
    /// preferring the body itself, then the child with the lowest entity ID. Pass an empty span to omit parts.
    /// A nonempty parts span must be at least as long as entities and separate from it.
    /// </summary>
    public static int OverlapBox(
        Vector3 center,
        Vector3 halfExtents,
        Quaternion rotation,
        Span<Entity> entities,
        Span<Entity> parts,
        QueryFlags flags,
        LayerMask? mask = null,
        Entity ignore = default)
    {
        CheckParts(entities, parts);
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsOverlapBox, NativeFunction.PhysicsOverlapBox);
        uint flagBits = FlagBits(flags);
        fixed (Entity* pinned = entities)
        fixed (Entity* contributors = parts)
        {
            int status = api->PhysicsOverlapBox(
                &center, &halfExtents, &rotation, MaskBits(mask), flagBits, ignore.Id, (ulong*)pinned,
                entities.Length, (ulong*)contributors);
            NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsOverlapBox);
            return status;
        }
    }

    /// <summary>
    /// The world gravity (m/s^2); setting it takes effect at the next fixed step. Setting a vector longer than
    /// 1000 m/s^2 (about 100 g), or one with a NaN or infinite component, throws ArgumentException and keeps the
    /// gravity in effect.
    /// </summary>
    public static Vector3 Gravity
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsGetGravity, NativeFunction.PhysicsGetGravity);
            Vector3 value = Vector3.Zero;
            NativeCheck.ThrowIfFailed(api->PhysicsGetGravity(&value), NativeFunction.PhysicsGetGravity);
            return value;
        }
        set
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->PhysicsSetGravity, NativeFunction.PhysicsSetGravity);
            NativeCheck.ThrowIfFailed(api->PhysicsSetGravity(&value), NativeFunction.PhysicsSetGravity);
        }
    }

    /// <summary>
    /// The mask of the named layer; KeyNotFoundException for a name the layer table lacks.
    /// </summary>
    public static LayerMask Layer(string name) => LayerMask.FromIndex(LayerIndex(name));

    /// <summary>
    /// The index of the named layer; KeyNotFoundException for a name the layer table lacks.
    /// </summary>
    public static int LayerIndex(string name)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsLayerIndex, NativeFunction.PhysicsLayerIndex);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(name, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            int status = api->PhysicsLayerIndex(pinned, encoded.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsLayerIndex);
            return status;
        }
    }

    /// <summary>
    /// The name of a layer index; KeyNotFoundException beyond the table.
    /// </summary>
    public static string LayerName(int layer)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsLayerName, NativeFunction.PhysicsLayerName);
        string name = Utf8Marshal.ReadNeeded(layer, static (int state, byte* buffer, int capacity) =>
        {
            return NativeBridge.Api->PhysicsLayerName(state, buffer, capacity);
        }, out int status);
        NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsLayerName);
        return name;
    }

    /// <summary>
    /// True when bodies on the two layers collide.
    /// </summary>
    public static bool LayersCollide(int layerA, int layerB)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsLayersCollide, NativeFunction.PhysicsLayersCollide);
        int status = api->PhysicsLayersCollide(layerA, layerB);
        NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsLayersCollide);
        return status > 0;
    }

    private static void CheckParts(Span<Entity> entities, Span<Entity> parts)
    {
        if (!parts.IsEmpty && (parts.Length < entities.Length || entities.Overlaps(parts)))
        {
            throw new ArgumentException("Use a separate parts span at least as long as entities.", nameof(parts));
        }
    }

    private static int ShapeCastAll(in ShapeQuery query, Span<RaycastHit> hits)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsShapeCastAll, NativeFunction.PhysicsShapeCastAll);
        fixed (ShapeQuery* pinned = &query)
        fixed (RaycastHit* output = hits)
        {
            int status = api->PhysicsShapeCastAll(pinned, (Interop.RaycastHit*)output, hits.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsShapeCastAll);
            return status;
        }
    }

    private static bool ShapeCast(in ShapeQuery query, out RaycastHit hit)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->PhysicsShapeCast, NativeFunction.PhysicsShapeCast);
        RaycastHit result = default;
        int status;
        fixed (ShapeQuery* pinned = &query)
        {
            status = api->PhysicsShapeCast(pinned, (Interop.RaycastHit*)&result);
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.PhysicsShapeCast);
        hit = result;
        return status > 0;
    }

    private static RayQuery MakeRay(
        Vector3 origin,
        Vector3 direction,
        float maxDistance,
        QueryFlags flags,
        LayerMask? mask,
        Entity ignore)
    {
        RayQuery query = default;
        query.Origin = origin;
        query.Direction = direction;
        query.MaxDistance = maxDistance;
        query.LayerMask = MaskBits(mask);
        query.IgnoreEntity = ignore.Id;
        query.Flags = FlagBits(flags);
        return query;
    }

    // Native refuses an undefined bit with INVALID_ARGUMENT "flags"; checking here first names the value.
    private static uint FlagBits(QueryFlags flags)
    {
        const QueryFlags known = QueryFlags.IncludeTriggers | QueryFlags.ExcludeStatic;
        if ((flags & ~known) != 0)
        {
            throw new ArgumentException("QueryFlags value " + (uint)flags + " holds undefined bits", nameof(flags));
        }
        return (uint)flags;
    }

    // No mask (null, the default argument) means every layer; an explicit mask is passed through, so
    // LayerMask.None matches nothing.
    private static uint MaskBits(LayerMask? mask) => mask.HasValue ? mask.Value.Bits : LayerMask.All.Bits;
}
