using System;
using System.Collections.Generic;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The answer to one Scene.Load call, even when reloading the current level. Keep the answer in a script
/// that survives the change or share it with a script in the new level. Read it on the main thread.
/// </summary>
public sealed class SceneLoad
{
    private static List<SceneLoad>? _pending;
    private readonly uint _request;
    private string? _path;

    internal SceneLoad(string error)
    {
        Finish(error);
    }

    internal SceneLoad(uint request, string? path)
    {
        _request = request;
        _path = path;
        (_pending ??= new()).Add(this);
    }

    /// <summary>
    /// True on success, failure, or cancellation. A successful load has created its objects and given the
    /// active scripts waiting to start their first OnStart opportunity. Inactive scripts and streaming assets
    /// can still be waiting. The answer stays the same if the level is later unloaded.
    /// </summary>
    public bool IsDone { get; private set; }

    /// <summary>
    /// A short explanation and next step if the level failed to open or the request ended early.
    /// Null while waiting and on success. Check the log for technical details.
    /// </summary>
    public string? Error { get; private set; }

    private void Finish(string? error)
    {
        _path = null;
        Error = error;
        IsDone = true;
    }

    // Hold only the request, never its script or assembly. Drain even if the caller died with the old level.
    internal static void Publish()
    {
        if (_pending is not { Count: > 0 } pending)
        {
            return;
        }
        int waiting = 0;
        for (int index = 0; index < pending.Count; index++)
        {
            SceneLoad load = pending[index];
            load.ReadResult();
            if (!load.IsDone)
            {
                pending[waiting++] = load;
            }
        }
        pending.RemoveRange(waiting, pending.Count - waiting);
    }

    private unsafe void ReadResult()
    {
        NativeApi* api = NativeBridge.RequireApi();
        int done = 0;
        byte* buffer = stackalloc byte[Utf8Marshal.ScratchSize];
        int needed = api->SceneLoadResult(_request, &done, buffer, Utf8Marshal.ScratchSize);
        if (needed > Utf8Marshal.ScratchSize)
        {
            // A short read leaves this answer available until the entire diagnostic fits.
            byte[] bytes = new byte[needed];
            fixed (byte* large = bytes)
            {
                int length = api->SceneLoadResult(_request, &done, large, bytes.Length);
                Finish(length == needed ? Utf8Marshal.Read(large, length) : "Could not read the error. Check the log.");
            }
        }
        else if (needed < 0)
        {
            Finish("Could not check the request. Try loading the level again.");
        }
        else if (done != 0)
        {
            Finish(needed == 0 ? null : Utf8Marshal.Read(buffer, needed));
        }
    }

    internal static void EndPlay()
    {
        if (_pending == null)
        {
            return;
        }
        foreach (SceneLoad load in _pending)
        {
            string level = string.IsNullOrWhiteSpace(load._path) || Guid.TryParse(load._path, out _)
                ? "the level" : $"'{load._path}'";
            load.Finish($"Play ended before {level} was ready. Start Play and try again.");
        }
        _pending = null;
    }
}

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
    /// and Conjure logs the error. To wait before fading in, use the overload with an out parameter.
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
    /// Requests a level by path and gives you its own answer. An unknown path completes immediately with
    /// an error. Check IsDone and then Error in OnUpdate. Pass additive: true to keep other levels.
    /// </summary>
    public static void Load(string path, out SceneLoad request, bool additive = false)
    {
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(path, scratch);
        fixed (byte* pinned = encoded.Bytes)
        {
            request = Request(pinned, encoded.Length, null, additive, path);
        }
    }

    /// <summary>
    /// Requests a level by reference and gives you its own answer. An empty reference completes immediately
    /// with an error. Pass additive: true to keep other levels. A request replaced or unloaded before its
    /// answer arrives reports an error even if another copy of the same level is open.
    /// </summary>
    public static void Load(AssetRef<SceneAsset> scene, out SceneLoad request, bool additive = false)
    {
        UuidData id = scene.Id;
        request = Request(null, 0, &id, additive, null);
    }

    private static SceneLoad Request(byte* path, int length, UuidData* scene, bool additive, string? name)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SceneRequestTracked, NativeFunction.SceneRequestTracked);
        NativeBridge.Require(api->SceneLoadResult, NativeFunction.SceneLoadResult);
        uint id = 0;
        int status = api->SceneRequestTracked(path, length, scene, additive ? 1 : 0, &id);
        if (NativeCheck.Is(status, BindingStatus.SceneNotFound))
        {
            return new SceneLoad(string.IsNullOrWhiteSpace(name) || Guid.TryParse(name, out _)
                ? "Could not find the level. Choose a scene file and try again."
                : $"Could not find '{name}'. Check the path and try again.");
        }
        if (NativeCheck.Is(status, BindingStatus.InvalidArgument))
        {
            return new SceneLoad("No level selected. Choose a scene and try again.");
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.SceneRequestTracked);
        return new SceneLoad(id, name);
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
