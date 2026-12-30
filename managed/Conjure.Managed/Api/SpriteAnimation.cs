using System;
using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;
using System.Text;
using Conjure.Components;
using Conjure.Dod;
using Conjure.Interop;

namespace Conjure;

/// <summary>
/// The pose last chosen for drawing and the clip frames entered since this listener last read it.
/// Keep one field per animation and listener, and pass it back to <see cref="SpriteAnimation.ReadFrame"/>.
/// </summary>
public struct SpriteFrame
{
    // Sheet names have at most 64 UTF-8 bytes, hence at most 64 UTF-16 code units.
    private const int NameCapacity = 64;

    [InlineArray(NameCapacity)]
    private struct FrameName
    {
        private char _element0;
    }

    private FrameName _name;
    private int _length;
    private int _count;
    private ulong _clip;
    private ulong _entity;
    private ulong _run;
    private ulong _total;
    private ulong _entered;

    /// <summary>The cell name until the next read, empty before a picture or when no pose is available.</summary>
    [UnscopedRef]
    public readonly ReadOnlySpan<char> Name => _name[.._length];

    /// <summary>One for the first pose of the clip. Zero for a still or no pose.</summary>
    public int Index { get; private set; }

    /// <summary>Seconds into the clip. Holds its full duration at the end. Zero for a still or no pose.</summary>
    public double Position { get; private set; }

    /// <summary>
    /// How often the named clip entered this one-based pose, including skipped poses and complete loops.
    /// Returns zero for other clips, out-of-range indices and stills. Asking does not consume the answer.
    /// </summary>
    public readonly ulong Entries(string clip, int index)
    {
        if (_entered == 0 || index < 1 || index > _count || string.IsNullOrEmpty(clip) ||
            clip.Length > NameCapacity || StringId.Of(clip).Hash != _clip)
        {
            return 0;
        }
        // Every full lap contributes one. The remainder ends at Index, inclusive.
        int distance = (Index - index + _count) % _count;
        return _entered / (ulong)_count + ((ulong)distance < _entered % (ulong)_count ? 1UL : 0UL);
    }

    internal unsafe void Read(ulong entity)
    {
        NativeApi* api = NativeBridge.RequireApi();
        NativeBridge.Require(api->SpriteAnimationReadFrame, NativeFunction.SpriteAnimationReadFrame);
        byte* name = stackalloc byte[NameCapacity];
        ulong clip = 0;
        ulong run = 0;
        ulong total = 0;
        ulong latest = 0;
        int index = 0;
        int count = 0;
        double position = 0;
        int size = api->SpriteAnimationReadFrame(
            entity, name, NameCapacity, &clip, &run, &total, &latest, &index, &count, &position);
        NativeCheck.ThrowIfFailed(size, NativeFunction.SpriteAnimationReadFrame);
        _length = Encoding.UTF8.GetChars(new ReadOnlySpan<byte>(name, NameCapacity)[..size], _name);
        Index = index;
        Position = position;
        _count = count;
        _clip = clip;
        _entered = 0;
        if (run == 0)
        {
            // A disabled sprite can return with the same clock. Keep the listener's place.
            if (_entity != entity)
            {
                _entity = entity;
                _run = 0;
                _total = 0;
            }
            return;
        }
        if (_entity != entity)
        {
            _entered = latest;
        }
        else
        {
            _entered = _run == run ? unchecked(total - _total) : total;
        }
        _entity = entity;
        _run = run;
        _total = total;
    }
}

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
    /// Reads the last completed picture's pose. All fixed steps, Update and LateUpdate see the same pose.
    /// The next picture is chosen after LateUpdate. Read once each OnUpdate to catch every clip change.
    /// A fresh listener gets the latest advance. Reading again into the same field reports no new entries.
    /// </summary>
    public void ReadFrame(ref SpriteFrame frame) => frame.Read(Entity.Id);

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
