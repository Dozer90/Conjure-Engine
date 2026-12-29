using System;
using Conjure;

namespace Game;

/// <summary>
/// The facade of assets/ui/ui_probe.ui.json, written by hand in the shape the editor generates for a UI document: a
/// struct over one UiInstance whose members pass the contract hash, so a document changed since fails instead of
/// reaching the wrong member. Members are in id order, properties first.
/// </summary>
public readonly struct UiProbePanel : IUiContract<UiProbePanel>
{
    /// <summary>
    /// The contract hash of UiProbePanel (docs/design/19_ui_system.md 7.5).
    /// </summary>
    public const ulong ContractHash = 0xD3F4670C76609CBBUL;

    private readonly UiInstance _instance;

    private UiProbePanel(UiInstance instance) => _instance = instance;

    static ulong IUiContract<UiProbePanel>.Hash => ContractHash;

    static UiProbePanel IUiContract<UiProbePanel>.Wrap(UiInstance instance) => new(instance);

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
    public float Speed
    {
        get => _instance.GetSingle(ContractHash, 1);
        set => _instance.SetSingle(ContractHash, 1, value);
    }

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public string Title
    {
        get => _instance.GetString(ContractHash, 2);
        set => _instance.SetString(ContractHash, 2, value);
    }

    /// <summary>
    /// Read and written by Game code and the UI.
    /// </summary>
    public bool Ready
    {
        get => _instance.GetBoolean(ContractHash, 3);
        set => _instance.SetBoolean(ContractHash, 3, value);
    }

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public Color Tint
    {
        get => _instance.GetColor(ContractHash, 4);
        set => _instance.SetColor(ContractHash, 4, value);
    }

    /// <summary>
    /// Written by Game code; the UI only reads it.
    /// </summary>
    public AssetId Icon
    {
        get => _instance.GetAsset(ContractHash, 5);
        set => _instance.SetAsset(ContractHash, 5, value);
    }

    /// <summary>
    /// Raised by a click on PressButton.
    /// </summary>
    public UiEvent<UiProbeArgs> Pressed => new(_instance, ContractHash, 6);

    /// <summary>
    /// Raised once for each published change of Score.
    /// </summary>
    public UiEvent<UiProbeArgs> ScoreChanged => new(_instance, ContractHash, 0);
}

/// <summary>
/// The arguments of UiProbePanel's events: none beyond the occurrence's info.
/// </summary>
public readonly struct UiProbeArgs : IUiEventArgs<UiProbeArgs>
{
    /// <summary>
    /// The player and instance of the occurrence, and how it came about.
    /// </summary>
    public readonly UiEventInfo Info;

    private UiProbeArgs(UiEventInfo info) => Info = info;

    static UiProbeArgs IUiEventArgs<UiProbeArgs>.Read(UiEventInfo info, ReadOnlySpan<byte> payload) => new(info);
}

/// <summary>
/// On UiProbe: the game UI's C# surface over the instance the project's UI registry creates as "Probe". Frame 1 finds
/// it through UI.Instances (ui_find_registered), checks that it is alive and of this contract, reads every member's
/// default, writes each kind and reads the writes back in the same frame, subscribes to Score's changes and to
/// Pressed (disposing that one at once: ui_unsubscribe), shows the instance as the screen and finds no menu to close
/// (ui_present). Frames 1 to 4 write a new Score each, so frames 2 to 5 each deliver one change, written by a script.
/// Frame 6 checks the four deliveries and disposes the subscription; frame 9 checks that no change reached the
/// handler after it.
/// </summary>
public sealed class UiProbe : FeatureScript
{
    private const int SetupFrame = 1;
    private const int LastWriteFrame = 4;
    private const int DeliveredFrame = 6;
    private const int AfterDisposeFrame = 9;
    private const float Tolerance = 0.0001f;

    // The id of assets/textures/sprites.jxl: any asset id round-trips through an ASSET member.
    private static readonly AssetId SpritesId = new AssetId(0x9DDA2D2EB1B34AD1UL, 0x937086F3278A8DC9UL);

    [SerializeField]
    [HideInInspector]
    private int _delivered;

    [SerializeField]
    [HideInInspector]
    private int _deliveredAtDispose;

    [SerializeField]
    [HideInInspector]
    private string _mismatch = "";

    private UiSubscription _scoreChanged;

    protected override void Tick(int frame, float deltaTime)
    {
        UiProbePanel panel = UI.Instances.Probe;
        if (frame == SetupFrame)
        {
            Setup(panel);
        }
        if (frame <= LastWriteFrame)
        {
            panel.Score = 100 + frame;
        }
        if (frame == DeliveredFrame)
        {
            int delivered = _delivered;
            FeatureCheck.Run("UiProbe.changed_delivered", () => FeatureCheck.All(
                FeatureCheck.Equal("Score changes delivered", delivered, LastWriteFrame),
                FeatureCheck.That(_mismatch.Length == 0, _mismatch)));
            _deliveredAtDispose = _delivered;
            _scoreChanged.Dispose();
            _scoreChanged.Dispose();
            FeatureCheck.Run("UiProbe.dispose", () =>
                FeatureCheck.That(!_scoreChanged.IsActive, "the disposed subscription is still active"));
            panel.Score = 200;
        }
        if (frame == AfterDisposeFrame)
        {
            int after = _delivered - _deliveredAtDispose;
            FeatureCheck.Run("UiProbe.no_delivery_after_dispose", () =>
                FeatureCheck.Equal("changes delivered after Dispose", after, 0));
        }
    }

    private void Setup(UiProbePanel panel)
    {
        FeatureCheck.Run("UiProbe.find_registered", () => FeatureCheck.All(
            FeatureCheck.That(panel.IsValid, "UI.Instances.Probe is not a live UiProbePanel"),
            FeatureCheck.That(panel.Instance.IsAlive, "the Probe instance is not alive"),
            FeatureCheck.That(
                !UI.Instances.Get<UiProbePanel>("NoSuchInstance"u8).IsValid,
                "an unregistered name gave a valid facade")));
        FeatureCheck.Run("UiProbe.defaults", () => FeatureCheck.All(
            FeatureCheck.Equal("Score", panel.Score, 0),
            FeatureCheck.Near("Speed", panel.Speed, 1.5f, Tolerance),
            FeatureCheck.Equal("Title", panel.Title, "Probe"),
            FeatureCheck.Equal("Ready", panel.Ready, false),
            FeatureCheck.Equal("Tint", panel.Tint, Color.White),
            FeatureCheck.That(panel.Icon.IsNull, "Icon is not the null asset")));

        panel.Score = 7;
        panel.Speed = 2.5f;
        panel.Title = "Ready";
        panel.Ready = true;
        panel.Tint = Color.Transparent;
        panel.Icon = SpritesId;
        UiProbePanel again = UI.Instances.Probe;
        FeatureCheck.Run("UiProbe.read_your_writes", () => FeatureCheck.All(
            FeatureCheck.Equal("Score", again.Score, 7),
            FeatureCheck.Near("Speed", again.Speed, 2.5f, Tolerance),
            FeatureCheck.Equal("Title", again.Title, "Ready"),
            FeatureCheck.Equal("Ready", again.Ready, true),
            FeatureCheck.Equal("Tint", again.Tint, Color.Transparent),
            FeatureCheck.Equal("Icon", again.Icon, SpritesId)));

        _scoreChanged = panel.ScoreChanged.Subscribe(this, OnScoreChanged);
        UiSubscription pressed = panel.Pressed.Subscribe(this, OnPressed);
        bool pressedActive = pressed.IsActive;
        pressed.Dispose();
        FeatureCheck.Run("UiProbe.subscribe", () => FeatureCheck.All(
            FeatureCheck.That(_scoreChanged.IsActive, "the Score subscription is not active"),
            FeatureCheck.That(pressedActive, "the Pressed subscription was not active"),
            FeatureCheck.That(!pressed.IsActive, "the Pressed subscription is active after Dispose")));
        FeatureCheck.Run("UiProbe.show_screen", () =>
        {
            UI.ShowScreen(panel);
            return null;
        });
        FeatureCheck.Run("UiProbe.no_menu", () =>
            FeatureCheck.Equal("PopModal without an open menu", UI.PopModal(), false));
    }

    private void OnScoreChanged(in UiProbeArgs args)
    {
        ++_delivered;
        if (args.Info.Method != UiChangeMethod.SCRIPT || args.Info.Instance != UI.Instances.Probe.Instance)
        {
            _mismatch = "a change came with method " + args.Info.Method + " from " + args.Info.Instance;
        }
    }

    private void OnPressed(in UiProbeArgs args)
    {
        _mismatch = "Pressed was delivered although nothing clicked";
    }
}

/// <summary>
/// The project's UI registry, in the shape the editor generates: UI.Instances.Probe.
/// </summary>
public static class UiProbeInstances
{
    extension(UiInstances instances)
    {
        /// <summary>
        /// The instance registered as "Probe".
        /// </summary>
        public UiProbePanel Probe => instances.Get<UiProbePanel>("Probe"u8);
    }
}
