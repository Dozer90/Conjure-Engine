using System;
using System.Numerics;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// A game UI instance: the packed 64-bit handle (index | generation &lt;&lt; 32) and nothing else. The generated
/// facades read and write its members through it, passing their contract hash, so a facade older than a reloaded
/// document fails with UiContractMismatchException instead of reaching the wrong member. Writes are staged and
/// published at the start of SYNC; reads see this frame's earlier writes. IsAlive and Matches never throw; every
/// getter and setter throws UiInstanceNotAliveException for a dead instance and UiReadOnlyException for a write to a
/// member only the UI writes. Main thread only.
/// </summary>
public readonly struct UiInstance : IEquatable<UiInstance>
{
    private readonly ulong _handle;

    internal UiInstance(ulong handle)
    {
        _handle = handle;
    }

    /// <summary>
    /// The packed handle native code knows the instance by.
    /// </summary>
    internal ulong Handle => _handle;

    /// <summary>
    /// True when the instance exists. One native call; false, never an exception, when it cannot be answered (no
    /// UI runtime, or a call off the main thread).
    /// </summary>
    public unsafe bool IsAlive
    {
        get
        {
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->UiIsAlive, NativeFunction.UiIsAlive);
            return api->UiIsAlive(_handle) > 0;
        }
    }

    /// <summary>
    /// True while the instance is alive and its contract hash is 'contractHash'. One native call; false, never an
    /// exception, for a dead instance or when it cannot be answered (no UI runtime, or a call off the main thread).
    /// </summary>
    public unsafe bool Matches(ulong contractHash)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiMatches, NativeFunction.UiMatches);
        return api->UiMatches(_handle, contractHash) > 0;
    }

    /// <summary>
    /// The BOOL member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe bool GetBoolean(ulong contractHash, int member)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiGetBool, NativeFunction.UiGetBool);
        int status = api->UiGetBool(_handle, contractHash, member);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetBool);
        return status != 0;
    }

    /// <summary>
    /// Stages 'value' for the BOOL member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe void SetBoolean(ulong contractHash, int member, bool value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetBool, NativeFunction.UiSetBool);
        int status = api->UiSetBool(_handle, contractHash, member, value ? 1 : 0);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetBool);
    }

    /// <summary>
    /// The INT member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe int GetInt32(ulong contractHash, int member)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiGetI32, NativeFunction.UiGetI32);
        int value = 0;
        int status = api->UiGetI32(_handle, contractHash, member, &value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetI32);
        return value;
    }

    /// <summary>
    /// Stages 'value' for the INT member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe void SetInt32(ulong contractHash, int member, int value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetI32, NativeFunction.UiSetI32);
        int status = api->UiSetI32(_handle, contractHash, member, value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetI32);
    }

    /// <summary>
    /// The FLOAT member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe float GetSingle(ulong contractHash, int member)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiGetF32, NativeFunction.UiGetF32);
        float value = 0.0f;
        int status = api->UiGetF32(_handle, contractHash, member, &value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetF32);
        return value;
    }

    /// <summary>
    /// Stages 'value' for the FLOAT member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe void SetSingle(ulong contractHash, int member, float value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetF32, NativeFunction.UiSetF32);
        int status = api->UiSetF32(_handle, contractHash, member, value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetF32);
    }

    /// <summary>
    /// The COLOUR member at index 'member' of the contract 'contractHash', in linear RGBA.
    /// </summary>
    public unsafe Color GetColor(ulong contractHash, int member)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiGetColour, NativeFunction.UiGetColour);
        Vector4 value = default;
        int status = api->UiGetColour(_handle, contractHash, member, &value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetColour);
        return new Color(value.X, value.Y, value.Z, value.W);
    }

    /// <summary>
    /// Stages 'value' (linear RGBA) for the COLOUR member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe void SetColor(ulong contractHash, int member, Color value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetColour, NativeFunction.UiSetColour);
        Vector4 native = new Vector4(value.R, value.G, value.B, value.A);
        int status = api->UiSetColour(_handle, contractHash, member, &native);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetColour);
    }

    /// <summary>
    /// The STRING member at index 'member' of the contract 'contractHash'. Allocates the string.
    /// </summary>
    public unsafe string GetString(ulong contractHash, int member)
    {
        NativeBridge.Require(NativeBridge.RequireApi()->UiGetString, NativeFunction.UiGetString);
        StringRead read = new StringRead(_handle, contractHash, member);
        string text = Utf8Marshal.ReadNeeded(read, static (StringRead state, byte* buffer, int capacity) =>
        {
            NativeApi* api = NativeBridge.Api;
            return api->UiGetString(state.Handle, state.ContractHash, state.Member, buffer, capacity);
        }, out int status);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetString);
        return text;
    }

    /// <summary>
    /// Stages 'value' ("" for null) for the STRING member at index 'member' of the contract 'contractHash'. A value
    /// over 64 KiB of UTF-8 throws ArgumentException.
    /// </summary>
    public unsafe void SetString(ulong contractHash, int member, string? value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetString, NativeFunction.UiSetString);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded utf8 = Utf8Marshal.Encode(value, scratch);
        int status;
        fixed (byte* bytes = utf8.Bytes)
        {
            status = api->UiSetString(_handle, contractHash, member, bytes, utf8.Length);
        }
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetString);
    }

    /// <summary>
    /// The ASSET member at index 'member' of the contract 'contractHash'; AssetId.Null when it names none.
    /// </summary>
    public unsafe AssetId GetAsset(ulong contractHash, int member)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiGetAsset, NativeFunction.UiGetAsset);
        UuidData value = default;
        int status = api->UiGetAsset(_handle, contractHash, member, &value);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiGetAsset);
        return value;
    }

    /// <summary>
    /// Stages 'value' for the ASSET member at index 'member' of the contract 'contractHash'.
    /// </summary>
    public unsafe void SetAsset(ulong contractHash, int member, AssetId value)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSetAsset, NativeFunction.UiSetAsset);
        UuidData native = value;
        int status = api->UiSetAsset(_handle, contractHash, member, &native);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSetAsset);
    }

    /// <summary>
    /// The instance registered under the UTF-8 'name' in the game context, or the default instance (handle 0) when
    /// there is none.
    /// </summary>
    internal static unsafe UiInstance FindRegistered(ReadOnlySpan<byte> name)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiFindRegistered, NativeFunction.UiFindRegistered);
        fixed (byte* bytes = name)
        {
            return new UiInstance(api->UiFindRegistered(bytes, name.Length));
        }
    }

    /// <summary>
    /// Subscribes the handler in the managed slot 'managedSlot' (of generation 'managedGeneration') to the event or
    /// Changed member at index 'member' of the contract 'contractHash'; returns the native subscription handle.
    /// </summary>
    internal unsafe ulong Subscribe(ulong contractHash, int member, uint managedSlot, uint managedGeneration)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiSubscribe, NativeFunction.UiSubscribe);
        ulong subscription = 0;
        int status = api->UiSubscribe(_handle, contractHash, member, managedSlot, managedGeneration, &subscription);
        NativeCheck.ThrowIfFailed(status, NativeFunction.UiSubscribe);
        return subscription;
    }

    /// <summary>
    /// Ends the native subscription 'subscription'; one that is already gone is no error.
    /// </summary>
    internal static unsafe void Unsubscribe(ulong subscription)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiUnsubscribe, NativeFunction.UiUnsubscribe);
        NativeCheck.ThrowIfFailed(api->UiUnsubscribe(subscription), NativeFunction.UiUnsubscribe);
    }

    /// <summary>
    /// Presents this instance as the game context's screen at the next publication.
    /// </summary>
    internal unsafe void ShowScreen()
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->UiShowScreen, NativeFunction.UiShowScreen);
        NativeCheck.ThrowIfFailed(api->UiShowScreen(_handle), NativeFunction.UiShowScreen);
    }

    public bool Equals(UiInstance other) => _handle == other._handle;

    public override bool Equals(object? obj) => obj is UiInstance other && Equals(other);

    public override int GetHashCode() => _handle.GetHashCode();

    public override string ToString() => $"UiInstance(0x{_handle:X16})";

    /// <summary>
    /// True when both name the same instance.
    /// </summary>
    public static bool operator ==(UiInstance left, UiInstance right) => left.Equals(right);

    /// <summary>
    /// True when the two name different instances.
    /// </summary>
    public static bool operator !=(UiInstance left, UiInstance right) => !left.Equals(right);

    // The needed-length protocol's state, passed to a static lambda so a read allocates only its string.
    private readonly struct StringRead
    {
        public readonly ulong Handle;
        public readonly ulong ContractHash;
        public readonly int Member;

        public StringRead(ulong handle, ulong contractHash, int member)
        {
            Handle = handle;
            ContractHash = contractHash;
            Member = member;
        }
    }
}
