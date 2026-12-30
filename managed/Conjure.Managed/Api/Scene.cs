using System;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Load and unload levels and check which ones are ready. Requests take effect at the start of a later frame.
/// A scene can take several frames to arrive. IsLoaded and IsLoadPending both return false for an unknown path.
/// </summary>
public static unsafe class Scene
{
    /// <summary>
    /// Keeps a root and its children alive when their scene unloads or another level replaces it.
    /// Reloading a level can create a second copy of a kept object. Pass false to clear the mark.
    /// If the original scene has gone, the next replacement removes the object. Parenting the root
    /// also clears the mark. Mark a live root before a scene change. You can clear the mark on
    /// any live object, including during OnDestroy, when the change applies to the next unload.
    /// While an object survives, call Release for assets your scripts loaded and no longer use.
    /// </summary>
    public static void Keep(Entity root, bool keep = true)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneKeep, NativeFunction.SceneKeep);
        NativeCheck.ThrowIfFailed(api->SceneKeep(root.Id, keep ? 1 : 0), NativeFunction.SceneKeep);
    }

    /// <summary>
    /// Requests a scene by asset path. An unknown path throws KeyNotFoundException straight away.
    /// The new scene replaces the loaded scenes at the start of a later frame once ready.
    /// Pass additive: true to keep the other scenes. If the file fails to load, the current level stays
    /// and Conjure logs the error. For a new level, check IsLoaded before fading in.
    /// IsLoadPending turns false on failure too.
    /// </summary>
    public static void Load(string path, bool additive = false)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneRequestLoad, NativeFunction.SceneRequestLoad);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            NativeCheck.ThrowIfFailed(api->SceneRequestLoad(pinned, encoded.Length, additive ? 1 : 0), NativeFunction.SceneRequestLoad);
        }
    }

    /// <summary>
    /// Requests a scene by asset reference. An empty reference throws ArgumentException straight away.
    /// The new scene replaces the loaded scenes at the start of a later frame once ready.
    /// Pass additive: true to keep the other scenes. If the file fails to load, the current level stays
    /// and Conjure logs the error. IsLoadPending turns false on failure too.
    /// </summary>
    public static void Load(AssetRef<SceneAsset> scene, bool additive = false)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneRequestLoadAsset, NativeFunction.SceneRequestLoadAsset);
        UuidData id = scene.Id;
        NativeCheck.ThrowIfFailed(api->SceneRequestLoadAsset(&id, additive ? 1 : 0), NativeFunction.SceneRequestLoadAsset);
    }

    /// <summary>
    /// Requests the unload of a loaded scene (KeyNotFoundException for an unknown path).
    /// </summary>
    public static void Unload(string path)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneRequestUnload, NativeFunction.SceneRequestUnload);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            NativeCheck.ThrowIfFailed(api->SceneRequestUnload(pinned, encoded.Length), NativeFunction.SceneRequestUnload);
        }
    }

    /// <summary>
    /// True when the scene at 'path' is loaded.
    /// </summary>
    public static bool IsLoaded(string path)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneIsLoaded, NativeFunction.SceneIsLoaded);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            return api->SceneIsLoaded(pinned, encoded.Length) > 0;
        }
    }

    /// <summary>
    /// True while a load of the scene at 'path' is requested but not applied.
    /// </summary>
    public static bool IsLoadPending(string path)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneIsLoadPending, NativeFunction.SceneIsLoadPending);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            return api->SceneIsLoadPending(pinned, encoded.Length) > 0;
        }
    }

    /// <summary>
    /// The path of the active scene, Unity's meaning: the first loaded scene. That is the scene of the last
    /// non-additive load (it retires earlier scene records), or the oldest one when every load was additive.
    /// Additive loads never change it; when it is unloaded the oldest remaining scene takes over. "" when no
    /// scene is loaded; the uuid text for a scene no asset database names.
    /// </summary>
    public static string ActivePath
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->SceneActivePath, NativeFunction.SceneActivePath);
            string path = Utf8Marshal.ReadNeeded(0, static (int state, byte* buffer, int capacity) =>
            {
                return NativeBridge.Api->SceneActivePath(buffer, capacity);
            }, out int status);
            NativeCheck.ThrowIfFailed(status, NativeFunction.SceneActivePath);
            return path;
        }
    }

    /// <summary>
    /// The number of loaded scenes.
    /// </summary>
    public static int LoadedCount
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->SceneLoadedCount, NativeFunction.SceneLoadedCount);
            int status = api->SceneLoadedCount();
            NativeCheck.ThrowIfFailed(status, NativeFunction.SceneLoadedCount);
            return status;
        }
    }

    /// <summary>
    /// The asset path of the loaded scene at 'index' (ArgumentException beyond LoadedCount).
    /// </summary>
    public static string LoadedPath(int index)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneLoadedPath, NativeFunction.SceneLoadedPath);
        string path = Utf8Marshal.ReadNeeded(index, static (int state, byte* buffer, int capacity) =>
        {
            return NativeBridge.Api->SceneLoadedPath(state, buffer, capacity);
        }, out int status);
        NativeCheck.ThrowIfFailed(status, NativeFunction.SceneLoadedPath);
        return path;
    }

    /// <summary>
    /// The number of live entities in the world every loaded scene shares (not only the active scene's).
    /// </summary>
    public static int EntityCount
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->SceneEntityCount, NativeFunction.SceneEntityCount);
            int status = api->SceneEntityCount();
            NativeCheck.ThrowIfFailed(status, NativeFunction.SceneEntityCount);
            return status;
        }
    }

    /// <summary>
    /// A counter that changes with every hierarchy edit; equal values mean an unchanged structure.
    /// </summary>
    public static ulong StructureVersion
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->SceneStructureVersion, NativeFunction.SceneStructureVersion);
            return api->SceneStructureVersion();
        }
    }

    /// <summary>
    /// Copies up to 'roots.Length' root entities in order and returns the total number of roots.
    /// </summary>
    public static int GetRoots(Span<Entity> roots)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneRoots, NativeFunction.SceneRoots);
        fixed (Entity* pinned = roots)
        {
            int status = api->SceneRoots((ulong*)pinned, roots.Length);
            NativeCheck.ThrowIfFailed(status, NativeFunction.SceneRoots);
            return status;
        }
    }
}
