[Create with Conjure](index.md)

# Making Game Menus
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Give the player a title screen, a timed round, and a chance to try again. During the round they can pause, change
the music volume, and go back to exactly where they left off. The title screen opens the same settings, so there
is only one volume to keep track of.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Set Up One Scene

Start with a new project, or one with no other game UI. The script needs the
[.NET SDK](first-csharp-script.md#install-the-net-sdk). Keep one scene open throughout the game. You can use
an empty scene, even [without a camera](ui-without-a-camera.md). The example changes screens inside that scene.

Save the following five [UI documents](ui-documents.md) and the registry in `assets/ui/`. Keep the file names,
capital letters, and event names as written. The registry gives the screens names in C#, and the contracts give
them types. For example, `UI.Instances.Title` has type `StartMenu`.

## Offer Start And Settings

Save `start.ui.json`. The first button, number 2, gets focus. Choosing **Start** sends `BeginRound` to the script.
**Settings** opens another document on top of the title. That action needs no script.

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "navigation": "CAPTURE",
  "blocksInput": true,
  "defaultFocus": 2,
  "nextNodeId": 6,
  "nextMemberId": 2,
  "contract": {"name": "StartMenu", "events": [{"id": 1, "name": "BeginRound"}]},
  "root": {
    "id": 1,
    "type": "stack",
    "axis": "COLUMN",
    "justify": "CENTRE",
    "alignItems": "CENTRE",
    "gap": 12,
    "children": [
      {
        "id": 2,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "states": {"hovered": {"opacity": 0.8}},
        "layout": {
          "x": {"size": {"mode": "FIXED", "value": 320}},
          "y": {"size": {"mode": "FIXED", "value": 60}}
        },
        "children": [{"id": 3, "type": "label", "text": "Start", "size": 28}]
      },
      {
        "id": 4,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "layout": {
          "x": {"size": {"mode": "FIXED", "value": 320}},
          "y": {"size": {"mode": "FIXED", "value": 60}}
        },
        "children": [{"id": 5, "type": "label", "text": "Settings", "size": 28}]
      }
    ]
  },
  "routes": [
    {"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "BeginRound"}]},
    {"node": 4, "on": "clicked", "do": [{"do": "push", "instance": "Settings"}]}
  ]
}
```

## Give The Player A Way To Pause

Save `hud.ui.json`. The round displays a single **Pause** button. Clicking it and pressing Start on a controller
both send `PauseRequested`. The script also handles Escape during play. Leave this screen's navigation passive so
that the game can use the movement keys.

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "nextNodeId": 4,
  "nextMemberId": 2,
  "contract": {"name": "RoundHud", "events": [{"id": 1, "name": "PauseRequested"}]},
  "root": {
    "id": 1,
    "type": "panel",
    "children": [
      {
        "id": 2,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "layout": {
          "x": {"anchor": 0, "position": 16, "size": {"mode": "FIXED", "value": 180}},
          "y": {"anchor": 0, "position": 16, "size": {"mode": "FIXED", "value": 60}},
          "pivot": [0, 0]
        },
        "children": [{"id": 3, "type": "label", "text": "Pause", "size": 28}]
      }
    ]
  },
  "routes": [
    {"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "PauseRequested"}]},
    {"action": "MENU", "do": [{"do": "emit", "event": "PauseRequested"}]}
  ]
}
```

Save `pause.ui.json`. A `MODAL` keeps the screen underneath it. Opening the menu is one job and stopping the
round clock is another. The script does both. **Resume** takes the same route as pressing Back, so either choice
asks the script to resume.

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "MODAL",
  "back": {"emit": "ResumeRequested"},
  "defaultFocus": 2,
  "nextNodeId": 6,
  "nextMemberId": 2,
  "contract": {"name": "PauseMenu", "events": [{"id": 1, "name": "ResumeRequested"}]},
  "root": {
    "id": 1,
    "type": "stack",
    "axis": "COLUMN",
    "justify": "CENTRE",
    "alignItems": "CENTRE",
    "gap": 12,
    "children": [
      {
        "id": 2,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "layout": {
          "x": {"size": {"mode": "FIXED", "value": 320}},
          "y": {"size": {"mode": "FIXED", "value": 60}}
        },
        "children": [{"id": 3, "type": "label", "text": "Resume", "size": 28}]
      },
      {
        "id": 4,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "layout": {
          "x": {"size": {"mode": "FIXED", "value": 320}},
          "y": {"size": {"mode": "FIXED", "value": 60}}
        },
        "children": [{"id": 5, "type": "label", "text": "Settings", "size": 28}]
      }
    ]
  },
  "routes": [
    {"node": 2, "on": "clicked", "do": [{"do": "back"}]},
    {"node": 4, "on": "clicked", "do": [{"do": "push", "instance": "Settings"}]}
  ]
}
```

## Share The Volume Setting

Save `settings.ui.json`. The slider gets focus first. A `TWO_WAY` binding lets the script set the starting
position and lets the player change `Volume`. Each step is 0.05. The Back button and the player's Back key both
close just this menu. From Pause the player returns to Pause, with the clock still stopped.

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "MODAL",
  "closeOnBack": true,
  "defaultFocus": 3,
  "nextNodeId": 7,
  "nextMemberId": 2,
  "contract": {
    "name": "SettingsMenu",
    "properties": [{"id": 1, "name": "Volume", "kind": "FLOAT", "default": 0.6}]
  },
  "root": {
    "id": 6,
    "type": "panel",
    "colour": [0.03, 0.04, 0.06, 1],
    "children": [
      {
        "id": 1,
        "type": "stack",
        "axis": "COLUMN",
        "justify": "CENTRE",
        "alignItems": "CENTRE",
        "gap": 12,
        "children": [
          {
            "id": 2,
            "type": "label",
            "text": "Volume",
            "size": 28,
            "layout": {
              "x": {"size": {"mode": "FIT"}},
              "y": {"size": {"mode": "FIXED", "value": 54}}
            }
          },
          {
            "id": 3,
            "type": "slider",
            "min": 0,
            "max": 1,
            "step": 0.05,
            "knobWidth": 14,
            "trackHeight": 28,
            "trackColour": [0.025187, 0.031896, 0.162029, 1],
            "layout": {
              "x": {"size": {"mode": "FIXED", "value": 306}},
              "y": {"size": {"mode": "FIXED", "value": 50}}
            }
          },
          {
            "id": 4,
            "type": "button",
            "colour": [0.1, 0.3, 0.5, 1],
            "layout": {
              "x": {"size": {"mode": "FIXED", "value": 320}},
              "y": {"size": {"mode": "FIXED", "value": 60}}
            },
            "children": [{"id": 5, "type": "label", "text": "Back", "size": 28}]
          }
        ]
      }
    ]
  },
  "bindings": [{"node": 3, "prop": "value", "source": "Volume", "mode": "TWO_WAY"}],
  "routes": [{"node": 4, "on": "clicked", "do": [{"do": "back"}]}]
}
```

The slider is 306 units wide and 50 high. Five units of space on each side leave a 296-unit bar.
`knobWidth` gives the player a narrow handle, 14 units wide and 40 high, while `trackHeight` makes
the bar 28 units high. The whole control still takes clicks.

The dark blue to the right of the knob comes from `trackColour`. Try removing just that line to see
the default grey. To change the filled part instead, set `colour` on the slider.
See [Slider Appearance](ui-documents.md#slider-appearance) for the defaults and limits.

## Offer Another Round

Save `over.ui.json`. When time runs out, **Retry** starts another round. If you add enemies or a score, reset
those yourself in `Play()` too.

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "navigation": "CAPTURE",
  "blocksInput": true,
  "defaultFocus": 3,
  "nextNodeId": 5,
  "nextMemberId": 2,
  "contract": {"name": "GameOverMenu", "events": [{"id": 1, "name": "Retry"}]},
  "root": {
    "id": 1,
    "type": "stack",
    "axis": "COLUMN",
    "justify": "CENTRE",
    "alignItems": "CENTRE",
    "gap": 12,
    "children": [
      {
        "id": 2,
        "type": "label",
        "text": "Game Over",
        "size": 36,
        "layout": {"x": {"size": {"mode": "FIT"}}, "y": {"size": {"mode": "FIXED", "value": 54}}}
      },
      {
        "id": 3,
        "type": "button",
        "colour": [0.1, 0.3, 0.5, 1],
        "layout": {
          "x": {"size": {"mode": "FIXED", "value": 320}},
          "y": {"size": {"mode": "FIXED", "value": 60}}
        },
        "children": [{"id": 4, "type": "label", "text": "Retry", "size": 28}]
      }
    ]
  },
  "routes": [{"node": 3, "on": "clicked", "do": [{"do": "emit", "event": "Retry"}]}]
}
```

## Register The Five Documents

Save `project.uiregistry.json`. `STARTUP` makes all five instances available to the script before the first round.
They start hidden.

```json
{
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    {"name": "Title", "asset": "assets://ui/start.ui.json", "create": "STARTUP"},
    {"name": "Round", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"},
    {"name": "Pause", "asset": "assets://ui/pause.ui.json", "create": "STARTUP"},
    {"name": "Settings", "asset": "assets://ui/settings.ui.json", "create": "STARTUP"},
    {"name": "Over", "asset": "assets://ui/over.ui.json", "create": "STARTUP"}
  ]
}
```

1. In [Project Settings](project-settings.md#ui), set **Registry** to `assets://ui/project.uiregistry.json` and
   **Default font** to `engine://fonts/inter/inter.font.json`.
2. To hear the slider, open **Sound Groups** in Project Settings, choose **Add**, and name the group `Music`.
   Choose **Apply** under **List Changes**. Then set **Sound Group** to `Music` on each audio source that plays
   music. The group works from the next Play.
3. Press **Generate UI** beside **Registry**. Wait for the line under it to say that your scripts are compiled, with the
   [generated C# code](generated-ui-code.md) among them.

## Run The Round

Save this script as `assets/scripts/GameFlow.cs`. After it compiles, [attach it](first-csharp-script.md) to one object
in the scene. Use just one copy. It owns the clock and the menus.

```csharp
using System;
using System.Collections.Generic;
using Conjure;

namespace Game;

/// <summary>
/// Put one GameFlow on an entity in a single scene that stays loaded throughout the game.
/// Use the menu registry and add a Music group to the project's sound settings.
/// The round owns pause. Its menus work on unscaled time, including the volume slider.
/// </summary>
public sealed class GameFlow : ScriptBehaviour
{
    public float RoundSeconds = 60f;
    public float Volume = 0.6f;

    private float _remaining;
    private bool _warnedMissingMusic;

    protected override void OnCreate()
    {
        Listen();
        _remaining = RoundSeconds;
        SettingsMenu settings = UI.Instances.Settings;
        settings.Volume = Volume;
        Time.TimeScale = 0f;
        while (UI.PopModal())
        {
            // Each pop sees the menus left by the previous request, even in the same frame.
        }
        UI.ShowScreen(UI.Instances.Title);
        ApplyVolume();
    }

    protected override void OnReload()
    {
        _remaining = RoundSeconds;
        Listen();
        Volume = UI.Instances.Settings.Volume;
        ApplyVolume();
    }

    private void Listen()
    {
        UI.Instances.Title.BeginRound.Subscribe(this, Begin);
        UI.Instances.Round.PauseRequested.Subscribe(this, Pause);
        UI.Instances.Pause.ResumeRequested.Subscribe(this, Resume);
        UI.Instances.Settings.VolumeChanged.Subscribe(this, SetVolume);
        UI.Instances.Over.Retry.Subscribe(this, Retry);
    }

    private void Begin(in StartMenu.BeginRoundArgs args) => Play();

    private void Retry(in GameOverMenu.RetryArgs args) => Play();

    private void Play()
    {
        _remaining = RoundSeconds;
        UI.ShowScreen(UI.Instances.Round);
        Time.TimeScale = 1f;
    }

    private void Pause(in RoundHud.PauseRequestedArgs args) => OpenPause();

    private static void OpenPause()
    {
        if (Time.TimeScale > 0f)
        {
            UI.PushModal(UI.Instances.Pause);
            Time.TimeScale = 0f;
        }
    }

    private void Resume(in PauseMenu.ResumeRequestedArgs args)
    {
        if (UI.PopModal(UI.Instances.Pause))
        {
            Time.TimeScale = 1f;
        }
    }

    private void SetVolume(in SettingsMenu.VolumeChangedArgs change)
    {
        Volume = change.Current;
        ApplyVolume();
    }

    private void ApplyVolume()
    {
        try
        {
            Audio.SetGroupGain("Music", Volume);
        }
        catch (KeyNotFoundException)
        {
            if (!_warnedMissingMusic)
            {
                _warnedMissingMusic = true;
                Log.Warn("Add a Music sound group in Project Settings to use the volume slider.");
            }
        }
        catch (NotSupportedException)
        {
            // A build without audio keeps the setting in memory.
        }
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (Time.TimeScale == 0f)
        {
            return;
        }
        if (Input.IsKeyPressed(Key.Escape))
        {
            OpenPause();
            return;
        }
        _remaining -= deltaTime;
        if (_remaining <= 0f)
        {
            Time.TimeScale = 0f;
            UI.ShowScreen(UI.Instances.Over);
        }
    }
}
```

Save the scene, press Play, and give **Game** the focus. Try these steps.

1. Open **Settings**. Press Right once to go from 0.6 to 0.65, then press Escape to return to the title.
2. Choose **Start**, wait a few seconds, and press Escape. Open **Settings** again. The slider keeps the new value.
3. Go Back twice. The first Back closes Settings. The second runs `Resume`, which restarts time only if Pause
   was still on top and closed successfully.
4. Let the minute run out and choose **Retry**. To shorten the wait, lower `RoundSeconds` before playing.

`Time.TimeScale = 0f` stops the round clock. The UI still handles input and repeats held directions on real time.
Use the game's **Pause** for this exercise. The editor's own Pause stops the game loop from advancing normally.
To stop movement and sound together, try [Pause the Game](recipes.md#pause-the-game).

The volume lasts for this session. The script writes no preferences file. Without a `Music` group it warns once
per script instance. A build without audio still keeps the value. If you reload scripts, `OnReload` subscribes
again, reads the current slider setting, and resets the round timer. It leaves the current menus and time scale
alone.

## Arrange A Row Or Column

In the title document, change `axis` from `COLUMN` to `ROW` to place **Settings** beside **Start**. The `gap`
of 12 runs between neighbours. `justify` places the group along the row or column. `alignItems` places children
across it. Try `START`, `CENTRE`, or `END`. To put spare space between neighbours, use `SPACE_BETWEEN` for
`justify`.

The buttons ask for fixed sizes. To make them grow in a row, set each button's `layout.x.size` to
`{"mode":"FILL","weight":1}`. Give the second a weight of 2 to give it twice the share of spare width.
For a column use `layout.y.size` instead. `FIT` asks for the content's size, as on the Volume label.
[UI elements](ui-elements.md) explains the other placement choices.

## Move The Focus

| Action | Keyboard | Controller |
|---|---|---|
| Move in a direction | Arrow keys or W, A, S, and D | D-pad or left stick |
| Next | Tab or E | Right bumper |
| Previous | Shift+Tab or Q | Left bumper |
| Choose | Enter or Space | A |
| Back | Escape | B |
| Open the round's pause menu | Escape, handled by the script | Start, handled by the round document |

`defaultFocus` names a node by number. Choose a visible, enabled button or slider with room on the screen.
Without a usable default the menu can fall back to the first available control. Direction keys look for a nearby
control in that direction. Tab follows document order, so it can reach a button even when the layout changes.
A focused slider uses Left and Right to adjust its value. Use Up, Down, or Tab to leave it.

Press and release Choose on the same control. On a slider, Choose takes a step to the right.
You can also click a button or drag the slider. Back during a drag
ends the drag and keeps the value. Press Back again to leave.

## Keep Menu Input Out Of Play

`"navigation":"CAPTURE"` gives the top screen navigation keys and controller buttons. `"blocksInput":true`
also stops presses and scrolling from passing through empty space on that layer. A modal normally does both.
A passive round display can take a click on **Pause** while leaving the rest of the picture to the game.

In a shared menu two players can have different focus. The mouse and keyboard belong to player zero. Each
controller uses its own player number. A click goes to the control under the pointer for player zero, even if
the other player has focused a different button. For navigation, a menu for that player takes priority over a
shared one. For a mouse press the game checks the layers for player zero and shared layers from the top down.

A menu can take a press while the game still receives releases, pointer movement, and stick positions. Check
`UI.CapturesPointer` before firing with the mouse, `UI.CapturesKeyboard` before moving with keys, and
`UI.CapturesGamepad` before steering with a stick. These flags describe the game UI as a whole. Keep your
own rule for which players can act during a pause.

If your game locks the pointer with `CursorMode.Disabled`, switch `Input.CursorMode` to `CursorMode.Normal`
when you open a mouse menu. Move the mouse to establish its position again. In the editor, **Shift+F1**
releases a mouse held by Game. The next click in the picture hands it back and does not click a button.
<!-- doc-content:body:end -->
