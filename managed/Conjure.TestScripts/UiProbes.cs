using System;
using System.Threading.Tasks;
using Conjure;

// The probes of the game UI's C# surface (docs/design/19_ui_system.md 8.2-8.6, 21.3), driven by
// tests/bindings/test_ui_managed.cpp over the HUD fixture of tests/ui/data, registered as "Hud" and "SecondHud",
// through the facades the editor generated for it (Generated/UI). Exceptions are reported by type name
// (ProbeSupport.Catch). UiSubscriberProbe lives outside the Conjure.TestScripts namespace: it reaches
// UI.Instances.Hud through the generated global using alone.

namespace Conjure.TestScripts
{
    /// <summary>
    /// OnStart reads the HUD through UI.Instances, writes every kind and reads the writes back through a second facade
    /// of the same instance, checks that SecondHud keeps its own values, meets the failures a facade can (IsValid on
    /// another thread is refused before native is called), and shows the HUD as the screen.
    /// </summary>
    public sealed class UiFacadeProbe : ScriptBehaviour
    {
        public bool Valid;
        public bool Alive;
        public string Defaults = "";
        public string ReadBack = "";
        public int SecondHealth = -1;
        public string TintWrite = "";
        public bool UnknownValid = true;
        public string UnknownRead = "";
        public bool StaleMatches = true;
        public string StaleRead = "";
        public string ValidOffThread = "";
        public string Errors = "";

        protected override void OnStart()
        {
            try
            {
                GameplayHud hud = UI.Instances.Hud;
                Valid = hud.IsValid;
                Alive = hud.Instance.IsAlive;
                Defaults = hud.Health + "," + hud.MaxHealth + "," + hud.PlayerName + "," + hud.ShowHint + ","
                    + ProbeSupport.Thousandths(hud.Speed) + "," + ProbeSupport.Thousandths(hud.Tint.R) + ","
                    + hud.Portrait.IsNull;

                hud.Health = 42;
                hud.PlayerName = "Ada";
                hud.ShowHint = true;
                hud.Speed = 2.25f;
                hud.Portrait = AssetId.Null;
                GameplayHud again = UI.Instances.Hud;
                ReadBack = again.Health + "," + again.PlayerName + "," + again.ShowHint + ","
                    + ProbeSupport.Thousandths(again.Speed) + "," + again.Portrait.IsNull;
                SecondHealth = UI.Instances.SecondHud.Health;

                TintWrite = ProbeSupport.Catch(() => hud.Instance.SetColor(GameplayHud.ContractHash, 4, Color.Black));
                GameplayHud unknown = UI.Instances.Get<GameplayHud>("NoSuchInstance"u8);
                UnknownValid = unknown.IsValid;
                UnknownRead = ProbeSupport.Catch(() => _ = unknown.Health);
                StaleMatches = hud.Instance.Matches(GameplayHud.ContractHash ^ 1UL);
                StaleRead = ProbeSupport.Catch(() => _ = hud.Instance.GetInt32(GameplayHud.ContractHash ^ 1UL, 0));
                Task<string> offThread = Task.Run(() => ProbeSupport.Catch(() => _ = hud.IsValid));
                offThread.Wait();
                ValidOffThread = offThread.Result;

                UI.ShowScreen(hud);
            }
            catch (Exception exception)
            {
                Errors += exception.GetType().Name + ": " + exception.Message + "\n";
            }
        }
    }
}

namespace UiProbeScripts
{
    /// <summary>
    /// Counts Back presses that actually reached gameplay and throws from a second volume handler after recording
    /// its payload. The example's own subscription should still run, and the player can still dismiss the menu.
    /// </summary>
    public sealed class MenuObserver : ScriptBehaviour
    {
        public int BackPresses;
        public int Throws;
        public float Previous;

        protected override void OnCreate()
        {
            UI.Instances.Settings.VolumeChanged.Subscribe(this, ThrowOnChange);
        }

        protected override void OnUpdate(float deltaTime)
        {
            if (Input.IsKeyPressed(Key.Escape) || Input.IsGamepadButtonPressed(0, GamepadButton.B))
            {
                BackPresses++;
            }
        }

        private void ThrowOnChange(in Game.SettingsMenu.VolumeChangedArgs change)
        {
            Previous = change.Previous;
            Throws++;
            throw new InvalidOperationException("ThrowOnChange");
        }
    }

    /// <summary>
    /// The Health Changed occurrence of a HUD instance (one per published change of its member 0, raised by a Game
    /// script's write, so its method is SCRIPT). GameplayHud.g.cs has no HealthChanged accessor, so the probes
    /// build one over member 0.
    /// </summary>
    public readonly struct HealthChangedArgs : IUiEventArgs<HealthChangedArgs>
    {
        public readonly UiEventInfo Info;

        private HealthChangedArgs(UiEventInfo info) => Info = info;

        static HealthChangedArgs IUiEventArgs<HealthChangedArgs>.Read(UiEventInfo info, ReadOnlySpan<byte> payload) =>
            new(info);
    }

    /// <summary>
    /// Subscribes to the Health Changed occurrences of the instance registered as Target ("Hud" by default) on its
    /// first update, and on every update writes a new Health while Writing is set, so each frame delivers one
    /// occurrence. Counted counts deliveries; with Throwing a second subscription follows the counting one and throws
    /// (Thrown counts its throws): on every call while ThrowPattern is empty, otherwise on each call whose letter is
    /// 'T', returning on the others and on every call past the pattern. The counting handler disposes the second
    /// subscription on its delivery number DisposeSiblingAtDelivery. DisposeAtUpdate disposes the counting
    /// subscription on that update, twice; CountingActive is its IsActive after each update. With
    /// ResubscribeOnReload, OnReload subscribes again. Each delivery is checked against the instance and the method it
    /// should carry (Mismatched counts the others).
    /// </summary>
    public sealed class UiSubscriberProbe : ScriptBehaviour
    {
        public string Target = "Hud";
        public bool Writing = true;
        public bool Throwing;
        public string ThrowPattern = "";
        public int DisposeSiblingAtDelivery = -1;
        public int DisposeAtUpdate = -1;
        public bool ResubscribeOnReload;
        public int Updates;
        public int Counted;
        public int Thrown;
        public int Mismatched;
        public bool ActiveAfterSubscribe;
        public bool ActiveAfterDispose = true;
        public bool CountingActive;
        public bool ThrowerActive;
        public string PauseSubscribe = "";
        public string Errors = "";

        private UiSubscription _counting;
        private UiSubscription _throwing;
        private int _throwingCalls;

        protected override void OnReload()
        {
            if (ResubscribeOnReload)
            {
                Subscribe();
            }
        }

        protected override void OnUpdate(float deltaTime)
        {
            ++Updates;
            try
            {
                if (Updates == 1)
                {
                    Subscribe();
                    ActiveAfterSubscribe = _counting.IsActive;
                }
                if (Updates == DisposeAtUpdate)
                {
                    _counting.Dispose();
                    _counting.Dispose();
                    ActiveAfterDispose = _counting.IsActive;
                }
                CountingActive = _counting.IsActive;
                ThrowerActive = _throwing.IsActive;
                if (Writing)
                {
                    GameplayHud hud = Find();
                    hud.Health = 1000 + Updates;
                }
            }
            catch (Exception exception)
            {
                Errors += exception.GetType().Name + ": " + exception.Message + "\n";
            }
        }

        private GameplayHud Find() => Target == "Hud" ? UI.Instances.Hud : UI.Instances.SecondHud;

        private void Subscribe()
        {
            GameplayHud hud = Find();
            UiEvent<HealthChangedArgs> changed =
                new UiEvent<HealthChangedArgs>(hud.Instance, GameplayHud.ContractHash, 0);
            _counting = changed.Subscribe(this, OnHealthChanged);
            if (Throwing)
            {
                _throwing = changed.Subscribe(this, OnHealthChangedThrows);
            }
            UiSubscription pause = hud.PauseClicked.Subscribe(this, OnPauseClicked);
            pause.Dispose();
            PauseSubscribe = pause.IsActive ? "active" : "disposed";
        }

        private void OnHealthChanged(in HealthChangedArgs args)
        {
            ++Counted;
            if (Counted == DisposeSiblingAtDelivery)
            {
                _throwing.Dispose();
            }
            if (args.Info.Instance != Find().Instance || args.Info.Method != UiChangeMethod.SCRIPT)
            {
                ++Mismatched;
            }
        }

        private void OnHealthChangedThrows(in HealthChangedArgs args)
        {
            int call = _throwingCalls++;
            if (ThrowPattern.Length == 0 || (call < ThrowPattern.Length && ThrowPattern[call] == 'T'))
            {
                ++Thrown;
                throw new InvalidOperationException("thrown by the probe");
            }
        }

        private void OnPauseClicked(in GameplayHud.PauseClickedArgs args)
        {
            ++Counted;
        }
    }

    /// <summary>
    /// The handlers of the UI dispatch workload of docs/design/19_ui_system.md 22.1 (scripting.ui_dispatch_1k_events):
    /// OnCreate subscribes Subscriptions handlers to the Health Changed occurrences of the instance registered as
    /// "Hud", so one published change is that many deliveries. Each handler counts.
    /// </summary>
    public sealed class UiDispatchBenchProbe : ScriptBehaviour
    {
        public int Subscriptions = 1000;
        public long Delivered;

        protected override void OnCreate()
        {
            GameplayHud hud = UI.Instances.Hud;
            UiEvent<HealthChangedArgs> changed =
                new UiEvent<HealthChangedArgs>(hud.Instance, GameplayHud.ContractHash, 0);
            UiHandler<HealthChangedArgs> handler = OnHealthChanged;
            for (int index = 0; index < Subscriptions; ++index)
            {
                _ = changed.Subscribe(this, handler);
            }
        }

        private void OnHealthChanged(in HealthChangedArgs args)
        {
            ++Delivered;
        }
    }
}
