using System.Numerics;
using System.Runtime.InteropServices;
using Conjure.Interop;

namespace Conjure.Components;

// The scene component mirrors (docs/design/15_bindings.md 2.6, 13_scene.md 2.1, R55). Field order, kinds and
// offsets restate the native structs byte for byte; ComponentType<T> verifies the layout hash at first use.
// LocalTransform stays in Api/Components/LocalTransform.cs (scripting's).

// 64 bytes.
/// <summary>
/// The entity's world matrix: its local transform combined with those of all its parents. The engine keeps it up to
/// date as transforms change; read it and leave writing it to the engine.
/// </summary>
[NativeComponent("conjure.scene.world_transform")]
[StructLayout(LayoutKind.Sequential)]
public struct WorldTransform : IComponent
{
    public Matrix4x4 Matrix;
}

// 80 bytes.
/// <summary>
/// The world poses of the two most recent fixed steps, Previous and Current, on an entity physics moves. Physics adds,
/// writes and removes it, and the engine draws the entity between the two poses so its motion looks smooth.
/// </summary>
[NativeComponent("conjure.scene.interpolated_transform")]
[StructLayout(LayoutKind.Sequential)]
public struct InterpolatedTransform : IComponent
{
    public TransformData Previous;
    public TransformData Current;
}

// 12 bytes.
/// <summary>
/// The entity's parent and its place among the parent's children (SiblingIndex). A root entity has no Parent.
/// Use Transform.SetParent to move an entity. Entity.AddComponent, SetComponent and RemoveComponent of Parent
/// keep the local transform and log a warning once per script type. The engine repairs child lists and depth
/// before drawing. A missing or dead parent, a cycle or a hierarchy that would be too deep makes the entity a root.
/// A write through a ComponentQuery span bypasses both the warning and the hierarchy repair.
/// </summary>
[NativeComponent("conjure.scene.parent")]
[StructLayout(LayoutKind.Sequential)]
public struct Parent : IComponent
{
    public EntityHandle Value;
    public uint SiblingIndex;
}

// 8 bytes.
/// <summary>
/// The entity's display name as a StringId; Entity.Name reads and sets its text.
/// </summary>
[NativeComponent("conjure.scene.name")]
[StructLayout(LayoutKind.Sequential)]
public struct Name : IComponent
{
    public StringId Value;
}

// 8 bytes.
/// <summary>
/// The entity's gameplay tag as a StringId; Entity.Tag reads and sets its text, and Entity.TagId compares it fast.
/// </summary>
[NativeComponent("conjure.scene.tag")]
[StructLayout(LayoutKind.Sequential)]
public struct Tag : IComponent
{
    public StringId Value;
}

// 1 byte.
/// <summary>
/// The entity's layer, 0..31: a grouping index for scripts and the editor. It does not decide what a camera draws;
/// layer masks do (CameraSettings.LayerMask).
/// </summary>
[NativeComponent("conjure.scene.layer")]
[StructLayout(LayoutKind.Sequential)]
public struct Layer : IComponent
{
    public byte Index;
}

// 16 bytes.
/// <summary>
/// The entity's editor identity: an id saved with the scene, so it stays the same from one load to the next, unlike the
/// Entity id. Entity.Guid reads it.
/// </summary>
[NativeComponent("conjure.scene.guid")]
[StructLayout(LayoutKind.Sequential)]
public struct EntityGuid : IComponent
{
    public AssetId Value;
}

/// <summary>
/// A tag that switches the entity off: neither it nor any entity below it is active. Entity.Enabled adds and removes
/// it.
/// </summary>
[NativeComponent("conjure.scene.disabled")]
[StructLayout(LayoutKind.Sequential)]
public struct Disabled : IComponent
{
}

/// <summary>
/// A tag on every descendant of a disabled entity. The scene adds and removes it when an ancestor's Disabled changes,
/// so scripts read it (Entity.IsActiveInHierarchy, a query exclusion) and never add or remove it themselves.
/// </summary>
[NativeComponent("conjure.scene.inactive")]
[StructLayout(LayoutKind.Sequential)]
public struct Inactive : IComponent
{
}

/// <summary>
/// A tag the engine sets after structural changes and clears when it recomputes world matrices.
/// </summary>
[NativeComponent("conjure.scene.transform_dirty")]
[StructLayout(LayoutKind.Sequential)]
public struct TransformDirty : IComponent
{
}

// 24 bytes.
/// <summary>
/// On the root of a prefab instance: the prefab asset it was made from.
/// </summary>
[NativeComponent("conjure.scene.prefab_instance")]
[StructLayout(LayoutKind.Sequential)]
public struct PrefabInstance : IComponent
{
    public AssetRef<PrefabAsset> Prefab;
}
