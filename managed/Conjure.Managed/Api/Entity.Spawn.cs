using System;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

// Mirrors conjure_spawn_flags.
/// <summary>
/// What Entity.Spawn makes.
/// </summary>
[Flags]
public enum SpawnOptions : uint
{
    /// <summary>
    /// Bare entities, as Entity.Create makes: outside the scene hierarchy, with no guid.
    /// </summary>
    None = 0,

    /// <summary>
    /// Scene entities under the parent given to Spawn (roots for Entity.Null), as Entity.CreateMany makes: each
    /// starts with an identity LocalTransform, which a LocalTransform among the components replaces.
    /// </summary>
    SceneEntities = 1,
}

/// <summary>
/// Batch spawn (native entity_spawn): entities.Length entities with up to four components each in one native call. Each
/// component span holds either one value, which every entity gets, or one value per entity. The entities equal,
/// component for component, what Entity.Create followed by AddComponent in argument order makes (with
/// SpawnOptions.SceneEntities: Entity.CreateMany, then SetComponent of a LocalTransform and AddComponent of the
/// others), and every ADDED observer already sees the given values, except that with SpawnOptions.SceneEntities outside
/// a ComponentQuery scope the LocalTransform ADDED observers see the identity transform, which the given value then
/// replaces (as with CreateMany then SetComponent); the AssetRef fields are bound by native, once per run of equal ids.
/// The transform companions (WorldTransform, RenderWorldTransform, TransformState, TransformDirty) come with a
/// LocalTransform and are refused beside one or with SceneEntities; without either they are ordinary components. The
/// components the scene or the script runtime maintain (the hierarchy, Inactive, Guid, the prefab components, scripts)
/// are refused. Outside a ComponentQuery scope the call creates all of the entities or none; inside one the ids are
/// reserved and the entities exist once the scope closes, as for Entity.Create.
/// </summary>
public readonly partial struct Entity
{
    /// <summary>
    /// The most entities one Spawn call creates.
    /// </summary>
    public const int MaxSpawnCount = 65536;

    /// <summary>
    /// Spawns entities.Length entities holding T1 and writes their ids to 'entities'; returns the count. An empty
    /// 'entities' returns 0 without calling native. Throws ArgumentOutOfRangeException above MaxSpawnCount,
    /// ArgumentException for a component span whose length is neither 1 nor entities.Length or a request native
    /// refuses (a refused or repeated component type, a parent without SpawnOptions.SceneEntities, unknown
    /// options), EntityNotAliveException for a dead parent and InvalidOperationException for an unregistered T1.
    /// A LocalTransform with a non-finite component or a rotation of length at most 1e-6 throws
    /// ArgumentException before any entity is created. Rotations outside the unit tolerance are normalised.
    /// </summary>
    public static unsafe int Spawn<T1>(
        Span<Entity> entities,
        ReadOnlySpan<T1> c1,
        SpawnOptions options = SpawnOptions.None,
        Entity parent = default)
        where T1 : unmanaged
    {
        if (!CheckSpawnCount(entities))
        {
            return 0;
        }
        uint stride1 = SpawnStride(c1.Length, entities.Length, sizeof(T1), nameof(c1));
        SpawnComponent* components = stackalloc SpawnComponent[1];
        fixed (T1* data1 = c1)
        {
            components[0] = SpawnPart(ComponentType<T1>.RequireId(), stride1, data1);
            return SpawnNative(entities, components, 1, options, parent);
        }
    }

    /// <summary>
    /// Spawn&lt;T1&gt; with two components, added in argument order.
    /// An invalid LocalTransform throws ArgumentException before any entity is created.
    /// </summary>
    public static unsafe int Spawn<T1, T2>(
        Span<Entity> entities,
        ReadOnlySpan<T1> c1,
        ReadOnlySpan<T2> c2,
        SpawnOptions options = SpawnOptions.None,
        Entity parent = default)
        where T1 : unmanaged
        where T2 : unmanaged
    {
        if (!CheckSpawnCount(entities))
        {
            return 0;
        }
        uint stride1 = SpawnStride(c1.Length, entities.Length, sizeof(T1), nameof(c1));
        uint stride2 = SpawnStride(c2.Length, entities.Length, sizeof(T2), nameof(c2));
        SpawnComponent* components = stackalloc SpawnComponent[2];
        fixed (T1* data1 = c1)
        fixed (T2* data2 = c2)
        {
            components[0] = SpawnPart(ComponentType<T1>.RequireId(), stride1, data1);
            components[1] = SpawnPart(ComponentType<T2>.RequireId(), stride2, data2);
            return SpawnNative(entities, components, 2, options, parent);
        }
    }

    /// <summary>
    /// Spawn&lt;T1&gt; with three components, added in argument order.
    /// An invalid LocalTransform throws ArgumentException before any entity is created.
    /// </summary>
    public static unsafe int Spawn<T1, T2, T3>(
        Span<Entity> entities,
        ReadOnlySpan<T1> c1,
        ReadOnlySpan<T2> c2,
        ReadOnlySpan<T3> c3,
        SpawnOptions options = SpawnOptions.None,
        Entity parent = default)
        where T1 : unmanaged
        where T2 : unmanaged
        where T3 : unmanaged
    {
        if (!CheckSpawnCount(entities))
        {
            return 0;
        }
        uint stride1 = SpawnStride(c1.Length, entities.Length, sizeof(T1), nameof(c1));
        uint stride2 = SpawnStride(c2.Length, entities.Length, sizeof(T2), nameof(c2));
        uint stride3 = SpawnStride(c3.Length, entities.Length, sizeof(T3), nameof(c3));
        SpawnComponent* components = stackalloc SpawnComponent[3];
        fixed (T1* data1 = c1)
        fixed (T2* data2 = c2)
        fixed (T3* data3 = c3)
        {
            components[0] = SpawnPart(ComponentType<T1>.RequireId(), stride1, data1);
            components[1] = SpawnPart(ComponentType<T2>.RequireId(), stride2, data2);
            components[2] = SpawnPart(ComponentType<T3>.RequireId(), stride3, data3);
            return SpawnNative(entities, components, 3, options, parent);
        }
    }

    /// <summary>
    /// Spawn&lt;T1&gt; with four components, added in argument order.
    /// An invalid LocalTransform throws ArgumentException before any entity is created.
    /// </summary>
    public static unsafe int Spawn<T1, T2, T3, T4>(
        Span<Entity> entities,
        ReadOnlySpan<T1> c1,
        ReadOnlySpan<T2> c2,
        ReadOnlySpan<T3> c3,
        ReadOnlySpan<T4> c4,
        SpawnOptions options = SpawnOptions.None,
        Entity parent = default)
        where T1 : unmanaged
        where T2 : unmanaged
        where T3 : unmanaged
        where T4 : unmanaged
    {
        if (!CheckSpawnCount(entities))
        {
            return 0;
        }
        uint stride1 = SpawnStride(c1.Length, entities.Length, sizeof(T1), nameof(c1));
        uint stride2 = SpawnStride(c2.Length, entities.Length, sizeof(T2), nameof(c2));
        uint stride3 = SpawnStride(c3.Length, entities.Length, sizeof(T3), nameof(c3));
        uint stride4 = SpawnStride(c4.Length, entities.Length, sizeof(T4), nameof(c4));
        SpawnComponent* components = stackalloc SpawnComponent[4];
        fixed (T1* data1 = c1)
        fixed (T2* data2 = c2)
        fixed (T3* data3 = c3)
        fixed (T4* data4 = c4)
        {
            components[0] = SpawnPart(ComponentType<T1>.RequireId(), stride1, data1);
            components[1] = SpawnPart(ComponentType<T2>.RequireId(), stride2, data2);
            components[2] = SpawnPart(ComponentType<T3>.RequireId(), stride3, data3);
            components[3] = SpawnPart(ComponentType<T4>.RequireId(), stride4, data4);
            return SpawnNative(entities, components, 4, options, parent);
        }
    }

    /// <summary>
    /// False for an empty 'entities' (nothing to spawn); throws above MaxSpawnCount. One call stays atomic, so a
    /// larger request is never split.
    /// </summary>
    private static bool CheckSpawnCount(Span<Entity> entities)
    {
        if (entities.Length > MaxSpawnCount)
        {
            throw new ArgumentOutOfRangeException(
                nameof(entities), entities.Length, "Entity.Spawn creates at most MaxSpawnCount entities per call");
        }
        return entities.Length > 0;
    }

    /// <summary>
    /// The native stride of a component span: 0 for one value every entity gets, the element size for one value
    /// per entity; throws ArgumentException for any other length.
    /// </summary>
    private static uint SpawnStride(int valueCount, int entityCount, int elementSize, string parameter)
    {
        if (valueCount == 1)
        {
            return 0;
        }
        if (valueCount == entityCount)
        {
            return (uint)elementSize;
        }
        throw new ArgumentException(
            "a component span holds one value for every entity or one value per entity", parameter);
    }

    private static unsafe SpawnComponent SpawnPart(uint typeId, uint stride, void* data)
    {
        SpawnComponent part = default;
        part.TypeId = typeId;
        part.Stride = stride;
        part.Data = data;
        return part;
    }

    private static unsafe int SpawnNative(
        Span<Entity> entities,
        SpawnComponent* components,
        int componentCount,
        SpawnOptions options,
        Entity parent)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->EntitySpawn, NativeFunction.EntitySpawn);
        SpawnDesc desc = default;
        desc.Components = components;
        desc.ComponentCount = componentCount;
        desc.Count = entities.Length;
        desc.Parent = parent.Id;
        desc.Flags = (uint)options;
        fixed (Entity* pinned = entities)
        {
            int status = api->EntitySpawn(&desc, (ulong*)pinned);
            NativeCheck.ThrowIfFailed(status, NativeFunction.EntitySpawn);
            ReservedWrites.NoteCreated(entities.Slice(0, status));
            return status;
        }
    }
}
