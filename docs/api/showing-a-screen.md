[Create with Conjure](index.md)

# Showing a screen and handling a button
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Your C# scripts drive the game's UI: they write the values a screen shows, choose which screen the player sees, and
run code when the player clicks a button. This page shows how, with the score display of
[UI documents](ui-documents.md#a-whole-document): its contract is `ScoreHud`, with the properties `Score`, `MaxScore`
and `Paused` and the event `PauseRequested`.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Before you start

Your project needs four things before a script can show a screen:

1. A [UI document](ui-documents.md), such as `assets/ui/hud.ui.json`.
2. A [UI registry](ui-registry.md) that lists it, with the name your scripts will use, such as `Hud`.
3. The [generated UI code](generated-ui-code.md) for your documents and registry: generate it again whenever you
   change a contract or the registry.
4. Your scripts compiled, which the editor does by itself after you save one or generate the UI code. [Your first C#
   script](first-csharp-script.md) explains scripts, compiling and attaching.

## A script that shows a screen

This script shows the score display, writes a score, and pauses when the player clicks the button:

```csharp
using Conjure;

namespace Game;

public sealed class ScoreKeeper : ScriptBehaviour
{
    private UiSubscription _pause;

    protected override void OnCreate()
    {
        ScoreHud hud = UI.Instances.Hud;
        hud.Score = 120;
        _pause = hud.PauseRequested.Subscribe(this, OnPauseRequested);
        UI.ShowScreen(hud);
    }

    protected override void OnDestroy()
    {
        _pause.Dispose();
    }

    private void OnPauseRequested(in ScoreHud.PauseRequestedArgs args)
    {
        ScoreHud hud = UI.Instances.Hud;
        hud.Paused = true;
    }
}
```

Attach it to an entity in your scene and press Play. The screen shows **Score 120**; click the button and it shows
**Paused**.

<!-- screenshot: showing-a-screen/paused: the Game panel while playing, showing the score display with "Score 120" and "Paused" after its red button was clicked; a project with the UI documents page's example as assets/ui/hud.ui.json, registered as Hud, the generated UI code, and this page's ScoreKeeper script compiled and attached to an entity, the scene saved, F5 pressed, Game tab clicked, the red button clicked once; Midnight theme, 100 % scale, window 1920x1080 -->
![The score display after a click on its red button, showing Paused](images/showing-a-screen/paused.jxl)

## Reaching a screen

`UI.Instances` holds every screen of your [registry](ui-registry.md) by its name: the entry `Hud` is
`UI.Instances.Hud`. Its type is the contract's type, `ScoreHud`, which the editor generates from the document.

The screens exist as soon as the game starts, before any script's `OnCreate`, so you can use them from `OnCreate`
on. They start hidden.

Each use of `UI.Instances.Hud` looks the screen up. In code that runs every frame, put it in a local variable once
and use that.

`IsValid` tells you whether the screen is there and matches your generated code:

```csharp
ScoreHud hud = UI.Instances.Hud;
if (!hud.IsValid)
{
    return;
}
```

`UI.Instances.Get<ScoreHud>("Hud"u8)` finds a screen by its name as UTF-8 bytes, the same screen as
`UI.Instances.Hud`. A name the registry does not have gives a value whose `IsValid` is `false`.

## Writing values

Each property of the contract is a C# property:

```csharp
hud.Score = 1250;
hud.MaxScore = 2000;
bool paused = hud.Paused;
```

The screen sees all of a frame's writes together, before that frame is drawn: values you write in `OnUpdate` or
`OnLateUpdate` show in the same frame. Reading a property gives the value you wrote last, even in the same frame.

A property the document marks `"out"` has no setter: only the screen writes it
([Generated UI code](generated-ui-code.md#what-the-code-holds)).

## Showing a screen

`UI.ShowScreen(hud)` chooses the base screen. A menu can sit above it.

- Showing a screen hides the one shown before. The hidden screen keeps its values, so you can show it again later.
- Showing the screen that is already shown changes nothing.
- A request from `OnUpdate` takes effect before that frame is drawn.

### Open And Close Menus

`UI.PushModal(UI.Instances.Pause)` adds a menu over the screen. Showing a different base screen keeps the menus.
`UI.PopModal()` closes the top menu and returns `false` if there is none. Pass the expected menu, as in
`UI.PopModal(UI.Instances.Pause)`, to close it only if it is on top. Each call takes earlier requests in the
same frame into account. `UI.Hide` on a menu closes it and the menus above it. You can open up to 16 menus
at once, with each instance on the stack only once.

[Making Game Menus](game-menus.md) shows how to pause time, handle Back, and keep Settings available from two
different screens.

## Handling a button

A click on a button raises the event its route names ([Routes](ui-documents.md#routes)). Subscribe a method of your
script to the event:

```csharp
_pause = hud.PauseRequested.Subscribe(this, OnPauseRequested);
```

The first argument is the script that owns the subscription, almost always `this`. The method takes one argument,
`in`, of the event's `Args` type, which the generated code nests in the contract's type:

```csharp
private void OnPauseRequested(in ScoreHud.PauseRequestedArgs args)
{
    // args.Info.Instance: the screen that raised the event
    // args.Info.Player: the player whose UI raised it, 0 to 3, or 255 when the screen belongs to no one player
    // args.Info.Method: UiChangeMethod.DIRECT for a click
}
```

Use `args` only while your method runs.

Your method runs once for each click, in the frame of the click, before any script's `OnUpdate`. It runs whether your
script is enabled or not.

### Ending a subscription

`Subscribe` returns a `UiSubscription`. A subscription lasts until one of these happens:

- You call its `Dispose()`. Calling it again does nothing. A click already waiting in this frame is skipped.
- The script that owns it is destroyed, or play stops.
- The screen is gone.

`IsActive` is `true` while the subscription still runs your method.

### After a reload

When you compile your scripts while the game plays, the reload drops every subscription. `OnCreate` does not run
again, so subscribe again in `OnReload`:

```csharp
protected override void OnCreate()
{
    Subscribe();
}

protected override void OnReload()
{
    Subscribe();
}

private void Subscribe()
{
    ScoreHud hud = UI.Instances.Hud;
    _pause = hud.PauseRequested.Subscribe(this, OnPauseRequested);
}
```

[Change it while it runs](first-csharp-script.md#change-it-while-it-runs) explains what else a reload keeps and
starts again.

### When your method throws

When your method throws an exception, the Console shows an error naming the method, its script and the exception:

```text
UI event handler Game.ScoreKeeper.OnPauseRequested of Game.ScoreKeeper threw: System.NullReferenceException: ...
```

The game keeps running. When the method throws three times in a row, the subscription stops and the Console warns:

```text
UI event handler Game.ScoreKeeper.OnPauseRequested of Game.ScoreKeeper disabled after 3 consecutive faults
```

Only that subscription stops: your script's other methods and subscriptions keep running. A call that does not throw
starts the count again. To run the method again, fix it and compile: `OnReload` subscribes again.

## When a call throws

| Exception | Why | What to do |
|---|---|---|
| `UiInstanceNotAliveException` | The screen is gone, or the registry has no screen of that name. | Check `IsValid` first, and the names in the registry. |
| `UiContractMismatchException` | The document's contract changed after the code was generated. The message names the members that differ. | [Generate the UI code](generated-ui-code.md) again and compile. |
| `ArgumentException` | A string longer than 64 KiB was written to a `STRING` property. | Write shorter text. |
| `InvalidOperationException` | `Subscribe` was given a script that is destroyed. | Subscribe from a live script. |

Use the UI from your scripts' methods only, not from threads of your own.

## When Play starts the game UI

When you press Play, the editor starts the game UI before anything else runs:

1. It keeps a copy of your scene, as Play always does.
2. It reads the project's [registry](ui-registry.md) and creates every `STARTUP` screen, hidden.
3. Your scripts start: `OnCreate` finds every screen in `UI.Instances`.

When you press Stop, every script's `OnDestroy` runs first, so it can still reach the screens; then the game UI
stops and the screens are removed. Each Play is a new game: the screens start again from their documents, with their
default values. A document you change while the game plays reaches the game at the next Play.

Without a registry in the project's settings, Play creates no screens, and `UI.Instances` finds none.

### When the game UI cannot start

If the registry cannot be used, Play does not start and the editor stays in edit mode. The Console warns
`ui: play.start failed:` with the reason, which begins `play.start: the game UI did not start:`. An agent that sends
`play.start` gets one of these codes:

| Code | Why |
|---|---|
| `ASSET_NOT_FOUND` | The project's `ui.registry` names a file that is not an asset of the project. |
| `IO_ERROR` | The file cannot be read, or it is not a UI registry. |

Fix the registry, or the **Registry** setting in [Project Settings](project-settings.md#ui), and press Play again.

A registry that works but lists a document that does not load still starts: the Console shows
`ui: 'Hud' of the UI registry creates no instance:` with the reason, and that screen is missing. The other screens
are created.

### In your exported game

An [exported game](exporting.md) creates its `STARTUP` screens as it starts, before its startup scene loads, so its
scripts find them in `OnCreate` too. A game with no startup scene creates them as well, and a scene with no camera
still shows them ([UI without a camera](ui-without-a-camera.md)).

If you build Conjure from source, [Running the game UI](../handbook/engine/ui/guides/running-game-ui.md) explains how
the engine runs screens and events.
<!-- doc-content:body:end -->
