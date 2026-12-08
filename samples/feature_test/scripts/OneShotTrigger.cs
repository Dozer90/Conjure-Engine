using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// On OneShotEmitter, an audio source holding beep.ogg: fires the clip as a one-shot every IntervalSeconds from its
/// own timer (audio_play_one_shot, on the Effects group), and drives the source itself (audio_play, audio_stop,
/// audio_is_playing). Frame 1 holds the clip; frame 20 checks it is resident and fires the first one-shot, and
/// provokes the refusal of a one-shot on an unknown group; frame 40 plays the source, checked playing on frame 41,
/// where it stops, checked stopped on frame 42.
/// </summary>
public sealed class OneShotTrigger : FeatureScript
{
    private const int FirstShotFrame = 20;
    private const int PlayFrame = 40;
    private const string GroupName = "Effects";

    public float IntervalSeconds = 2.0f;

    [SerializeField]
    [HideInInspector]
    private float _sinceShot;

    [SerializeField]
    [HideInInspector]
    private int _shots;

    /// <summary>
    /// The one-shots fired so far.
    /// </summary>
    public int Shots => _shots;

    protected override void Tick(int frame, float deltaTime)
    {
        AudioSource source = Entity.AudioSource;
        AssetRef<AudioClipAsset> clip = source.Exists ? source.Clip : default;
        if (frame == 1 && clip.IsValid)
        {
            clip.Load();
        }
        if (frame == FirstShotFrame)
        {
            FeatureCheck.Run("OneShotTrigger.clip_resident", () => FeatureCheck.All(
                FeatureCheck.That(clip.IsValid, "OneShotEmitter has no clip"),
                FeatureCheck.Equal("clip state", clip.State, AssetState.Loaded)));
            FeatureCheck.Run("OneShotTrigger.play_one_shot", () =>
            {
                Fire(clip);
                return FeatureCheck.Equal("one-shots fired", _shots, 1);
            });
            FeatureCheck.Run("OneShotTrigger.unknown_group", () => FeatureCheck.Throws<KeyNotFoundException>(
                "PlayOneShot on an unknown group", () => Audio.PlayOneShot(clip, group: "NoSuchGroup")));
        }
        if (frame > FirstShotFrame && clip.IsLoaded)
        {
            _sinceShot += deltaTime;
            if (_sinceShot >= IntervalSeconds)
            {
                Fire(clip);
            }
        }
        if (frame == PlayFrame)
        {
            source.Play();
        }
        if (frame == PlayFrame + 1)
        {
            bool playing = source.IsPlaying;
            FeatureCheck.Run("OneShotTrigger.is_playing", () => FeatureCheck.Equal("IsPlaying", playing, true));
            source.Stop();
        }
        if (frame == PlayFrame + 2)
        {
            bool playing = source.IsPlaying;
            FeatureCheck.Run("OneShotTrigger.stop", () => FeatureCheck.Equal("IsPlaying", playing, false));
        }
    }

    private void Fire(AssetRef<AudioClipAsset> clip)
    {
        Audio.PlayOneShot(clip, Entity.Transform.World.Position, 0.8f, 1.0f, GroupName);
        _sinceShot = 0.0f;
        ++_shots;
    }
}
