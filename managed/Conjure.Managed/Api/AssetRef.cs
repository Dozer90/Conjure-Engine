using System;
using System.Runtime.InteropServices;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Untyped view of an asset reference (the field codec reads the id through it).
/// </summary>
public interface IAssetRef
{
    UuidData Id { get; }
}

// The ASSET_REF mirror of assets::asset_ref; 24 bytes (the id, then the bound slot pointer).
/// <summary>
/// A reference to an asset of type T by id: the ASSET field kind of scripts. It holds the id and a link to the loaded
/// asset, which the engine fills in when a component carrying the reference lands. T is an IAssetType tag; any other T
/// leaves the reference untyped. Residency goes through the asset_* entries: Load holds the asset for the scripts until
/// Release or an unload that leaves no objects alive. If you keep an object across levels with Scene.Keep,
/// release the assets your scripts no longer need when leaving each level.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct AssetRef<T> : IAssetRef, IEquatable<AssetRef<T>>
{
    public readonly AssetId Id;
    private readonly nint _slot;

    public AssetRef(AssetId id)
    {
        Id = id;
        _slot = 0;
    }

    public AssetRef(UuidData id)
    {
        Id = id;
        _slot = 0;
    }

    UuidData IAssetRef.Id => Id;

    /// <summary>
    /// True for a non-null id.
    /// </summary>
    public bool IsValid => !Id.IsNull;

    public bool IsNull => Id.IsNull;

    /// <summary>
    /// True once native bound the slot (the reference came out of a component).
    /// </summary>
    public bool IsBound => _slot != 0;

    /// <summary>
    /// The native asset type id of T (0 for an untyped reference).
    /// </summary>
    public static ulong TypeId => AssetTypeId<T>.Value;

    /// <summary>
    /// The slot state, or Unloaded for a null or unknown id. Failed also covers a failed reload when a
    /// code module change left the previous version incomplete. Throws ConjureNativeException on a type
    /// mismatch and NotSupportedException without an asset manager.
    /// </summary>
    public unsafe AssetState State
    {
        get
        {
            AssetInfo info = default;
            if (!TryGetInfo(&info))
            {
                return AssetState.Unloaded;
            }
            return (AssetState)info.State;
        }
    }

    /// <summary>
    /// True while a matching asset is loaded or its complete previous version remains available during
    /// reload. Returns false for a null id, an unknown asset, a different type or an asset waiting for a
    /// fresh copy after a code module removed component values. Throws NotSupportedException without an
    /// asset manager.
    /// </summary>
    public unsafe bool IsLoaded
    {
        get
        {
            // Ask for the actual type in this read. A stale reference is a normal false result here.
            AssetInfo info = default;
            if (!TryGetInfo(&info, forIsLoaded: true))
            {
                return false;
            }
            ulong expected = TypeId;
            return (expected == 0 || info.TypeId == expected)
                && (AssetState)info.State is AssetState.Loaded or AssetState.Reloading;
        }
    }

    /// <summary>
    /// The slot's reload counter, or 0 for a null or unknown id. Throws like State on a type mismatch or
    /// without an asset manager.
    /// </summary>
    public unsafe uint Version
    {
        get
        {
            AssetInfo info = default;
            return TryGetInfo(&info) ? info.Version : 0u;
        }
    }

    /// <summary>
    /// Requests an asynchronous load and holds the asset for the scripts (asset_load).
    /// </summary>
    public unsafe void Load(AssetLoadPriority priority = AssetLoadPriority.Normal)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->AssetLoad, NativeFunction.AssetLoad);
        UuidData id = Id;
        NativeCheck.ThrowIfFailed(api->AssetLoad(&id, AssetTypeId<T>.Value, (byte)priority), NativeFunction.AssetLoad);
    }

    /// <summary>
    /// Loads now, on the calling thread, and holds the asset for the scripts (asset_load_blocking).
    /// </summary>
    public unsafe void LoadBlocking()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->AssetLoadBlocking, NativeFunction.AssetLoadBlocking);
        UuidData id = Id;
        NativeCheck.ThrowIfFailed(api->AssetLoadBlocking(&id, AssetTypeId<T>.Value), NativeFunction.AssetLoadBlocking);
    }

    /// <summary>
    /// Drops the scripts' hold; true when one was held.
    /// </summary>
    public unsafe bool Release()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->AssetRelease, NativeFunction.AssetRelease);
        UuidData id = Id;
        int status = api->AssetRelease(&id);
        NativeCheck.ThrowIfFailed(status, NativeFunction.AssetRelease);
        return status > 0;
    }

    /// <summary>
    /// The asset path; "" when no source knows the id. Throws NotSupportedException where there is no asset database: a
    /// cooked or exported project has no path table and asset_path_of answers NOT_SUPPORTED. Use it for editor tooling
    /// and logging, not for gameplay logic that must run in a shipped build.
    /// </summary>
    public unsafe string Path
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->AssetPathOf, NativeFunction.AssetPathOf);
            UuidData id = Id;
            string path = Utf8Marshal.ReadNeeded(id, static (UuidData state, byte* buffer, int capacity) =>
            {
                return NativeBridge.Api->AssetPathOf(&state, buffer, capacity);
            }, out int status);
            if (status < 0 && !NativeCheck.Is(status, BindingStatus.NotFound))
            {
                NativeCheck.ThrowIfFailed(status, NativeFunction.AssetPathOf);
            }
            return path;
        }
    }

    /// <summary>
    /// The reference of the asset at 'path', or an invalid reference when no source knows it.
    /// </summary>
    public static unsafe AssetRef<T> Find(string path)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->AssetFind, NativeFunction.AssetFind);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        UuidData found = default;
        int status;
        fixed (byte* pinned = encoded.Bytes)
        {
            status = api->AssetFind(pinned, encoded.Length, &found);
        }
        if (NativeCheck.Is(status, BindingStatus.NotFound))
        {
            return default;
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.AssetFind);
        return new AssetRef<T>(found);
    }

    private unsafe bool TryGetInfo(AssetInfo* info, bool forIsLoaded = false)
    {
        if (Id.IsNull)
        {
            return false;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->AssetRefGet, NativeFunction.AssetRefGet);
        UuidData id = Id;
        int status = api->AssetRefGet(&id, forIsLoaded ? 0 : TypeId, info);
        if (status >= 0)
        {
            // Status 1 still gives State and Version, but a module change left the payload incomplete.
            return !forIsLoaded || status == 0;
        }
        if (NativeCheck.Is(status, BindingStatus.InvalidArgument) || NativeCheck.Is(status, BindingStatus.NotFound))
        {
            return false;
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.AssetRefGet);
        return false;
    }

    public bool Equals(AssetRef<T> other) => Id == other.Id;

    public override bool Equals(object? obj) => obj is AssetRef<T> other && Equals(other);

    public override int GetHashCode() => Id.GetHashCode();

    public override string ToString() => typeof(T).Name + "(" + Id + ")";

    public static bool operator ==(AssetRef<T> left, AssetRef<T> right) => left.Equals(right);

    public static bool operator !=(AssetRef<T> left, AssetRef<T> right) => !left.Equals(right);
}

/// <summary>
/// Builds AssetRef&lt;T&gt; values from a runtime type (field codec).
/// </summary>
internal static class AssetRefFactory
{
    public static object? Create(Type assetRefType, UuidData id)
    {
        if (!assetRefType.IsGenericType || assetRefType.GetGenericTypeDefinition() != typeof(AssetRef<>))
        {
            return null;
        }
        return Activator.CreateInstance(assetRefType, id);
    }
}

// Mirrors assets::asset_load_priority.
/// <summary>
/// The queue position of an asynchronous AssetRef.Load or Prefab.Load.
/// </summary>
public enum AssetLoadPriority : byte
{
    Low,
    Normal,
    High,
}
