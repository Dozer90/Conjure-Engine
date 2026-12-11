using System;
using Conjure.Interop;

namespace Conjure;

// Mirrors modules::module_state.
/// <summary>
/// Where a module is in its life. Discovered: its manifest was accepted. Skipped: the manifest excludes this
/// platform, so it never loads (not an error). Resolved: in the load order, about to load. Loaded: running.
/// Failed: the last load attempt failed; it may be tried again. Unloaded: it was loaded and may load again.
/// Faulted: an unload went wrong half-way; the module stays in memory and nothing else works.
/// </summary>
public enum ModuleState : byte
{
    Discovered,
    Skipped,
    Resolved,
    Loaded,
    Failed,
    Unloaded,
    Faulted,
}

// Mirrors modules::module_kind.
/// <summary>
/// What a module is: Engine, a built-in engine library; Plugin, any other module that is not the game; Game, the
/// project's own module, always loaded last.
/// </summary>
public enum ModuleKind : byte
{
    Engine,
    Plugin,
    Game,
}

/// <summary>
/// One module of the registry as the modules_* entries report it.
/// </summary>
public readonly struct ModuleInfo
{
    public ModuleInfo(string name, Version version, ModuleState state, ModuleKind kind, uint featureFlags)
    {
        Name = name;
        Version = version;
        State = state;
        Kind = kind;
        FeatureFlags = featureFlags;
    }

    public string Name { get; }

    public Version Version { get; }

    public ModuleState State { get; }

    public ModuleKind Kind { get; }

    // The bits of modules::module_feature_flags.
    /// <summary>
    /// The manifest's required feature flags.
    /// </summary>
    public uint FeatureFlags { get; }

    public bool IsLoaded => State == ModuleState.Loaded;

    public override string ToString() => Name + " " + Version + " (" + State + ")";
}

/// <summary>
/// The read-only, index-based view of the module registry: the engine's built-in libraries, the plugins and the game
/// module. Get and Find allocate the record.
/// </summary>
public static class Modules
{
    public static unsafe class Registry
    {
        /// <summary>
        /// The number of registered modules.
        /// </summary>
        public static int Count
        {
            get
            {
                NativeApi* api = NativeBridge.RequireApi();
                NativeBridge.Require(api->ModulesCount, NativeFunction.ModulesCount);
                int status = api->ModulesCount();
                NativeCheck.ThrowIfFailed(status, NativeFunction.ModulesCount);
                return status;
            }
        }

        /// <summary>
        /// The module at 'index' (ArgumentException beyond Count).
        /// </summary>
        public static ModuleInfo Get(int index)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->ModulesInfo, NativeFunction.ModulesInfo);
            NativeBridge.Require(api->ModulesName, NativeFunction.ModulesName);
            ModuleRecord record = default;
            NativeCheck.ThrowIfFailed(api->ModulesInfo(index, &record), NativeFunction.ModulesInfo);
            string name = Utf8Marshal.ReadNeeded(index, static (int state, byte* buffer, int capacity) =>
            {
                return NativeBridge.Api->ModulesName(state, buffer, capacity);
            }, out int status);
            NativeCheck.ThrowIfFailed(status, NativeFunction.ModulesName);
            Version version = new Version((int)record.VersionMajor, (int)record.VersionMinor, (int)record.VersionPatch);
            return new ModuleInfo(name, version, (ModuleState)record.State, (ModuleKind)record.Kind, record.FeatureFlags);
        }

        /// <summary>
        /// The index of the named module, or -1.
        /// </summary>
        public static int IndexOf(string name)
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->ModulesFind, NativeFunction.ModulesFind);
            Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
            Utf8Encoded encoded = Utf8Marshal.Encode(name, scratch);
            fixed (byte* pinned = encoded.Bytes)
            {
                int status = api->ModulesFind(pinned, encoded.Length);
                if (NativeCheck.Is(status, BindingStatus.NotFound))
                {
                    return -1;
                }
                NativeCheck.ThrowIfFailed(status, NativeFunction.ModulesFind);
                return status;
            }
        }

        /// <summary>
        /// The named module, or null when unknown.
        /// </summary>
        public static ModuleInfo? Find(string name)
        {
            int index = IndexOf(name);
            return index < 0 ? null : Get(index);
        }

        /// <summary>
        /// True when the named module is registered and LOADED.
        /// </summary>
        public static bool IsLoaded(string name)
        {
            ModuleInfo? found = Find(name);
            return found.HasValue && found.Value.IsLoaded;
        }
    }
}
