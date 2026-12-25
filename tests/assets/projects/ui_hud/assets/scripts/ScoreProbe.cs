using System;
using Conjure;

namespace Game;

/// <summary>
/// The facade of assets/ui/hud.ui.json, written by hand in the shape the editor generates for a UI document: a struct
/// over one UiInstance whose members pass the contract hash, so a document changed since fails instead of reaching the
/// wrong member. Members are in id order, properties first.
/// </summary>
public readonly struct ScoreHud : IUiContract<ScoreHud>
{
    /// <summary>
    /// The contract hash of ScoreHud (docs/design/19_ui_system.md 7.5).
    /// </summary>
    public const ulong ContractHash = 0x4D3EF2EDB0EBCF21UL;

    private readonly UiInstance _instance;

    private ScoreHud(UiInstance instance) => _instance = instance;

    static ulong IUiContract<ScoreHud>.Hash => ContractHash;

    static ScoreHud IUiContract<ScoreHud>.Wrap(UiInstance instance) => new(instance);

    /// <summary>
    /// The instance this facade reads and writes.
    /// </summary>
    public UiInstance Instance => _instance;

    /// <summary>
    /// True while the instance is alive and its contract is this one. One native call; never throws.
    /// </summary>
    public bool IsValid => _instance.Matches(ContractHash);

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public int Score
    {
        get => _instance.GetInt32(ContractHash, 0);
        set => _instance.SetInt32(ContractHash, 0, value);
    }

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public int MaxScore
    {
        get => _instance.GetInt32(ContractHash, 1);
        set => _instance.SetInt32(ContractHash, 1, value);
    }

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public bool Paused
    {
        get => _instance.GetBoolean(ContractHash, 2);
        set => _instance.SetBoolean(ContractHash, 2, value);
    }

    /// <summary>
    /// Raised by a click on PauseButton.
    /// </summary>
    public UiEvent<ScoreHudArgs> PauseRequested => new(_instance, ContractHash, 3);
}

/// <summary>
/// The arguments of ScoreHud's events: none beyond the occurrence's info.
/// </summary>
public readonly struct ScoreHudArgs : IUiEventArgs<ScoreHudArgs>
{
    /// <summary>
    /// The player and instance of the occurrence, and how it came about.
    /// </summary>
    public readonly UiEventInfo Info;

    private ScoreHudArgs(UiEventInfo info) => Info = info;

    static ScoreHudArgs IUiEventArgs<ScoreHudArgs>.Read(UiEventInfo info, ReadOnlySpan<byte> payload) => new(info);
}

/// <summary>
/// The project's UI registry, in the shape the editor generates: UI.Instances.Hud and UI.Instances.SecondHud, two
/// instances of the one document.
/// </summary>
public static class ScoreHudInstances
{
    extension(UiInstances instances)
    {
        /// <summary>
        /// The instance registered as "Hud".
        /// </summary>
        public ScoreHud Hud => instances.Get<ScoreHud>("Hud"u8);

        /// <summary>
        /// The instance registered as "SecondHud".
        /// </summary>
        public ScoreHud SecondHud => instances.Get<ScoreHud>("SecondHud"u8);
    }
}

/// <summary>
/// The one script of the HUD project. OnCreate writes Score = 120 into the instance registered as "Hud", shows it as
/// the game's screen, which the export test's picture shows, and subscribes to its PauseRequested: the handler writes
/// Paused, which the acceptance case requires in the picture of the frame whose input clicked the button.
/// </summary>
public sealed class ScoreProbe : ScriptBehaviour
{
    private UiSubscription _pause;

    protected override void OnCreate()
    {
        ScoreHud hud = UI.Instances.Hud;
        hud.Score = 120;
        _pause = hud.PauseRequested.Subscribe(this, OnPauseRequested);
        UI.ShowScreen(hud);
        Log.Info("ScoreProbe wrote Score = 120");
    }

    protected override void OnDestroy()
    {
        _pause.Dispose();
    }

    private void OnPauseRequested(in ScoreHudArgs args)
    {
        ScoreHud hud = UI.Instances.Hud;
        hud.Paused = true;
    }
}
