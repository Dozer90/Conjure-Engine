using System.Collections.Generic;
using Conjure;
using Conjure.Components;

namespace Game;

/// <summary>
/// On MusicLoop, a looping 3D audio source in the Music group (project.json declares the group): frame 1 checks the
/// source and holds its clip (asset_load); frame 2 round-trips the source's volume and pitch, the master gain and the
/// Music group's gain (each restored at once), provokes the refusal of an unknown group and starts playback; frame
/// 30 checks it plays and reads the clip's duration; frame 31 pauses it, checked on frame 33, where it resumes,
/// checked on frame 35. IsPlaying reports the state the audio sync wrote at the end of the previous frame. A paused
/// voice still counts as playing (docs/design/12_audio.md A13 and R50: IsPlaying is is_playing(voice), true while
/// PRIMING, PLAYING and PAUSED), so frame 33 checks that IsPlaying stays true while paused; no managed API exposes the
/// playback position, and the frozen cursor of a paused voice is covered by test_audio_engine.
/// </summary>
public sealed class AudioParams : FeatureScript
{
    private const string GroupName = "Music";
    private const int PlayingFrame = 30;

    // ambient.ogg holds 24,000 samples at 48 kHz.
    private const float ExpectedClipSeconds = 0.5f;

    protected override void Tick(int frame, float deltaTime)
    {
        Entity self = Entity;
        AudioSource source = self.AudioSource;
        switch (frame)
        {
            case 1:
                FeatureCheck.Run("AudioParams.source", () => FeatureCheck.All(
                    FeatureCheck.That(source.Exists, "MusicLoop has no audio source"),
                    FeatureCheck.That(source.Clip.IsValid, "the audio source has no clip")));
                FeatureCheck.Run("AudioParams.group_name", () => FeatureCheck.Equal(
                    "group", source.Data.Group, StringId.Of(GroupName)));
                FeatureCheck.Run("AudioParams.loop", () => FeatureCheck.Equal("Loop", source.Loop, true));
                if (source.Exists && source.Clip.IsValid)
                {
                    source.Clip.Load();
                }
                break;
            case 2:
                ReportMixChecks(source);
                source.Play();
                break;
            case PlayingFrame:
                bool playing = source.IsPlaying;
                FeatureCheck.Run("AudioParams.plays", () => FeatureCheck.Equal("IsPlaying", playing, true));
                FeatureCheck.Run("AudioParams.clip_duration", () =>
                {
                    float seconds = Audio.ClipDuration(source.Clip);
                    return FeatureCheck.Near("duration in seconds", seconds, ExpectedClipSeconds, 1e-3f);
                });
                break;
            case PlayingFrame + 1:
                source.Pause();
                break;
            case PlayingFrame + 3:
                bool playingWhilePaused = source.IsPlaying;
                FeatureCheck.Run("AudioParams.pause", () => FeatureCheck.Equal(
                    "IsPlaying of the paused voice", playingWhilePaused, true));
                source.Resume();
                break;
            case PlayingFrame + 5:
                bool resumed = source.IsPlaying;
                FeatureCheck.Run("AudioParams.resume", () => FeatureCheck.Equal("IsPlaying", resumed, true));
                break;
        }
    }

    private static void ReportMixChecks(AudioSource source)
    {
        FeatureCheck.Run("AudioParams.volume_round_trip", () =>
        {
            float original = source.Volume;
            source.FadeTo(original, 0.0f);
            source.Volume = 0.5f;
            float read = source.Volume;
            source.Volume = original;
            return FeatureCheck.Near("volume", read, 0.5f, 1e-6f);
        });
        FeatureCheck.Run("AudioParams.pitch_round_trip", () =>
        {
            float original = source.Pitch;
            source.Pitch = 1.25f;
            float read = source.Pitch;
            source.Pitch = original;
            return FeatureCheck.Near("pitch", read, 1.25f, 1e-6f);
        });
        FeatureCheck.Run("AudioParams.master_gain", () =>
        {
            float original = Audio.MasterGain;
            Audio.MasterGain = 0.8f;
            float read = Audio.MasterGain;
            Audio.MasterGain = original;
            return FeatureCheck.Near("master gain", read, 0.8f, 1e-6f);
        });
        FeatureCheck.Run("AudioParams.group_gain", () =>
        {
            float original = Audio.GetGroupGain(GroupName);
            Audio.SetGroupPaused(GroupName, true);
            Audio.SetGroupPaused(GroupName, false);
            Audio.SetGroupGain(GroupName, 0.5f);
            float read = Audio.GetGroupGain(GroupName);
            Audio.SetGroupGain(GroupName, original);
            return FeatureCheck.Near("Music gain", read, 0.5f, 1e-6f);
        });
        FeatureCheck.Run("AudioParams.unknown_group", () => FeatureCheck.Throws<KeyNotFoundException>(
            "SetGroupGain of an unknown group", () => Audio.SetGroupGain("NoSuchGroup", 1.0f)));
    }
}
