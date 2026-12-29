using System;
using Conjure;

namespace Game;

// One small clip per cue. Keep them resident across flights and scale each new sound by the session setting.
internal sealed class FlightSounds
{
    public readonly AssetRef<AudioClipAsset> Step =
        AssetRef<AudioClipAsset>.Find("assets://Starter/Sounds/Step.wav");
    public readonly AssetRef<AudioClipAsset> Ping =
        AssetRef<AudioClipAsset>.Find("assets://Starter/Sounds/Switch.wav");
    public readonly AssetRef<AudioClipAsset> Relic =
        AssetRef<AudioClipAsset>.Find("assets://Starter/Sounds/Pickup.wav");
    public readonly AssetRef<AudioClipAsset> Win =
        AssetRef<AudioClipAsset>.Find("assets://Starter/Sounds/Win.wav");
    public readonly AssetRef<AudioClipAsset> Lose =
        AssetRef<AudioClipAsset>.Find("assets://Starter/Sounds/Lose.wav");

    public float Volume { get; set; }
    private bool _silent;

    public FlightSounds(float percent)
    {
        Volume = percent;
        foreach (var clip in new[] { Step, Ping, Relic, Win, Lose })
        {
            if (clip.IsValid)
            {
                clip.LoadBlocking();
            }
            else
            {
                Log.Warn("A Grid Sweeper sound is missing. Check Starter/Sounds.");
            }
        }
    }

    public void Play(AssetRef<AudioClipAsset> clip)
    {
        if (_silent || Volume <= 0 || !clip.IsValid || !clip.IsLoaded)
        {
            return;
        }
        try
        {
            Audio.PlayOneShot(clip, volume: Volume / 100f);
        }
        catch (NotSupportedException)
        {
            // Playing without audio still lets us adjust the slider and fly.
            _silent = true;
        }
    }

    public void Release()
    {
        foreach (var clip in new[] { Step, Ping, Relic, Win, Lose })
        {
            if (clip.IsValid)
            {
                clip.Release();
            }
        }
    }
}
