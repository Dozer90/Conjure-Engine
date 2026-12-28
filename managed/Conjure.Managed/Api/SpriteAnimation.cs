using System;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// Plays the named clips on an entity's sprite sheet. Each object has its own playback position.
/// Calls on an object created inside a component query take effect in order when the query closes.
/// To start an effect again, use <c>Play(clip, restart: true)</c>. Removing and adding the component
/// in the same query can keep its playback position.
/// </summary>
public readonly struct SpriteAnimation
{
    /// <summary>The object with the Sprite and Sprite Animation components.</summary>
    public readonly Entity Entity;

    /// <summary>Controls the animation on the given object.</summary>
    public SpriteAnimation(Entity entity)
    {
        Entity = entity;
    }

    /// <summary>
    /// True while a clip is playing, paused, or waiting for its first update or picture.
    /// Returns false after a missing clip or picture is detected, or for a missing object or animation.
    /// </summary>
    public unsafe bool IsPlaying
    {
        get
        {
            if (ComponentType<SpriteAnimationData>.Id == 0 || !Entity.TryGetComponent(out SpriteAnimationData _))
            {
                return false;
            }
            NativeApi* api = NativeBridge.RequireApi();
            NativeBridge.Require(api->SpriteAnimationIsPlaying, NativeFunction.SpriteAnimationIsPlaying);
            return api->SpriteAnimationIsPlaying(Entity.Id) > 0;
        }
    }

    /// <summary>
    /// Plays the named clip. An active clip continues unless restart is true. An empty name or a clip
    /// missing from a loaded sheet throws ArgumentException without switching clips. If the texture is
    /// still loading, the name is checked when it arrives.
    /// </summary>
    public unsafe void Play(string name, bool restart = false)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(name);
        if (ReservedWrites.TryDefer(Entity, (this, name, restart), static s => s.Item1.Play(s.Item2, s.Item3)))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SpriteAnimationPlay, NativeFunction.SpriteAnimationPlay);
        Span<byte> scratch = stackalloc byte[Utf8Marshal.ScratchSize];
        Utf8Encoded encoded = Utf8Marshal.Encode(name, scratch);
        int result;
        fixed (byte* pinned = encoded.Bytes)
        {
            result = api->SpriteAnimationPlay(Entity.Id, pinned, encoded.Length, restart ? 1 : 0);
        }
        try
        {
            NativeCheck.ThrowIfFailed(result, NativeFunction.SpriteAnimationPlay);
        }
        catch (ArgumentException error)
        {
            throw new ArgumentException($"Clip '{name}': {error.Message}", nameof(name), error);
        }
    }

    /// <summary>
    /// Returns to the still frame. A call during OnUpdate takes effect in the same frame, after scripts run.
    /// A later Play starts the clip from the beginning.
    /// </summary>
    public unsafe void Stop()
    {
        if (ReservedWrites.TryDefer(Entity, this, static animation => animation.Stop()))
        {
            return;
        }
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SpriteAnimationStop, NativeFunction.SpriteAnimationStop);
        NativeCheck.ThrowIfFailed(api->SpriteAnimationStop(Entity.Id), NativeFunction.SpriteAnimationStop);
    }
}
