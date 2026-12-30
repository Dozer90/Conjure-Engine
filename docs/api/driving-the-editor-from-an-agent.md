[Create with Conjure](index.md)

# Driving the Editor from an Agent
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
An agent can open the editor without a window, play a scene, press a key, and check how far a character
moved. Here is one session from a game called Lantern Run. You can follow the same steps in a copy of
your project.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Start the editor

In this example the working folder contains a project folder called `Demo`. Its startup scene has a
character called `Runner` that walks when you hold W, one camera named `Camera`, and a [game
UI](showing-a-screen.md) that shows the score. There is a sound file called `bell.wav` beside
`Demo/Demo.cnjr`. Use your own names, movement key, and file.

> [!CAUTION]
> Only use `--trust-project` for a project you trust. Its scripts can run on your computer. This flag gives
> permission for this run only. Work on a copy because commands such as `asset.import` write files.

Start the installed editor from your agent. On Windows, give it the path to `conjure_editor_cli.exe`.
These are the arguments, split here for reading. Pass them together on one command line.

```text
--headless --ai-stdio --dotnet --user-config agent-config --trust-store agent-trust.json
--project Demo --trust-project --ai-port 0 --audio null --offscreen --software-adapter --rhi d3d12
```

- `--headless` runs without a window. Add `--dotnet` to run your C# scripts. Without it, even compiled
  scripts can sit idle. The player you [export](exporting.md) uses `--scripting` to run scripts headlessly.
- `--user-config` and `--trust-store` keep the agent's settings and trust decisions separate from yours.
  Give each agent its own folder and file.
- `--ai-stdio` lets the agent send commands through the editor's standard input and read replies from
  standard output. Read the log from standard error separately. `--ai-port 0` turns off the network listener.
- `--audio null` keeps the session silent. The last three options let the editor draw pictures without
  a window on Windows. You can leave them out if you need only the numbers.

## Send the first two lines

Write one line of JSON, including the newline, and flush the input. Read one line at a time until the
reply with the same `id` arrives. Only then send the next line. This rule applies to every block below.

```text
{"id":1,"cmd":"session.hello","args":{"clientName":"Lantern Run"}}
{"id":2,"cmd":"editor.schema","args":{}}
```

The first line introduces the agent. A line with `"event":"client.connected"` arrived before the reply
with `"id":1`. Keep reading past events. For a reply with `"ok":true`, look in `result`. If `ok` is
`false`, read `error.code` and `error.message` before going on.

The second reply is the catalogue of commands this editor understands. Look up a command's `args` to see
which arguments it needs and `result` to see what it returns. The catalogue can be long. Read the whole
line.

## Compile the game scripts

```text
{"id":3,"cmd":"script.compile","args":{}}
{"id":4,"cmd":"script.reload","args":{}}
```

Check that the compile succeeded before asking the editor to load it. If it failed, read the diagnostics
and correct the scripts. An editor running without a window waits for these commands after you change a
script. [Your first C# script](first-csharp-script.md) covers the SDK and attaching a script.

## Give a sound to an entity

```text
{"id":5,"cmd":"asset.import","args":{"source":"bell.wav","destination":"assets://audio/bell.wav"}}
{"id":6,"cmd":"entity.create","args":{"name":"Chime","kind":"sound"}}
{"id":7,"cmd":"component.set","args":{"entity":"Chime","path":"audio_source.clip","value":"209a68c6-097c-40fd-9a17-a7266e0d8288"}}
```

The first line copies the sound into the project's assets. The second creates a sound source. In the
third, **replace the long id in `value` with the `uuid` from the import reply**. The source's Clip field
takes the file's UUID. The path and the new entity's `guid` have different jobs.

The new entity is in the open scene. This example leaves that scene unsaved. The imported file stays in
the project.

## Walk for twenty steps

```text
{"id":8,"cmd":"play.start","args":{"requireScripts":true}}
{"id":9,"cmd":"play.pause","args":{}}
{"id":10,"cmd":"component.get","args":{"entity":"Runner","path":"transform.position"}}
{"id":11,"cmd":"input.inject","args":{"key":"W","action":"press"}}
{"id":12,"cmd":"play.step","args":{"fixedSteps":20}}
{"id":13,"cmd":"input.inject","args":{"key":"W","action":"release"}}
{"id":14,"cmd":"play.step","args":{"fixedSteps":1}}
{"id":15,"cmd":"component.get","args":{"entity":"Runner","path":"transform.position"}}
```

`requireScripts` stops Play if an attached script cannot run. Check `scriptHost` and `nonRunningScripts`.
Here they were `DOTNET` and `0`. If the reply says `NULL_HOST`, restart the headless editor with `--dotnet`.

The first position read gave `[0.0,0.0,-0.0]`. The agent pressed W, stepped the game, released W, and
stepped once more so the game saw the release. The last position was `[0.0,0.0,-1.6000003]`. The runner
had moved about 1.6 metres along negative Z.

Use `fixedStepIndex` to count the steps. During request 12 it went from 1 to 21 while `simulationFrame`
went from 1 to 2. A frame can contain many steps. These numbers use the default time scale.

## Start from the Scene View

To try the spot at the centre of the editor's view, send this instead of request 8.

```text
{"id":8,"cmd":"play.start","args":{"fromHere":true,"requireScripts":true}}
```

The [Play from Here](editor-tour.md#play-from-here) rules give an active Character Controller priority.
Otherwise, select one dynamic Rigid Body with a solid collider and no joints. It keeps its rotation.
With neither, the game camera moves. If placement fails, read the reason before trying again.
Stop restores the scene and applies any pinned changes.

Check `result.placed` for the object's `guid`, `name` (its `guid` if unnamed), and `kind` (`"character"`,
`"rigid_body"`, or `"camera"`). These identify the object before a script can rename or remove it.

Omit `fromHere` or set it to `false` for an ordinary start. Its reply has no `placed` field.

## Press a game menu button

If your game opens on a menu, choose a button before trying to walk. With the button in focus, send
`input.inject` with `{"key":"ENTER"}` as the arguments. For a controller, use `{"gamepadButton":"A"}`.
The default action is a tap. A successful reply means the editor accepted the input. Allow a few
frames for the release, which is when the button clicks.

To click a button centred at (640, 360), send `{"button":"LEFT","position":[640,360]}` as the arguments.
Measure in logical units from the top left of the editor window. Include the offset of the Game panel's
picture. If you omit the position, the tap uses the last position you sent, even if you move your mouse.

The input goes to the game, so it cannot press a button in the editor. A press that the game menu takes
won't also move your character. Use `input.clear` to cancel a pending tap and release held controls.

## Take a picture of the scene and one of the score

```text
{"id":16,"cmd":"view.screenshot","args":{"path":"world.png","camera":"game","gameUi":false,"width":960,"height":540,"waitFrames":3}}
{"id":17,"cmd":"entity.set_enabled","args":{"entity":"Camera","enabled":false}}
{"id":18,"cmd":"play.step","args":{"fixedSteps":1}}
{"id":19,"cmd":"view.screenshot","args":{"path":"hud.png","camera":"game","waitFrames":4}}
{"id":20,"cmd":"entity.set_enabled","args":{"entity":"Camera","enabled":true}}
```

To check the score at 960 × 540, leave out `"gameUi":false` in request 16. The `"game"` camera and a
camera named by its entity include the visible game UI by default. The editor lays it out for the requested
picture size without resizing the Game panel. The default `"editor"` camera and the ambient occlusion
view leave the game UI out.

As written, request 16 saves just the scene in `world.png`. Requests 17 to 20 are only for a separate
picture of the UI on black. They switch off the only camera during Play, advance one step, take
`hud.png`, and switch the camera back on. The editor supplies this picture's size, 1280 × 720 in this
session. Both files go into `Demo`.

Only do this when switching off that entity is safe. It also stops its scripts and disables its children.
Restore it even if the picture fails. The two pictures are from different moments. See
[UI without a camera](ui-without-a-camera.md#screenshots-of-a-game-with-no-camera) for the limits.

## Stop

```text
{"id":21,"cmd":"play.stop","args":{}}
```

Wait for the reply, then close the editor's standard input and wait for the process to finish.
[Play and Stop](editor-tour.md#what-play-and-stop-do-to-your-scene) explains which edits survive.
<!-- doc-content:body:end -->
