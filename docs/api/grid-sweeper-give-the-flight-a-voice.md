[Create with Conjure](index.md)

# Give the Flight a Voice
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Give Grid Sweeper a title screen, a flight display, a pause menu, and a volume slider that works
during a pause. You'll hear a different sound when you find a relic, dock, or run out of charge.
Continue from [Read the Relay](grid-sweeper-read-the-relay.md) with Play stopped.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Bring In the Six Screens

1. In your file manager, open `inputs` in the Grid Sweeper sample. In your own project, go to the
   top of **Assets**. Drag the whole `ui` folder into **Assets**.
2. Open `ui` in **Assets**. Check for the six files below and `grid.uiregistry.json`. The
   [registry](ui-registry.md) gives each screen a name your script can use.

| File | What the player sees |
|---|---|
| `Title.ui.json` | Three flight choices and Settings |
| `Hud.ui.json` | The flight display with charge, relics, a clue, Pause, and Ping |
| `Pause.ui.json` | A card over the board with the charge left |
| `Settings.ui.json` | Volume, its percentage, and Back |
| `Win.ui.json` | Docked, with the charge left over |
| `Lose.ui.json` | Out of Charge, with a tip for the next attempt |

The title uses the two pictures you imported in the first lesson. Check that `Dishes.jxl` and
`Relay.jxl` are still at the top of **Assets**.

## Give the Screens Names in C#

Choose **Window > Project Settings** and open **UI**. Set these three values. The reference size
lets you position things as if the game were always 1280 pixels wide and 720 high.

| Setting | Value |
|---|---|
| Registry | `assets://ui/grid.uiregistry.json` |
| Default font | `engine://fonts/inter/inter.font.json` |
| Reference size | `1280, 720` |

Press **Generate UI** beside **Registry**. This [generates C# code](generated-ui-code.md) for the screens and
compiles your scripts. Wait for the line under it to say that your scripts are compiled. Close Project Settings
and look in `assets/scripts/Generated/UI` for `UiInstances.g.cs` and a file for each screen, such as `FlightHud.g.cs`.
So far you have names for the screens. The controller decides when they appear.

<!-- screenshot: grid-sweeper-give-the-flight-a-voice/registry: the UI registry, default font and reference size; Grid Sweeper editing relay, nothing selected, Project Settings open on UI after registering the seven files, Midnight theme, 100 % scale -->
![The UI page of Project Settings with the registry, the default font, and the reference size](images/grid-sweeper-give-the-flight-a-voice/registry.jxl)

## Connect the Menu Buttons

1. From the sample's `assets/scripts` folder, drag `FlightHints.cs` and `FlightSounds.cs` into
   `scripts` in your **Assets** panel. The first describes the visible clues. The second plays
   the five starter sounds.
2. Open the sample's `Flight.cs` in a text editor. In your own project, double-click `Flight.cs`.
   Replace the contents of your file with the sample's complete version. Keep `Survey.cs` and
   `BoardView.cs` as they are.
3. Find `Listen` in your new controller. The following three pieces make up that method. They're
   already in the file. If you'd like to type the connections yourself, replace just that method
   with these pieces in order.

### Choose a Flight

The first subscription says what to do when the player presses **Relay**. It calls the same
`StartFlight(0)` you used to call on startup. The other two routes use 1 and 2. The flight
display gives its **Pause** and **Ping** buttons to the same controller.

```csharp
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
```

### Remember Who Opened Settings

Both the title and pause menu can call `Settings()`. That method remembers which one was open.
When the player moves the slider, `change.Current` carries the new percentage.

```csharp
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
```

### Offer Another Flight

**Next Flight** adds one to the route number. **Retry** starts the current route again. Both
end cards can return to the title.

```csharp
        var win = UI.Instances.Win;
        win.NextRequested.Subscribe(this, (in FlightWin.NextRequestedArgs _) => StartFlight(_board.Route + 1));
        win.RetryRequested.Subscribe(this, (in FlightWin.RetryRequestedArgs _) => StartFlight(_board.Route));
        win.TitleRequested.Subscribe(this, (in FlightWin.TitleRequestedArgs _) => Title());

        var lose = UI.Instances.Lose;
        lose.RetryRequested.Subscribe(this, (in FlightLose.RetryRequestedArgs _) => StartFlight(_board.Route));
        lose.TitleRequested.Subscribe(this, (in FlightLose.TitleRequestedArgs _) => Title());
    }
```

Save `Flight.cs`. Wait for the Console to report a successful compile or choose
**Assets > Compile scripts**. Select **Drone** and check the Inspector still shows a single **Flight**. You changed
the behaviour on the drone, so there's no second script to attach.

## Try the Title and the Flight Display

Press **Play** and give **Game** focus. You should see the title above **Relay**, **Spur**,
**Crossing**, and **Settings**. The flight buttons now take the place of the number keys.

1. Choose **Relay**. Look for the drone on `A6`, 16 charge, zero of two relics, and a message about the white tabs.
   **Ping · 3** should be unavailable because the first two neighbours are already safe.
2. Press Right to reach `B6`. You should have 15 charge. Listen for a step and look for the new clue
   about a broken square. Click **Ping · 3**. Listen for the switch sound. Charge falls to 12 and
   the clue names `C6` as the break. The sounds load in the background. A move stays silent if its
   sound isn't ready yet.
3. Press Up, then Right. Picking up the first relic on `C5` makes a different sound. Check for
   **1 of 2** and 10 charge.

<!-- screenshot: grid-sweeper-give-the-flight-a-voice/flight: the first relic collected and the display showing 10 charge and 1 of 2; Grid Sweeper playing relay after Right, Ping, Up and Right, Drone selected, Game visible, Midnight theme, 100 % scale -->
![The drone on the first relic's square, with 10 charge and 1 of 2 relics on the display](images/grid-sweeper-give-the-flight-a-voice/flight.jxl)

Here's how the display follows the board. At the start of `Refresh` in `Flight.cs`, the controller
draws the tiles and fills the five values that `Hud.ui.json` uses. For example, `CanPing` controls
whether you can press the button.

```csharp
    private void Refresh()
    {
        _view.Draw(_board);
        var hud = UI.Instances.Hud;
        hud.Board = _board.Name;
        hud.Charge = _board.Charge;
        hud.Cargo = $"{_board.Collected} of {_board.Total}";
        hud.CanPing = _board.CanPing;
        hud.Reading = FlightHints.Reading(_board);
```

## Change the Volume Without Losing a Turn

Choose **Pause** inside the game. The **Paused** card should say you have 10 charge left.
The editor's own Pause would stop you using the game's menus.

1. Choose **Settings**. The slider starts at 60%. Drag it to zero. Choose **Back**. You should
   still be paused with 10 charge.
2. Choose **Resume** and press Right to move onto `D5`. Charge falls to 9. This time
   the step is silent.
3. Press Escape to pause. Choose **Settings** again. Check the slider is still at zero. Drag it
   back up. With the slider in focus, Left and Right adjust the volume by five percentage points.
4. Choose **Back**, then **Title**. Open **Settings** from the title. You'll see the same volume.
   **Back** now returns you to the title.

<!-- screenshot: grid-sweeper-give-the-flight-a-voice/volume: the Volume slider at zero with Back below; Grid Sweeper playing relay with Settings opened from Paused, Drone selected, Game visible, Midnight theme, 100 % scale -->
![The game's Settings card with the Volume slider at zero](images/grid-sweeper-give-the-flight-a-voice/volume.jxl)

In `Settings.ui.json`, the slider and the percentage label both use `Volume`. Look for `TWO_WAY`
in the slider's binding. It lets the slider write the value back. The range runs from 0 to 100
in steps of 5. In `FlightSounds.cs`, this line turns
the percentage into a volume for each new sound. For instance, 60 becomes 0.6.

```csharp
            Audio.PlayOneShot(clip, volume: Volume / 100f);
```

The choice lasts until you stop Play. For more on sharing a setting between screens, see
[Making Game Menus](game-menus.md#share-the-volume-setting).

## Hear Both Endings

- **Run out of charge.** Start Relay and move right and left eight times each, alternating
  the two keys. On the last return you should hear the loss sound and see **Out of Charge**.
  Choose **Retry**. You're back at `A6` with 16 charge.
- **Dock.** Fly the [two-ping route](grid-sweeper-read-the-relay.md#fly-all-three-routes).
  At `F1`, listen for the win sound and check that **Docked** reports both relics and no charge to spare.
  Choose **Next Flight**. Spur starts at `C6` with 20 charge.
- **Finish Crossing.** Dock on Spur, choose **Next Flight**, and finish the last route. This time
  the card offers **Retry** and **Title**. There is no later flight to offer.

Press **Stop**, then **Play**. Check that you're back at the title and **Settings** starts
at 60% again. Continue with [Prove the Game Travels](grid-sweeper-prove-the-game-travels.md)
to play without the editor.

## Add the Menus With an Agent

Start with Play stopped after the previous lesson. For each file in `inputs/ui` send `asset.import`
with its full file path as `source` and `ui/` followed by the file name as `destination`.
Import the six screens first, then `grid.uiregistry.json`. Send these requests one at a time.

```text
{"id":101,"cmd":"project.set_settings","args":{"settings":{"ui":{"reference_size":[1280,720],"registry":"assets://ui/grid.uiregistry.json","default_font":"engine://fonts/inter/inter.font.json"}}}}
{"id":102,"cmd":"ui.get","args":{"path":"ui/Hud.ui.json"}}
{"id":103,"cmd":"ui.generate","args":{}}
```

In the `ui.get` reply, look for `FlightHud` in `result.tree.contract.name`. After generation succeeds,
send `script.write` with `path` and the full file text as `source` for `FlightHints.cs`,
`FlightSounds.cs`, and the new `Flight.cs`. Follow with `script.compile`, check `succeeded`, then
send `script.reload`. Drone already has `Game.Flight` attached.

1. Send `play.start` with `{"requireScripts":true}`, then `play.pause`. Use `play.step` with
   `{"fixedSteps":1}` to show the title.
2. Use the [four-line command file](grid-sweeper-read-the-relay.md#send-one-key-press) from
   the previous lesson. Set both keys to `ENTER` and send `editor.exec_file` to choose Relay.
3. Repeat with `RIGHT`. Use `entity.get` for `Drone`. Check for `-1.45, -2.575, 0` over `B6`.
   After `play.stop`, the same request should show `-2.45, -2.575, 0` over `A6`.
<!-- doc-content:body:end -->
