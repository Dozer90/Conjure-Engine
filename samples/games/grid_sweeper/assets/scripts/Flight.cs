using Conjure;

namespace Game;

public sealed class Flight : ScriptBehaviour
{
    private enum Page { Title, Flying, Pause, Settings, Result }

    private Survey _board = null!;
    private BoardView _view = null!;
    private FlightSounds _sounds = null!;
    private Page _page;
    private Page _caller;
    private ulong _lastAction;

    protected override void OnCreate()
    {
        _sounds = new FlightSounds(UI.Instances.Settings.Volume);
        Listen();
        Title();
    }

    protected override void OnStart()
    {
        _view = new BoardView(Entity);
    }

    protected override void OnReload()
    {
        OnCreate();
        OnStart();
    }

    protected override void OnDestroy()
    {
        _sounds?.Release();
    }

    private void Listen()
    {
        var title = UI.Instances.Title;
        title.RelayRequested.Subscribe(this, (in FlightTitle.RelayRequestedArgs _) => StartFlight(0));
        title.SpurRequested.Subscribe(this, (in FlightTitle.SpurRequestedArgs _) => StartFlight(1));
        title.CrossingRequested.Subscribe(this, (in FlightTitle.CrossingRequestedArgs _) => StartFlight(2));
        title.SettingsRequested.Subscribe(this, (in FlightTitle.SettingsRequestedArgs _) => Settings());

        var hud = UI.Instances.Hud;
        hud.PauseRequested.Subscribe(this, (in FlightHud.PauseRequestedArgs _) => Pause());
        hud.PingRequested.Subscribe(this, (in FlightHud.PingRequestedArgs _) => Ping());

        var pause = UI.Instances.Pause;
        pause.ResumeRequested.Subscribe(this, (in FlightPause.ResumeRequestedArgs _) => Resume());
        pause.RestartRequested.Subscribe(this, (in FlightPause.RestartRequestedArgs _) => StartFlight(_board.Route));
        pause.SettingsRequested.Subscribe(this, (in FlightPause.SettingsRequestedArgs _) => Settings());
        pause.TitleRequested.Subscribe(this, (in FlightPause.TitleRequestedArgs _) => Title());

        var settings = UI.Instances.Settings;
        settings.BackRequested.Subscribe(this, (in FlightSettings.BackRequestedArgs _) => Back());
        settings.VolumeChanged.Subscribe(this, (in FlightSettings.VolumeChangedArgs change) =>
        {
            _sounds.Volume = change.Current;
            Log.Info($"Volume {change.Current} %.");
        });

        var win = UI.Instances.Win;
        win.NextRequested.Subscribe(this, (in FlightWin.NextRequestedArgs _) => StartFlight(_board.Route + 1));
        win.RetryRequested.Subscribe(this, (in FlightWin.RetryRequestedArgs _) => StartFlight(_board.Route));
        win.TitleRequested.Subscribe(this, (in FlightWin.TitleRequestedArgs _) => Title());

        var lose = UI.Instances.Lose;
        lose.RetryRequested.Subscribe(this, (in FlightLose.RetryRequestedArgs _) => StartFlight(_board.Route));
        lose.TitleRequested.Subscribe(this, (in FlightLose.TitleRequestedArgs _) => Title());
    }

    private void Show(Page page)
    {
        _page = page;
        _lastAction = Time.FrameIndex;
        Log.Info($"Grid Sweeper · {page}");
    }

    private void Title()
    {
        while (UI.PopModal())
        {
            // A script reload can also return here with Settings over Pause.
        }
        UI.ShowScreen(UI.Instances.Title);
        Time.TimeScale = 1f;
        Show(Page.Title);
    }

    private void StartFlight(int route)
    {
        if (_page == Page.Pause || _page == Page.Result)
        {
            UI.PopModal();
        }
        _board = new Survey(route);
        Check("reset", _board.State == Result.Flying && _board.Collected == 0);
        UI.ShowScreen(UI.Instances.Hud);
        Time.TimeScale = 1f;
        Show(Page.Flying);
        Refresh();
    }

    private void Pause()
    {
        if (_page != Page.Flying)
        {
            return;
        }
        var pause = UI.Instances.Pause;
        pause.Charge = _board.Charge;
        pause.CardOpacity = 1;
        UI.PushModal(pause);
        Time.TimeScale = 0f;
        Show(Page.Pause);
    }

    private void Resume()
    {
        if (UI.PopModal(UI.Instances.Pause))
        {
            Time.TimeScale = 1f;
            Show(Page.Flying);
        }
    }

    private void Settings()
    {
        _caller = _page;
        if (_caller == Page.Pause)
        {
            // Leave the caller on the stack to keep its focus, with just one dim layer over the board.
            var pause = UI.Instances.Pause;
            pause.CardOpacity = 0;
        }
        UI.PushModal(UI.Instances.Settings);
        Show(Page.Settings);
    }

    private void Back()
    {
        if (UI.PopModal(UI.Instances.Settings))
        {
            var pause = UI.Instances.Pause;
            pause.CardOpacity = 1;
            Show(_caller);
        }
    }

    private static bool Pressed(Key arrow, Key letter, GamepadButton pad) =>
        (!UI.CapturesKeyboard && (Input.IsKeyPressed(arrow) || Input.IsKeyPressed(letter)))
        || (!UI.CapturesGamepad && Input.IsGamepadButtonPressed(0, pad));

    protected override void OnUpdate(float deltaTime)
    {
        // UI callbacks run first. A press spent on a menu must never also move the drone.
        if (_page != Page.Flying || Time.FrameIndex == _lastAction)
        {
            return;
        }
        if (!UI.CapturesKeyboard && Input.IsKeyPressed(Key.Escape))
        {
            Pause();
            return;
        }
        if ((!UI.CapturesKeyboard && Input.IsKeyPressed(Key.Space))
            || (!UI.CapturesGamepad && Input.IsGamepadButtonPressed(0, GamepadButton.X)))
        {
            Ping();
            return;
        }

        int column = Survey.Column(_board.Position);
        int row = Survey.Row(_board.Position);
        int target;
        if (Pressed(Key.Up, Key.W, GamepadButton.DpadUp))
        {
            target = Survey.Index(column, row - 1);
        }
        else if (Pressed(Key.Right, Key.D, GamepadButton.DpadRight))
        {
            target = Survey.Index(column + 1, row);
        }
        else if (Pressed(Key.Down, Key.S, GamepadButton.DpadDown))
        {
            target = Survey.Index(column, row + 1);
        }
        else if (Pressed(Key.Left, Key.A, GamepadButton.DpadLeft))
        {
            target = Survey.Index(column - 1, row);
        }
        else if (!UI.CapturesPointer && Input.IsMouseButtonPressed(MouseButton.Left))
        {
            target = BoardView.Pick();
        }
        else
        {
            return;
        }

        int before = _board.Collected;
        if (!_board.Step(target))
        {
            Explain(FlightHints.Blocked(_board, target));
            return;
        }
        if (_board.Collected > before)
        {
            Check("pickup", _board.Collected == before + 1 && _board.At(target) == Tile.Clear);
            _sounds.Play(_sounds.Relic);
        }
        else
        {
            _sounds.Play(_sounds.Step);
        }
        Refresh();
    }

    private void Ping()
    {
        if (_page != Page.Flying || Time.FrameIndex == _lastAction)
        {
            return;
        }
        _lastAction = Time.FrameIndex;
        if (!_board.Ping())
        {
            Explain(_board.Charge < Survey.PingCost ? "A ping costs 3 charge." : "No unknown squares beside you.");
            return;
        }
        Check("clues", !_board.CanPing, FlightHints.Reading(_board));
        _sounds.Play(_sounds.Ping);
        Refresh();
    }

    private static void Explain(string message)
    {
        var hud = UI.Instances.Hud;
        hud.Reading = message;
        Log.Info(message);
    }

    private void Refresh()
    {
        _view.Draw(_board);
        var hud = UI.Instances.Hud;
        hud.Board = _board.Name;
        hud.Charge = _board.Charge;
        hud.Cargo = $"{_board.Collected} of {_board.Total}";
        hud.CanPing = _board.CanPing;
        hud.Reading = FlightHints.Reading(_board);

        int cell = _board.Position;
        Log.Info($"{_board.Name} {Survey.Label(cell)}. Reading {_board.Reading(cell)}. " +
            $"Charge {_board.Charge}. Relics {_board.Collected}/{_board.Total}. {_board.State}.");

        if (_board.State == Result.Docked)
        {
            var win = UI.Instances.Win;
            win.HasNext = _board.Route < 2;
            string cargo = _board.Total == 2 ? "Both relics" : "All three relics";
            string charge = _board.Charge == 0 ? "no" : _board.Charge.ToString();
            string summary = $"{cargo} aboard, {charge} charge to spare.";
            win.Summary = summary;
            Check("win", _board.At(cell) == Tile.Dock && _board.Collected == _board.Total, summary);
            UI.PushModal(win);
            Show(Page.Result);
            _sounds.Play(_sounds.Win);
        }
        else if (_board.State == Result.Stranded)
        {
            // Every route starts with a safe step. After moving, we could always go back if we had charge.
            Check("loss", _board.Charge == 0);
            UI.PushModal(UI.Instances.Lose);
            Show(Page.Result);
            _sounds.Play(_sounds.Lose);
        }
    }

    // Only the sample check project collects flight records. Normal Play and exported games omit the calls.
    [System.Diagnostics.Conditional("GRID_SWEEPER_CHECKS")]
    private void Check(string name, bool passed, string detail = "")
    {
        string state = $"{_board.Name} {Survey.Label(_board.Position)} {_board.Charge} {_board.Collected}";
        Diagnostics.Check("flight." + name, passed, detail.Length == 0 ? state : $"{state} {detail}");
    }
}
