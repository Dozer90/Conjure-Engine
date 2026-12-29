# Grid Sweeper

Open **Grid Sweeper.cnjr** and press **Play**. Give **Game** focus and choose **Relay**, **Spur**, or
**Crossing**. Fly to every gold relic and then to the green dock. Watch your charge and relic count
above the board. The line below it explains the current reading or why a move is blocked.

| Action | Controls |
|---|---|
| Step onto a safe square beside you | Arrow keys, WASD, D-pad, or click a square with a white tab |
| Ping | Space, gamepad X, or **Ping · 3** |
| Pause | Escape, Start, or **Pause** |
| Pick a menu item | Arrows, WASD, or D-pad, then Enter or gamepad A. You can also click. |
| Go back from a card | Escape or gamepad B |
| Adjust volume in Settings | Left or Right in steps of 5%, or drag |

**Settings** starts at 60%. Your choice applies to the five sound effects for this session.
The sounds load in the background. If you make a move before its sound is ready, that move stays silent.
**Back** returns to the title or to the paused flight. From **Paused**, choose **Resume** to keep
flying, **Restart** for a fresh battery and board, or **Title** to abandon the flight.
After docking, **Next Flight** takes you to the next board. **Retry** flies the same board again.
After Crossing or a loss, choose **Retry** or **Title**.

A step costs **1 charge**. Each number counts broken squares above, below, left, and right. The drone
marks breaks with a split bar and safe squares with a ring when the numbers settle the answer.
**Ping** costs **3 charge** and reveals the remaining unknown neighbours. Sometimes going around costs less.
Waiting or trying a blocked step costs nothing. You can dock on your last charge.

Relay starts at A6 in the bottom left. Its zero clears A5 and B6. The tabs on those squares point back
to the drone. The relics are at C5 and E3, the dock at F1. See [flight records](tests/flights.md) for
all three solutions and the clues that make them possible.

## Board and scripts

The orthographic camera sees 16 by 9 metres. At 1280 × 720 each metre spans 80 pixels. A1 is one metre
square, centred at pixel (440, 156). The camera sits 0.05 metres below the board centre to leave room for
the controls below it.

`assets/scripts/Survey.cs` holds the three maps and flight rules. `BoardView.cs` picks cells and draws
the visible clues. `Flight.cs` runs on the Drone object and handles one turn per press.
`FlightHints.cs` describes visible marks and `FlightSounds.cs` plays the cues. The six UI documents
in `assets/ui/` share a registry. The end cards open over the last reading, just like Pause.
If you change a UI contract, run `ui.generate` again before compiling the scripts.

## Make a fresh copy from commands

Use an editor with scripting, game UI input from `input.inject`, and slider sizing and colour support.
The recipe compiles the included C# code with the .NET 10 SDK and runs it.

1. Copy `inputs/` (both JPEG XL files and the whole `ui/` folder) and `commands/` into
   an empty folder. Use that folder as the working directory. Leave `grid_sweeper/` for the editor to create.
2. Run your Conjure editor command-line executable with
   `--headless --dotnet --offscreen --audio off --exec commands/build_drone_relay.json --out replies.json`.
   If you run from a different directory, use absolute paths for the command and reply files. In your copy
   of the commands, change the first two `path` values to the same absolute path for the new
   `grid_sweeper/` folder. Use forward slashes. Leave `${project}` in the import paths.
3. Check that each reply with a request ID has `"ok": true` and that `compile` reports `"succeeded": true`.
   After the scene reopens, `objects` lists 39 objects and `cells` lists 36 prefab instances with positions
   and sprite frames. The recipe starts Play and sends Enter for Relay, then Right. Check the drone's
   position in `at-B6` for (−1.45, −2.575) and in `back-at-A6` after Stop for (−2.45, −2.575).
   Open `grid_sweeper/Grid Sweeper.cnjr` to fly it yourself.

The editor makes `assets/prefabs/Cell.prefab.json` from A1 and keeps A1 as the first instance.
Each of the other 35 placements supplies a name, position and fixed object ID. The editor assigns
fresh IDs to imported pictures. Keep the `.meta` files with their assets when moving a project.

## Export and check a flight

Export into a new folder with **File > Export...** or `project.export`. Leave **Check Game Startup**
on. The game uses the .NET 10 runtime on the destination computer. Keep the whole
export folder together. Start the game there and choose **Relay**.

In a source build with the default features, the .NET SDK, samples, and tests enabled, run
`ctest --test-dir <build> -R "^samples[.]games[.]grid_sweeper" --output-on-failure`.
The checks work on temporary copies.

- The 600-frame replay runs out of charge, retries, and docks on the last charge. The script
  reports each reset, ping, pickup, and outcome to the check registry in the test build only.
  The replay checks the screens and the drone's position as well as those eight records.
- The detour saves one charge. The controls check follows a mouse press and release, gamepad
  navigation through Pause and Settings, and a return to flight without an extra step.
- The nightly export check needs the editor, runtime, and Python. It starts the exported game
  with scripting enabled and checks that it reaches the title and runs for 120 frames.

After a change to component registration, review the recorded hash. Set `CONJURE_RECORD_HASHES=1`
for just `samples.games.grid_sweeper`. Two runs with inline jobs and a third with two workers must
agree before the check writes one world hash to `tests/recorded_hashes.json`.
That run fails deliberately. Inspect the change, unset the variable, and repeat the check.

## Art and sound

The sample includes all its assets. Both pictures are original to Grid Sweeper. The five sound effects
come from Conjure's Starter collection.

| File under `assets/` | Use |
|---|---|
| `Dishes.jxl` | 1280 × 720 background at 80 pixels per metre |
| `Relay.jxl` | 1024 × 1024 sheet of 8 × 8 frames at 128 pixels per metre, one frame per square |
| `Starter/Sounds/` | Step, Switch for a ping, Pickup, Win, and Lose |

Each square shows one frame of the sheet. The editor adds Sprite Animation when it creates a sprite
from a sheet. The command file removes that component so the square stays on the chosen frame.
