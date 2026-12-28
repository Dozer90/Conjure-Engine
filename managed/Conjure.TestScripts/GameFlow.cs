using System;
using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// Put one GameFlow on an entity in a single scene that stays loaded throughout the game.
/// Use the menu registry and add a Music group to the project's sound settings.
/// The round owns pause. Its menus work on unscaled time, including the volume slider.
/// </summary>
public sealed class GameFlow : ScriptBehaviour
{
    public float RoundSeconds = 60f;
    public float Volume = 0.6f;

    private float _remaining;
    private bool _warnedMissingMusic;

    protected override void OnCreate()
    {
        Listen();
        _remaining = RoundSeconds;
        SettingsMenu settings = UI.Instances.Settings;
        settings.Volume = Volume;
        Time.TimeScale = 0f;
        while (UI.PopModal())
        {
            // Each pop sees the menus left by the previous request, even in the same frame.
        }
        UI.ShowScreen(UI.Instances.Title);
        ApplyVolume();
    }

    protected override void OnReload()
    {
        _remaining = RoundSeconds;
        Listen();
        Volume = UI.Instances.Settings.Volume;
        ApplyVolume();
    }

    private void Listen()
    {
        UI.Instances.Title.BeginRound.Subscribe(this, Begin);
        UI.Instances.Round.PauseRequested.Subscribe(this, Pause);
        UI.Instances.Pause.ResumeRequested.Subscribe(this, Resume);
        UI.Instances.Settings.VolumeChanged.Subscribe(this, SetVolume);
        UI.Instances.Over.Retry.Subscribe(this, Retry);
    }

    private void Begin(in StartMenu.BeginRoundArgs args) => Play();

    private void Retry(in GameOverMenu.RetryArgs args) => Play();

    private void Play()
    {
        _remaining = RoundSeconds;
        UI.ShowScreen(UI.Instances.Round);
        Time.TimeScale = 1f;
    }

    private void Pause(in RoundHud.PauseRequestedArgs args) => OpenPause();

    private static void OpenPause()
    {
        if (Time.TimeScale > 0f)
        {
            UI.PushModal(UI.Instances.Pause);
            Time.TimeScale = 0f;
        }
    }

    private void Resume(in PauseMenu.ResumeRequestedArgs args)
    {
        if (UI.PopModal(UI.Instances.Pause))
        {
            Time.TimeScale = 1f;
        }
    }

    private void SetVolume(in SettingsMenu.VolumeChangedArgs change)
    {
        Volume = change.Current;
        ApplyVolume();
    }

    private void ApplyVolume()
    {
        try
        {
            Audio.SetGroupGain("Music", Volume);
        }
        catch (KeyNotFoundException)
        {
            if (!_warnedMissingMusic)
            {
                _warnedMissingMusic = true;
                Log.Warn("Add a Music sound group in Project Settings to use the volume slider.");
            }
        }
        catch (NotSupportedException)
        {
            // A build without audio keeps the setting in memory.
        }
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Time.TimeScale == 0f)
        {
            return;
        }
        if (Input.IsKeyPressed(Key.Escape))
        {
            OpenPause();
            return;
        }
        _remaining -= deltaTime;
        if (_remaining <= 0f)
        {
            Time.TimeScale = 0f;
            UI.ShowScreen(UI.Instances.Over);
        }
    }
}
