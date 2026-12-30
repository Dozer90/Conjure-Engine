using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Conjure.Interop;

/// <summary>
/// Kind of a serialised script field (conjure::scripting::script_field_kind).
/// </summary>
public enum ScriptFieldKind : byte
{
    Bool,
    Int32,
    Int64,
    Float,
    Double,
    String,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    Color,
    Entity,
    Asset,
    Enum,
    List,
    Count,
}

/// <summary>
/// The script phases the engine runs each frame, in order; Time.CurrentPhase names the one running (Count outside
/// them).
/// </summary>
public enum ScriptPhase : byte
{
    FixedUpdate,
    Update,
    LateUpdate,
    Count,
}

/// <summary>
/// Bit index of the callback mask and index of the fault counters (conjure::scripting::script_callback). Later
/// callbacks are appended, so the older ones keep their bits: Reload (OnReload), then CollisionStay
/// (OnCollisionStay), Enable (OnEnable) and Disable (OnDisable). Count stays within the 16-bit mask.
/// </summary>
public enum ScriptCallback : byte
{
    Create,
    Start,
    FixedUpdate,
    Update,
    LateUpdate,
    Destroy,
    CollisionEnter,
    CollisionExit,
    TriggerEnter,
    TriggerExit,
    Reload,
    CollisionStay,
    Enable,
    Disable,
    /// <summary>Fault bit for main-thread After and Every callbacks.</summary>
    Timer,
    TriggerStay,
    Count,
}

/// <summary>
/// conjure_collision_record::kind (conjure::scripting::collision_kind). CollisionStay is appended, so the older
/// kinds keep their values.
/// </summary>
public enum CollisionKind : byte
{
    CollisionEnter,
    CollisionExit,
    TriggerEnter,
    TriggerExit,
    CollisionStay,
    TriggerStay,
}

/// <summary>
/// conjure_cast_shape: the shape a ShapeQuery sweeps (internal to the Physics casts).
/// </summary>
public enum CastShape : byte
{
    Sphere,
    Box,
    Capsule,
}

// The native record conjure_uuid: the two halves of a core::uuid; 16 bytes.
/// <summary>
/// A 128-bit id as the engine passes it: its two halves, most significant first. Asset, scene and entity ids travel in
/// it; AssetId converts to and from it.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct UuidData : System.IEquatable<UuidData>
{
    public readonly ulong High;
    public readonly ulong Low;

    public UuidData(ulong high, ulong low)
    {
        High = high;
        Low = low;
    }

    public bool IsNull => High == 0 && Low == 0;

    public bool Equals(UuidData other) => High == other.High && Low == other.Low;

    public override bool Equals(object? obj) => obj is UuidData other && Equals(other);

    public override int GetHashCode() => System.HashCode.Combine(High, Low);

    public override string ToString()
    {
        // Canonical lower-case 8-4-4-4-12 form of the 128-bit value, high half first.
        string hex = High.ToString("x16") + Low.ToString("x16");
        return hex.Substring(0, 8) + "-" + hex.Substring(8, 4) + "-" + hex.Substring(12, 4) + "-" +
               hex.Substring(16, 4) + "-" + hex.Substring(20, 12);
    }

    public static bool operator ==(UuidData left, UuidData right) => left.Equals(right);

    public static bool operator !=(UuidData left, UuidData right) => !left.Equals(right);
}

/// <summary>
/// conjure_create_request (40 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct CreateRequest
{
    public const byte FlagAlreadyStarted = 1;

    /// <summary>
    /// CREATE_FLAG_ALREADY_CREATED: OnCreate already ran in the entity's lifetime (hot reload), so the new instance
    /// runs OnReload instead.
    /// </summary>
    public const byte FlagAlreadyCreated = 2;

    /// <summary>
    /// CREATE_FLAG_INACTIVE: the entity is inactive when the instance is created, so the instance starts inactive
    /// (no OnEnable, no phase, OnStart waits for its first activation).
    /// </summary>
    public const byte FlagInactive = 4;

    public ulong Entity;
    public ulong ClassHash;
    public byte* Fields;
    public int FieldsSize;
    public byte Flags;
    public int OutSlot;
}

/// <summary>
/// conjure_collision_record (56 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct CollisionRecord
{
    public int Slot;
    public ulong Other;
    public Vector3 Point;
    public Vector3 Normal;
    public float Impulse;
    public byte Kind;
    /// <summary>Number of completed physics steps including the step that produced this contact.</summary>
    public ulong StepEnd;
}

/// <summary>
/// conjure_ui_event_record (48 bytes): one delivery of a game UI event to one subscription. Status holds a
/// UiEventStatus.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct UiEventRecord
{
    public ulong Instance;
    public uint Context;
    public uint Member;
    public uint Subscription;
    public uint SubscriptionGeneration;
    public uint PayloadOffset;
    public uint PayloadSize;
    public uint CallId;
    public byte Player;
    public byte Method;
    public byte Status;
    public fixed byte Reserved[9];
}

/// <summary>
/// conjure_ui_event_status: PENDING and RELEASED are written by native, the other values by the dispatcher.
/// </summary>
internal enum UiEventStatus : byte
{
    Pending,
    Delivered,
    Faulted,
    Disabled,
    TargetGone,
    Released,
}

/// <summary>
/// conjure_script_class_desc (24 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ScriptClassDesc
{
    public ulong Hash;
    public byte* FullName;
    public int NameLength;
    public ushort CallbackMask;
    public ushort FieldCount;
}

/// <summary>
/// conjure_script_field_desc (56 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ScriptFieldDesc
{
    public ulong Hash;
    public byte* Name;
    public int NameLength;
    public byte Kind;
    public byte ElementKind;
    public byte* DefaultJson;
    public int DefaultLength;
    public byte* MetaJson;
    public int MetaLength;
}

/// <summary>
/// conjure_managed_component_desc (56 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ManagedComponentDesc
{
    public ulong NameHash;
    public byte* FullName;
    public int NameLength;
    public uint Size;
    public uint Alignment;
    public ulong LayoutHash;
    public byte* SchemaJson;
    public int SchemaLength;
}

/// <summary>
/// conjure_chunk_view (80 bytes): the entity column and up to eight component columns of one chunk.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ChunkViewData
{
    public ulong* Entities;
    public fixed ulong Columns[8];
    public int Count;
}

/// <summary>
/// conjure_query_scope (16 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct QueryScope
{
    public uint ScopeId;
    public int ChunkCount;
    public ChunkViewData* Chunks;
}

/// <summary>
/// conjure_ray_query (48 bytes); Flags is a set of the conjure_query_flags bits (QueryFlags).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct RayQuery
{
    public Vector3 Origin;
    public Vector3 Direction;
    public float MaxDistance;
    public uint LayerMask;
    public ulong IgnoreEntity;
    public uint Flags;
    public uint Pad;
}

/// <summary>
/// conjure_shape_query (88 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct ShapeQuery
{
    public RayQuery Ray;
    public byte Shape;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
    public Vector3 HalfExtents;
    public float Radius;
    public Quaternion Rotation;
    public uint PadTail;
}

/// <summary>
/// conjure_raycast_hit (56 bytes). Part owns the collider. Conjure.RaycastHit has the same layout.
/// </summary>
[StructLayout(LayoutKind.Sequential, Size = 56)]
public struct RaycastHit
{
    public ulong Entity;
    public Vector3 Point;
    public Vector3 Normal;
    public float Distance;
    public int Layer;
    public byte IsTrigger;
    public ulong Part;
}

[StructLayout(LayoutKind.Sequential)]
public struct AssetInfo
{
    public byte State;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
    public uint Version;
    public ulong TypeId;
}

[StructLayout(LayoutKind.Sequential)]
public struct ModuleRecord
{
    public uint VersionMajor;
    public uint VersionMinor;
    public uint VersionPatch;
    public byte State;
    public byte Kind;
    public byte Pad0;
    public byte Pad1;
    public uint FeatureFlags;
}

/// <summary>
/// conjure_frame_stats_block (88 bytes).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct FrameStatsBlock
{
    public float FrameMs;
    public fixed float PhaseMs[10];
    public float SubmitMs;
    public uint FixedSteps;
    public uint JobsExecuted;
    public ulong FrameMemoryHighWater;
    public ulong ManagedAllocatedBytes;
    public ulong ManagedHeapBytes;
    public uint ManagedCollections;
    public uint ManagedFullCollections;
}

/// <summary>
/// conjure_spawn_component (16 bytes): one component of an entity_spawn request. Stride 0 broadcasts the one
/// value at Data; a null Data takes the registered default value.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct SpawnComponent
{
    public uint TypeId;
    public uint Stride;
    public void* Data;
}

/// <summary>
/// conjure_spawn_desc (32 bytes): an entity_spawn request; Flags is a set of the conjure_spawn_flags bits.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct SpawnDesc
{
    public SpawnComponent* Components;
    public int ComponentCount;
    public int Count;
    public ulong Parent;
    public uint Flags;
    public uint Pad;
}

/// <summary>
/// conjure_managed_memory (24 bytes): what the managed table's SampleMemory reports to native.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct ManagedMemory
{
    public ulong ThreadAllocatedBytes;
    public ulong HeapBytes;
    public uint Gen0Collections;
    public uint Gen2Collections;
}

/// <summary>
/// Expected sizes of the records above; checked once by NativeBridge.Initialize. The native records' members are part
/// of NativeApi.ExpectedLayoutHash, which catches a stale build of this assembly; a mirror here that drifts within one
/// build is caught only by this size check and the native field offset test.
/// </summary>
internal static class RecordSizes
{
    public static unsafe bool AllMatch(out string mismatch)
    {
        mismatch = "";
        if (sizeof(TransformData) != 40) { mismatch = "TransformData"; return false; }
        if (sizeof(UuidData) != 16) { mismatch = "UuidData"; return false; }
        if (sizeof(CreateRequest) != 40) { mismatch = "CreateRequest"; return false; }
        if (sizeof(CollisionRecord) != 56) { mismatch = "CollisionRecord"; return false; }
        if ((int)Marshal.OffsetOf<CollisionRecord>(nameof(CollisionRecord.StepEnd)) != 48)
        {
            mismatch = "CollisionRecord.StepEnd";
            return false;
        }
        if (sizeof(UiEventRecord) != 48) { mismatch = "UiEventRecord"; return false; }
        if ((int)Marshal.OffsetOf<UiEventRecord>(nameof(UiEventRecord.Status)) != 38)
        {
            mismatch = "UiEventRecord.Status";
            return false;
        }
        if (sizeof(ScriptClassDesc) != 24) { mismatch = "ScriptClassDesc"; return false; }
        if (sizeof(ScriptFieldDesc) != 56) { mismatch = "ScriptFieldDesc"; return false; }
        if (sizeof(ManagedComponentDesc) != 56) { mismatch = "ManagedComponentDesc"; return false; }
        if (sizeof(ChunkViewData) != 80) { mismatch = "ChunkViewData"; return false; }
        if (sizeof(QueryScope) != 16) { mismatch = "QueryScope"; return false; }
        if (sizeof(RayQuery) != 48) { mismatch = "RayQuery"; return false; }
        if (sizeof(ShapeQuery) != 88) { mismatch = "ShapeQuery"; return false; }
        if (sizeof(RaycastHit) != 56) { mismatch = "RaycastHit"; return false; }
        if (sizeof(Conjure.RaycastHit) != 56) { mismatch = "Conjure.RaycastHit"; return false; }
        if (sizeof(AssetInfo) != 16) { mismatch = "AssetInfo"; return false; }
        if (sizeof(ModuleRecord) != 20) { mismatch = "ModuleRecord"; return false; }
        if (sizeof(FrameStatsBlock) != 88) { mismatch = "FrameStatsBlock"; return false; }
        if (sizeof(SpawnComponent) != 16) { mismatch = "SpawnComponent"; return false; }
        if (sizeof(SpawnDesc) != 32) { mismatch = "SpawnDesc"; return false; }
        if (sizeof(ManagedMemory) != 24) { mismatch = "ManagedMemory"; return false; }
        // conjure_anti_aliasing has no record of its own here: Conjure.AntiAliasingSettings mirrors it.
        if (sizeof(Conjure.AntiAliasingSettings) != 12) { mismatch = "Conjure.AntiAliasingSettings"; return false; }
        if (sizeof(GamepadState) != 40) { mismatch = "GamepadState"; return false; }
        if (sizeof(InputBlock) != FrameBlock.ExpectedInputSize) { mismatch = "InputBlock"; return false; }
        if (sizeof(FrameBlock) != FrameBlock.ExpectedSize) { mismatch = "FrameBlock"; return false; }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.FrameIndex)) != FrameBlock.ExpectedFrameIndexOffset)
        {
            mismatch = "FrameBlock.FrameIndex";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.Input)) != FrameBlock.ExpectedInputOffset)
        {
            mismatch = "FrameBlock.Input";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.ScreenWidth)) != FrameBlock.ExpectedScreenWidthOffset)
        {
            mismatch = "FrameBlock.ScreenWidth";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.UiScale)) != FrameBlock.ExpectedUiScaleOffset)
        {
            mismatch = "FrameBlock.UiScale";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.WindowState)) != FrameBlock.ExpectedWindowStateOffset)
        {
            mismatch = "FrameBlock.WindowState";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.UiCapture)) != FrameBlock.ExpectedUiCaptureOffset)
        {
            mismatch = "FrameBlock.UiCapture";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.UnscaledDeltaTime))
            != FrameBlock.ExpectedUnscaledDeltaTimeOffset)
        {
            mismatch = "FrameBlock.UnscaledDeltaTime";
            return false;
        }
        if ((int)Marshal.OffsetOf<FrameBlock>(nameof(FrameBlock.PendingTimeScale))
            != FrameBlock.ExpectedPendingTimeScaleOffset)
        {
            mismatch = "FrameBlock.PendingTimeScale";
            return false;
        }
        return true;
    }
}
