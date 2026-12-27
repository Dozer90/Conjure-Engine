using System.Runtime.InteropServices;

namespace Conjure.Components;

// The audio component mirrors (docs/design/15_bindings.md 2.6, 12_audio.md 2.6, R50). The engine's
// audio_subsystem registers the native types; the AudioSource facade drives playback through the hidden
// PlaybackRequest field (B8).

// Mirrors audio::attenuation_model.
/// <summary>
/// How a spatial sound gets quieter with distance from the listener: not at all (None), or along an inverse,
/// linear or exponential curve.
/// </summary>
public enum AttenuationModel : byte
{
    None,
    Inverse,
    Linear,
    Exponential,
}

// Mirrors audio::audio_playback_request.
/// <summary>
/// A playback command a script gives an audio source: Play, Stop, Pause or Resume. The engine's audio sync system
/// carries it out and resets it to None.
/// </summary>
public enum AudioPlaybackRequest : byte
{
    None = 0,
    Play,
    Stop,
    Pause,
    Resume,
}

// Mirrors core::slot_key; 8 bytes.
/// <summary>
/// A key into one of the engine's slot tables: the slot's index and the generation the slot had when the key was
/// issued, so a key to a reused slot is told apart. The all-zero key is null.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct SlotKey
{
    public uint Index;
    public uint Generation;
}

// Mirrors audio::voice_id; 8 bytes.
/// <summary>
/// The id of a voice, one sound the engine is playing: its key in the engine's voice table. The engine rejects a stale
/// id.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct VoiceId
{
    public SlotKey Key;
}

// Mirrors audio::source_handle; 16 bytes.
/// <summary>
/// The link between an audio source and its voice, owned by the engine.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct SourceHandle
{
    public VoiceId Voice;
    public uint ClipVersion;
    public byte Flags;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
}

// 88 bytes.
/// <summary>
/// An audio source: the Clip it plays and how (volume, pitch, looping, spatial sound and its distance attenuation).
/// PlaybackRequest, IsPlaying and Handle are runtime fields: write PlaybackRequest through AudioSource, read IsPlaying
/// (one frame old), leave Handle alone. Entity.SetComponent (and AudioSource.Data) keeps their live values, so
/// writing the other fields never restarts or orphans the playing voice.
/// </summary>
[NativeComponent("conjure.audio.audio_source")]
[StructLayout(LayoutKind.Sequential)]
public struct AudioSourceData : IComponent
{
    public AssetRef<AudioClipAsset> Clip;
    public float Volume;
    public float Pitch;
    public NativeBool Loop;
    public NativeBool Spatial;
    public NativeBool PlayOnStart;
    public NativeBool OneShot;
    public StringId Group;
    public AttenuationModel Attenuation;
    public byte Pad0;
    public byte Pad1;
    public byte Pad2;
    public float MinDistance;
    public float MaxDistance;
    public float Rolloff;
    public AudioPlaybackRequest PlaybackRequest;
    public NativeBool IsPlaying;
    public byte Pad3;
    public byte Pad4;
    public SourceHandle Handle;

    /// <summary>
    /// The engine's defaults: full volume, spatial, plays on start, inverse attenuation over 1..100 m.
    /// </summary>
    public static AudioSourceData Default => new AudioSourceData
    {
        Volume = 1.0f,
        Pitch = 1.0f,
        Spatial = true,
        PlayOnStart = true,
        Attenuation = AttenuationModel.Inverse,
        MinDistance = 1.0f,
        MaxDistance = 100.0f,
        Rolloff = 1.0f,
    };
}

// 4 bytes.
/// <summary>
/// You hear the game from the first enabled listener. Gain ranges from 0 (silent) to 2 (double volume).
/// </summary>
[NativeComponent("conjure.audio.audio_listener")]
[StructLayout(LayoutKind.Sequential)]
public struct AudioListenerData : IComponent
{
    public float Gain;

    /// <summary>Use the listener's component switch to turn it on or off.</summary>
    [System.Obsolete("Use Entity.SetComponentEnabled<AudioListenerData>.", error: true)]
    public NativeBool Active
    {
        readonly get => throw new System.NotSupportedException("Use Entity.IsComponentEnabled<AudioListenerData>.");
        set => throw new System.NotSupportedException("Use Entity.SetComponentEnabled<AudioListenerData>.");
    }

    public static AudioListenerData Default => new AudioListenerData { Gain = 1.0f };
}
