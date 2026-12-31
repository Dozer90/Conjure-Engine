[Create with Conjure](index.md)

# UI without a camera
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A title screen or a menu often needs no 3D scene at all: just the UI. Conjure lets a scene with no camera show its
game UI. Where no camera draws the game's picture, the picture is cleared to black and the game UI is drawn over it.

This works the same in the editor and in your [exported game](exporting.md): a scene with no enabled camera
component, or a game with no startup scene, shows its screens on black.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Making a UI-only scene

1. Make a scene with no camera, or disable the entities that have one.
2. Give an entity a script that shows a screen in its `OnCreate`
   ([Showing a screen and handling a button](showing-a-screen.md)).
3. Press Play, and click the **Game** tab.

The Game panel shows the screen on black, and its buttons take clicks as they do over a scene.

<!-- screenshot: ui-without-a-camera/game-panel: the Game panel while playing a scene with no camera, showing the score display of the UI documents page on its own dark panel, with no "No camera" notice; a project with that document as assets/ui/hud.ui.json, registered as Hud, a scene with no camera component and one entity whose script shows Hud in OnCreate, the scene saved, F5 pressed, Game tab clicked; Midnight theme, 100 % scale, window 1920x1080 -->
![The score display in a scene without a camera](images/ui-without-a-camera/game-panel.jxl)

## The Game panel

While you edit, a scene with no camera shows the notice
**No camera shows the game: give an enabled entity a camera component** in the Game panel. The game UI exists only
while the game plays, so there is nothing else to show.

While the game plays, the Game panel shows the game's picture whenever the game UI drew in it, camera or not. The
notice shows only when nothing draws the game: no camera, and no screen shown.

> [!NOTE]
> A screen with a transparent root panel shows black wherever none of its elements draw. Give the root a `colour` if
> you want a background ([UI elements](ui-elements.md#panel)).

## Screenshots of a game with no camera

An agent takes a picture of the game with the `view.screenshot` command and the camera `"game"`. While a game with
no camera plays, that picture is the game UI alone:

- It is the size of the Game panel's picture, or of the window in a headless editor. The `width` and `height` you
  ask for are not used. The answer's `width` and `height` give the picture's real size.
- The Game panel must be showing. If it is closed or behind another tab, the game UI has no picture, and the command
  fails.
- The command fails with `STALE_STATE` if, while it waits, the game stops, the game UI stops drawing, or the Game
  panel is hidden.

With an enabled camera, `"camera":"game"` shows the scene with the visible game UI laid out for the requested
picture size. Add `"gameUi":false` to see the scene alone. Without a camera, that option fails with
`COMPONENT_NOT_FOUND`.

## Counting UI-only pictures

The editor command `profiler.frame_stats` answers, in its `renderer` section, `uiOnlyViews`: the number of game
pictures in the last frame that no camera drew into, each cleared to black and given only the game UI. These are not
counted in `viewsRendered`, which counts camera views.

If you build Conjure from source, [Running the game UI](../handbook/engine/ui/guides/running-game-ui.md) explains how
the engine draws the game UI with no camera.
<!-- doc-content:body:end -->
