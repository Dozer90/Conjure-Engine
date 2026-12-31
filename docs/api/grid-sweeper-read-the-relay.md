[Create with Conjure](index.md)

# Read the Relay
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Fly the drone one square at a time, uncover safe moves, and bring both relics home on your last
charge. You'll use the board from [One Tile, Many Positions](grid-sweeper-one-tile-many-positions.md)
and read the flight instruments in the **Console**.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Put the Drone Over the Starting Square

1. Check you have the [.NET 10 SDK](first-csharp-script.md#install-the-net-sdk). Open your own Grid
   Sweeper project. In **Game**, look for the zero on `A6` in the bottom-left corner of the board.
2. From **Assets**, drag `Relay.jxl` into **Scene** once more. Select the new object in **Hierarchy**,
   press F2, name it `Drone`, and press Enter. Right-click **Sprite animation** and choose **Remove**.
3. In **Sprite**, set **UV rect** to `0.25, 0, 0.125, 0.125` and **Layer** to `1`. This picks the
   third picture across the top of the sheet and draws it over the tiles.
4. Under **Transform**, set **Position** to `-2.45, -2.575, 0`. Press Ctrl+S. Check **Game** again.
   The drone sits a little to the right and below the centre of the square so you can still read the zero.

<!-- screenshot: grid-sweeper-read-the-relay/drone: Drone above the bottom-left plate with the zero still visible; Grid Sweeper editing relay with Drone selected, Sprite expanded and Game visible, Midnight theme, 100 % scale -->
![The drone over the bottom-left square, with the zero still readable](images/grid-sweeper-read-the-relay/drone.jxl)

## Give the Drone a Board to Read

Open the sample's `assets/scripts` folder in your file manager. In your own project, open `scripts`
in **Assets**. Drag in just `Survey.cs` and `BoardView.cs`. Check that you have both files.
These are helpers. Only the flight controller you'll write next goes on an object.

- `Survey.cs` keeps the map, the marks you can see, and your charge. Double-click the file and
  find `CanStep`. A move needs power, a square sharing a side, and a destination you've cleared.
  A ping needs an unknown neighbour and at least three charge.
- `BoardView.cs` finds the 36 tiles by name, chooses a picture for each, and moves the drone.
  Look for `Entity.Find`. The script looks up names such as `A6` and `C5` exactly as you typed them.

Here are the two checks already in `Survey.cs`. Read them without adding them to your controller.
The symbol `&&` means both conditions have to hold.

```csharp
    public bool CanStep(int cell) =>
        State == Result.Flying && Charge > 0 && cell >= 0 && cell < Cells && Adjacent(Position, cell)
        && At(cell) != Tile.Unknown && At(cell) != Tile.Broken;

    public bool CanPing => State == Result.Flying && Charge >= PingCost && Count(Position, Tile.Unknown) > 0;
```

## Write the Flight Controller

Choose **Assets > Create > Script...**. Name it `Flight`, choose `scripts` for **Location**, and
press **Create**. Double-click `Flight.cs`. Replace the template with the following pieces, in order,
and save once you've added the last one. This version lets you fly straight away. The finished
sample's `Flight.cs` also needs the menus you'll add in the next lesson.

### Start a Flight

`OnStart` connects the board to the object carrying this script. Route zero means Relay. Every
fresh flight creates a new survey, then `Refresh` draws it. Leave the class open for the next piece.

```csharp
using Conjure;

namespace Game;

// One behaviour on the drone handles each press once, even if several keys arrive together.
public sealed class Flight : ScriptBehaviour
{
    private Survey _board = null!;
    private BoardView _view = null!;

    protected override void OnStart()
    {
        _view = new BoardView(Entity);
        StartFlight(0);
    }

    protected override void OnReload()
    {
        OnStart();
    }

    private void StartFlight(int route)
    {
        _board = new Survey(route);
        Refresh();
    }
```

### Choose a Route

`Pressed` groups three ways to take the same step. `OnUpdate` checks for a new press each frame.
Keys **1**, **2**, and **3** start Relay, Spur, and Crossing. **R** restarts the current route.
Try tracing the **2** branch. It starts route 1 and returns before any movement can happen.

```csharp
    private static bool Pressed(Key arrow, Key letter, GamepadButton pad) =>
        (!UI.CapturesKeyboard && (Input.IsKeyPressed(arrow) || Input.IsKeyPressed(letter)))
        || (!UI.CapturesGamepad && Input.IsGamepadButtonPressed(0, pad));

    protected override void OnUpdate(float deltaTime)
    {
        if (!UI.CapturesKeyboard)
        {
            if (Input.IsKeyPressed(Key.Num1))
            {
                StartFlight(0);
                return;
            }
            if (Input.IsKeyPressed(Key.Num2))
            {
                StartFlight(1);
                return;
            }
            if (Input.IsKeyPressed(Key.Num3))
            {
                StartFlight(2);
                return;
            }
            if (Input.IsKeyPressed(Key.R))
            {
                StartFlight(_board.Route);
                return;
            }
```

### Ping Without Moving

Continue inside `OnUpdate`. The first brace closes the keyboard check. Once a flight ends, you can
still restart because the route keys come before this check. Space or gamepad X asks for a ping.
If there's nothing to find, the Console tells you why.

```csharp
        }
        if (_board.State != Result.Flying)
        {
            return;
        }
        if ((!UI.CapturesKeyboard && Input.IsKeyPressed(Key.Space))
            || (!UI.CapturesGamepad && Input.IsGamepadButtonPressed(0, GamepadButton.X)))
        {
            if (_board.Ping())
            {
                Refresh();
            }
            else
            {
                Log.Info(_board.Charge < Survey.PingCost ? "A ping costs 3 charge." : "No unknown squares beside you.");
            }
            return;
        }
```

### Choose One Neighbour

Keep typing inside `OnUpdate`. Moving up subtracts one from the row because row 1 is at the top.
An arrow, a letter key, or the controller's D-pad picks a neighbour. A click asks `BoardView` which
square lies under the pointer.

```csharp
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
```

### Take the Step and Print the Clues

`Step` applies the checks you read earlier. Only a successful step spends charge. The last method
puts the number of nearby breaks, remaining charge, cargo, and result in the Console. Include the
last brace to finish the class, then save.

```csharp
        if (_board.Step(target))
        {
            Refresh();
        }
        else
        {
            Log.Info("Choose a safe square beside the drone.");
        }
    }

    private void Refresh()
    {
        _view.Draw(_board);
        int cell = _board.Position;
        Log.Info($"{_board.Name} {Survey.Label(cell)}. Reading {_board.Reading(cell)}. " +
            $"Charge {_board.Charge}. Relics {_board.Collected}/{_board.Total}. {_board.State}.");
    }
}
```

## Attach and Try a Ping

1. Return to Conjure. Check **Console** for a successful compile or choose **Assets > Compile scripts**.
   If a line needs fixing, [open the error](first-csharp-script.md#compile-errors) before going on.
2. Select **Drone**, choose **Entity > Attach Script...**, choose **Flight**, and press **Attach**.
   Check that **Flight** appears once in the Inspector. Save with Ctrl+S.
3. In the [Console](editor-tour.md#console), clear **Search messages** and **Category**. In a narrow
   panel, click the magnifying glass to slide the search open, then click outside the empty search
   to close it. Tick **Info** under **Levels** and untick **Group duplicates** to read repeated flights
   in order.
4. Press **Play** and give **Game** focus. Look for Relay in the Console. You start on `A6` with a reading
   of zero, 16 charge, and no relics. Tap Space. You already know both neighbours, so nothing is spent.
5. Press Right once, then Up. The first step takes you to `B6`. The square above, `B5`, is still
   unknown, so the drone stays on `B6` with 15 charge. Now press Space. Charge drops to 12.
   You can see that `B5` is safe and `C6` is broken.

<!-- screenshot: grid-sweeper-read-the-relay/ping: a safe tile above the drone and a broken tile to its right after a ping; Grid Sweeper playing relay without menus after Right and Space, Drone selected, Game and Console visible, Midnight theme, 100 % scale -->
![The board after a ping, with the safe square above the drone and the broken one to its right](images/grid-sweeper-read-the-relay/ping.jxl)

## Fly All Three Routes

Press **R** to reset Relay. Readings count broken neighbours on the four sides, including known
breaks. When all the breaks have been found, every other neighbour is safe. If every unknown
neighbour must be broken to make the number, the survey marks them all. It checks old clues again
after each discovery.

Tap each key once. In this table, **Ping** means Space.

| From the start of Relay | What to check |
|---|---|
| Right, Ping, Up, Right | The relic on `C5` disappears. You have 10 charge and one relic. |
| Right, Ping | You're on `D5` with 6 charge. `D4` and `D6` are broken, so `E5` is safe. |
| Right, Up, Up | You're at `E3` with both relics and 3 charge. |
| Right, Up, Up | You reach `F1`. The Console says `Docked` even though charge is zero. |

Press **R** to restart Relay, then Right to reach `B6`. Replace the first Ping and Up with Left,
Up, Right. The zero on `A5` reveals `B5` for free. Follow the rest of the route to dock with
one charge to spare.

Use **2** and **3** to try the other boards. Both start at `C6`. Compare each group of presses with the sample's
`tests/flights.md` if you want to see which clue made a move safe.

| Board | Keys in order | Where to check your charge |
|---|---|---|
| Spur | Up, Ping, Up, Left, Left | First relic at `A4`, 13 charge |
| Spur | Right, Right, Right, Right, Ping, Right, Up | Second relic at `F3`, 4 charge |
| Spur | Left, Up, Up | Dock at `E1`, 1 charge |
| Crossing | Up, Ping, Up, Ping, Up, Left, Left | First relic at `A3`, 20 charge |
| Crossing | Right, Right, Up, Ping, Up, Right | Second relic at `D1`, 12 charge |
| Crossing | Left, Down, Down, Right, Right, Ping, Down, Right | Third relic at `F4`, 2 charge |
| Crossing | Down, Down | Dock at `F6`, 0 charge |

Press **Stop**. Check that the drone is back over `A6`. Play changed the running game,
and your saved board is ready for another flight. Continue with
[Give the Flight a Voice](grid-sweeper-give-the-flight-a-voice.md) to put the clues on screen.

## Fly With an Agent

Start from the saved 36-cell scene in an editor running [with scripting](driving-the-editor-from-an-agent.md).
Send these requests one at a time.

```text
{"id":71,"cmd":"entity.create","args":{"name":"Drone","kind":"sprite","texture":"assets://Relay.jxl","position":[-2.45,-2.575,0]}}
{"id":72,"cmd":"component.remove","args":{"entity":"Drone","type":"sprite_animation"}}
{"id":73,"cmd":"component.set","args":{"entity":"Drone","path":"sprite.uvRect","value":[0.25,0,0.375,0.125]}}
{"id":74,"cmd":"component.set","args":{"entity":"Drone","path":"sprite.layer","value":1}}
```

Send `script.write` three times. Set `path` to `Survey.cs`, `BoardView.cs`, then `Flight.cs`, with
the complete text of each file as the JSON string `source`. For Flight, join just the five controller
pieces on this page. Send `script.compile` with `{}`, check `succeeded` is true, then send
`script.reload` with `{}`.

```text
{"id":80,"cmd":"script.attach","args":{"entity":"Drone","className":"Game.Flight"}}
{"id":81,"cmd":"scene.save","args":{}}
{"id":82,"cmd":"play.start","args":{"requireScripts":true}}
{"id":83,"cmd":"play.pause","args":{}}
{"id":84,"cmd":"play.step","args":{"fixedSteps":1}}
```

### Send One Key Press

The last request gives the drone a frame to start. While the editor is paused, the game
can miss a key press if you wait for a reply before stepping. Save these four lines together
in `right.jsonl` beside your `.cnjr` file. The editor can then step as soon as it gets the
press and again when it gets the release.

```text
{"id":85,"cmd":"input.inject","args":{"key":"RIGHT","action":"press"}}
{"id":86,"cmd":"play.step","args":{"fixedSteps":1}}
{"id":87,"cmd":"input.inject","args":{"key":"RIGHT","action":"release"}}
{"id":88,"cmd":"play.step","args":{"fixedSteps":1}}
```

Send the file as one request. Check that `result.succeeded` is `4` and `result.failed` is `0`
before asking for the drone's position.

```text
{"id":89,"cmd":"editor.exec_file","args":{"path":"right.jsonl"}}
{"id":90,"cmd":"entity.get","args":{"entity":"Drone"}}
```

Check that the drone moved one metre right from `A6` to `B6` at `-1.45, -2.575, 0`. For a ping,
change both occurrences of `RIGHT` to `SPACE` in the file, save it, and send the last two requests
again with new IDs. The drone's position should stay the same. Send `play.stop`
with `{}` and read Drone again. It should be back over `A6`, with X at `-2.45`.
<!-- doc-content:body:end -->
