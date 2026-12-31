[Create with Conjure](index.md)

# Prove the Game Travels
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
By the end of this lesson, you'll be able to close Conjure, open a copy of Grid Sweeper in another
folder, and dock on your last charge. You'll also know which folder to send to a friend and what
they need to play.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Fly From a Fresh Start

Start with the game you saved in [Give the Flight a Voice](grid-sweeper-give-the-flight-a-voice.md).
Stop Play, press Ctrl+S, and reopen your project. This checks that you've saved everything the
game needs to start.

1. Look in **Game** for the six rows of tiles. The drone should be over `A6` and the two relics
   on `C5` and `E3`. If another scene opens, check **Window > Project Settings > Project**.
   **Startup scene** should be `scenes/relay.scene.json`.
2. Press **Play**, give **Game** focus, and choose **Relay**. Press Right, then Left. Repeat
   that pair seven more times. On the last return to `A6` you should see **Out of Charge**.
3. Choose **Retry**. Check for 16 charge and both relics. Fly the
   [two-ping route](grid-sweeper-read-the-relay.md#fly-all-three-routes) from the beginning.
   Pause at `C5` using the game's **Pause** button. Check for 10 charge. Choose **Resume** and
   finish the route. At `F1`, **Docked** should say “Both relics aboard, no charge to spare.”
4. Press **Stop** in the editor. The drone should be back at `A6`. Your friend will start at
   the title and choose a flight.

## Choose an Icon

If you like the Conjure icon, you can go straight to [Export the Game](#export-the-game).
To give your game its own picture, make a square PNG at least 256 pixels across. Try a single
bright relic against a dark background. A whole board is hard to recognise at icon size.

1. Name your picture `Relic.png` and drag it into the top of **Assets**.
2. Open **Window > Project Settings > Project**. Under **Icon**, click **Choose Picture...**
   and pick `Relic.png`.
3. Check the smallest preview. Can you still recognise the relic? Try **Rounded** and **Circular**
   under **Preview** to see how the corners might look. The export keeps the square picture.

<!-- screenshot: grid-sweeper-prove-the-game-travels/icon: the Icon setting and the small previews beside the chosen picture; Grid Sweeper with Play stopped, Project Settings on Project, Midnight theme, 100 % scale -->
![Project Settings with a gold relic as the game's icon, large and in three smaller previews](images/grid-sweeper-prove-the-game-travels/icon.jxl)

## Export the Game

Use the installed editor on the same operating system as your friend. Keep the
[.NET 10 SDK](getting-conjure.md#the-net-10-sdk) you used for the drone scripts.
The export builds them again.

1. Close Project Settings if it's open. Choose **File > Export...**. In **Folder**, enter the
   full path of a new folder called `First Flight` outside your project.
   Leave **Name** empty and **Append Current Timecode** off.
   This puts the game directly in `First Flight` under its project name.
   Under **Platform Target**, choose your system, such as **Windows (Direct3D 12)**.
2. Tick **Check Game Startup** and press **Export**. Watch for the startup check. It runs the
   game for 60 frames without a window or sound. It can't tell you whether the controls feel
   right or whether you can hear a pickup.
3. When the export finishes, read any warnings. Open `First Flight` in your file manager.
   Look for `Grid Sweeper.exe` on Windows or `Grid Sweeper` on Linux, alongside `project.json`.
   If you chose a picture, check `cooked/icons/256.png`. See
   [Your Game's Icon](exporting.md#your-games-icon) for the Windows program and Linux launcher.

<!-- screenshot: grid-sweeper-prove-the-game-travels/export: the completed export with the startup check and size visible; Grid Sweeper exported to First Flight with Check Game Startup on, Midnight theme, 100 % scale -->
![The finished export: every step ticked, the final checks too, and the size below](images/grid-sweeper-prove-the-game-travels/export.jxl)

### If the Export Stops

Read the last line of the failed step in **Export**. Choose **Go to Log File** when available
to find `.conjure/logs/export.log` in your project. If the startup check asks whether to keep
the game, choose **Discard** to leave the earlier export in place. Find the message in
[When an Export Fails](exporting.md#when-an-export-fails) or
[Checking That the Game Starts](exporting.md#checking-that-the-game-starts), fix the problem,
and export again.

## Play the Copy

Close the editor. Copy the **whole** `First Flight` folder somewhere else, such as your desktop.
Open that copy and run the program with the game's name. It looks beside itself for `project.json`.

Choose **Relay**. Try clicking `B6`, then press Space. Check for 12 charge and a break at `C6`.
Press Up, then Right. Listen for the pickup on `C5`. Continue from the second row of the
[Relay route](grid-sweeper-read-the-relay.md#fly-all-three-routes) and check the ending again.

Zip the whole folder and ask your friend to extract it before playing. With the default
**Framework-dependent** export, they need the **.NET 10 Runtime** for the scripts. They can
play without Conjure or the SDK. If the game won't start, see
[Running the Exported Game](exporting.md#running-the-exported-game).

## Check and Export With an Agent

Start with the saved scene open in the installed editor. Ask your agent to
[send one request at a time](driving-the-editor-from-an-agent.md#send-the-first-two-lines).

```text
{"id":120,"cmd":"scene.query","args":{"with":["prefab_instance","sprite"],"limit":36}}
{"id":121,"cmd":"play.start","args":{"requireScripts":true}}
{"id":122,"cmd":"play.pause","args":{}}
{"id":123,"cmd":"play.step","args":{"fixedSteps":1}}
```

Check that `result.total` in the first reply is `36` and Play starts successfully. The editor
pause lets the agent advance the game one step at a time. Use the
[four-line command file](grid-sweeper-read-the-relay.md#send-one-key-press) for each key below.
Set the same key for the press and release, save the file, and wait for all four commands to
succeed before sending the next key.

1. Use `ENTER` to choose Relay. Send `RIGHT` and `LEFT` eight times each, alternating the two.
   Use `ENTER` again to choose **Retry**.
2. Send each key in the two-ping route, using `SPACE` for Ping. After the last step, ask
   `entity.get` for `Drone`. Its position at `F1` should be `2.55, 2.425, 0`.
3. Send `play.stop` with `{}`. The same `entity.get` request should now give `-2.45, -2.575, 0` at `A6`.

If you imported `Relic.png` at the top of **Assets**, set the icon with the first line below.
Otherwise skip it. Replace `OUTPUT_FOLDER` with the full path of a new folder, using forward slashes.

```text
{"id":200,"cmd":"project.set_settings","args":{"settings":{"icon":"assets://Relic.png"}}}
{"id":201,"cmd":"project.export","args":{"directory":"OUTPUT_FOLDER","checkStartup":true}}
```

If the startup check fails, read `startupCheck` in the error details. On success, read
`result.warnings`. In `result.startupCheck`, look for `status` set to `passed`, `frames` set
to `60`, `scene` set to `loaded`, and `scripts` set to `started`. `result.runtimePath` names the program.
Copy the folder in `result.directory` and [play the copy](#play-the-copy) yourself.
<!-- doc-content:body:end -->
