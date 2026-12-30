[Create with Conjure](index.md)

# Recipes for Common Tasks
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Try one of these scripts in a **Simple** scene. Each recipe stands on its own. Save the script in
`assets/scripts` under its class name, such as `GraceJump.cs`, then
[attach it](first-csharp-script.md#attach-the-script). Press F5 and click in the Game panel to try the keys.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
For the three recipes with screens, save the UI documents in `assets/ui` first. Add the entries you need to
[the registry](ui-registry.md#a-registry) in `assets/ui/project.uiregistry.json`, with `"create": "STARTUP"`.
Select the registry under **Project Settings > UI**. In **Window > AI Session**, enter `ui.generate` and press
Enter. Wait for the [screen scripts](generated-ui-code.md#generating-the-code) to compile before adding yours.

## Pause the Game

Use this to pause movement and sound while the menu still takes input.

1. Save [the round and pause documents](game-menus.md#give-the-player-a-way-to-pause). For a menu with just
   **Resume**, remove the second button (node 4, including its label) and its route from `pause.ui.json`.
   Set `nextNodeId` there to 4. Copy just the `Round` and `Pause` entries from
   [the menu registry](game-menus.md#register-the-five-documents) and set the same default font.
2. In [Sound Groups](project-settings.md#sound-groups), choose **Add**, name the group `Effects`, and choose
   **Apply** under **List Changes**. Give a cube an **Audio Source**, a clip, and the **Effects** sound group.
   Turn on **Play on Start** and **Loop**, and turn off **Spatial**. Leave menu sounds outside this group.
3. Attach `PauseRound` to the cube. Hold D to move it. Click **Pause**, try D again, then click **Resume**.

```csharp
using System.Numerics;
using Conjure;
namespace Game;
public sealed class PauseRound : ScriptBehaviour
{
    protected override void OnCreate() => ShowRound();
    protected override void OnReload() => ShowRound();
    private void ShowRound()
    {
        UI.ShowScreen(UI.Instances.Round);
        UI.Instances.Round.PauseRequested.Subscribe(this, Pause);
        UI.Instances.Pause.ResumeRequested.Subscribe(this, Resume);
    }
    private void Pause(in RoundHud.PauseRequestedArgs args) => SetPaused(true);
    private void Resume(in PauseMenu.ResumeRequestedArgs args) => SetPaused(false);
    private static void SetPaused(bool paused)
    {
        if (paused == (Time.TimeScale == 0f)) { return; }
        if (paused) { UI.PushModal(UI.Instances.Pause); }
        else if (!UI.PopModal(UI.Instances.Pause)) { return; }
        Time.TimeScale = paused ? 0f : 1f;
        Audio.SetGroupPaused("Effects", paused);
    }
    protected override void OnUpdate(float dt)
    {
        if (Time.TimeScale == 0f || UI.CapturesKeyboard) { return; }
        var body = Transform;
        if (Input.IsKeyDown(Key.D)) { body.Position += Vector3.UnitX * dt; }
    }
}
```

**Watch out.** [Pausing time](first-csharp-script.md#reading-time) leaves `OnUpdate` running. Guard other input too.

## A Jump That Feels Right

Use this when a player who taps Space just before landing or just after stepping off a ledge should still jump.

1. Set up just **Ground**, **Camera**, **Deck**, **Rider**, and **Coat** from
   [the crossing](characters-moving-platforms-and-crates.md#set-up-the-crossing). Add the Character Controller
   to **Rider** and remove the collider from **Coat**. Keep the deck's box collider and leave the deck still.
2. Raise the deck and rider together by one metre. Attach `GraceJump` to **Rider**. Leave the crossing's
   plate script out so only one script moves the rider.
3. Hold W to walk off the deck. Try pressing Space within 0.10 seconds of leaving it. On the way down, try
   pressing Space up to 0.12 seconds before landing. Each press gives one jump.

```csharp
using System.Numerics;
using Conjure;
namespace Game;

public sealed class GraceJump : ScriptBehaviour
{
    private float _press;
    private float _edge;
    private bool _takingOff;

    protected override void OnFixedUpdate(float dt)
    {
        var body = Entity.CharacterController;
        if (!body.IsGrounded) { _takingOff = false; }
        _edge = body.IsGrounded && !_takingOff ? 0.10f : _edge - dt;
        _press = Input.IsKeyPressed(Key.Space) ? 0.12f : _press - dt;

        float up = body.IsGrounded ? 0f : body.Velocity.Y;
        if (_press > 0f && _edge > 0f)
        {
            up = 5f;
            _press = _edge = 0f;
            _takingOff = true;
        }
        float forward = Input.IsKeyDown(Key.W) ? -3f : 0f;
        body.Move(new Vector3(0, up, forward));
    }
}
```

**Watch out.** Use a [press](first-csharp-script.md#steering-with-the-keyboard) here. A held key would repeat the jump.

## Let a Pickup's Sound Finish

Use this when a gem should disappear straight away but its chime should ring out.

1. Make the [gem and falling player](triggers.md#make-a-pickup). Keep the name `Player` and use
   `ChimePickup` as the only script on **Gem**.
2. Drag a short sound from Assets into **Chime**. Try `Pickup.wav` from the **Sounds** starter pack.
3. Press Play. The player falls through the gem. `PlayOneShot` plays the clip independently of the gem.

```csharp
using Conjure;
namespace Game;

public sealed class ChimePickup : ScriptBehaviour
{
    public AssetRef<AudioClipAsset> Chime;
    private bool _taken;

    protected override void OnTriggerEnter(Entity other)
    {
        if (_taken || !other.IsAlive || other.Name != "Player") { return; }
        _taken = true;
        try
        {
            if (Chime.IsLoaded) { Audio.PlayOneShot(Chime); }
        }
        finally
        {
            Entity.Destroy();
        }
    }
}
```

**Watch out.** If the clip [hasn't loaded](first-csharp-script.md#when-an-asset-loads), the pickup is silent.

## Pick Up What's Under the Crosshair

Use this to take a nearby key under the centre of the screen without reaching through a wall.

1. Put the perspective camera at **0, 1, 0** with zero rotation. Make a cube at **0, 1, −1** with
   **Scale** set to **0.1, 0.1, 0.1**. Aim at the centre of the view. You can try this without drawing a crosshair.
2. Turn on **Is trigger** on the cube's **Box Collider**. Leave the cube at the root without a rigid body.
   Attach `TakeKey` to the camera and drag the cube into **Item**. Leave **Player** empty for this scene.
   In a game with a player body, drag its owner into **Player** so the ray skips it.
3. Press E. The key moves to the lower right and follows the camera. Stop, put a solid box between the two,
   and try again. Only the first thing the ray hits can be picked up.

```csharp
using System.Numerics;
using Conjure;
using Conjure.Components;
namespace Game;

public sealed class TakeKey : ScriptBehaviour
{
    public Entity Item;
    public Entity Player;

    protected override void OnUpdate(float dt)
    {
        if (!Item.IsAlive || UI.CapturesKeyboard || !Input.IsKeyPressed(Key.E)) { return; }
        var camera = Camera.Main;
        if (!camera.Exists || !camera.ScreenPointToDrawnRay(Screen.Size * 0.5f, out var ray)) { return; }
        if (!Physics.Raycast(ray.Origin, ray.Direction, 2f, out var hit,
                             QueryFlags.IncludeTriggers, ignore: Player))
        {
            return;
        }
        if (hit.Part != Item) { return; }

        Item.SetComponentEnabled<BoxColliderData>(false);
        var held = Item.Transform;
        held.SetParent(camera.Entity, keepWorld: false);
        held.Position = new Vector3(0.18f, -0.12f, -0.6f);
    }
}
```

On a moving player, the camera can be partway between two physics steps when you press E.
`ScreenPointToDrawnRay` aims through the picture for this frame. Move the camera first. If you follow the player
in `OnLateUpdate`, pick just after that move. You can use `Transform.Interpolated` to place a follow camera
without smoothing its position twice.

The ray starts on the near plane. Physics still checks colliders where they stood at the last step.
A stationary key lines up with the crosshair. A moving key can look a little behind its collider.
Use `ScreenPointToRay` for the camera's current simulation pose. In `OnFixedUpdate` or with interpolation off,
both methods use current transforms.

For a split screen, call the method on that player's camera. Give the view's left edge, top edge, width and
height in pixels. Count from the top left of the whole game picture for both the view and the crosshair.
On a 1280 × 720 screen the centre of the right half is at (960, 360).

```csharp
var right = new Vector4(640, 0, 640, 720);
if (!camera.ScreenPointToDrawnRay(new Vector2(960, 360), out var ray, right)) { return; }
```

**Watch out.** Rays skip [triggers](triggers.md#choose-what-reacts) by default. Disable the key's collider once held.

## Fade Between Two Levels

Use this when you want to hide the change of level, even if the second scene takes several frames to arrive.

1. Save two scenes with visibly different objects. Give the second the path `assets/scenes/two.scene.json`.
   Keep [the full path](exporting.md#what-goes-into-the-pack) in the script if you rename it.
2. Save this black screen as `fade.ui.json`. Register it as `Fade` at `assets://ui/fade.ui.json`.
   Set **Default font** under **Project Settings > UI** to `engine://fonts/inter/inter.font.json`
   so the player can read the message if the level fails to open.

```json
{
  "format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 3, "nextMemberId": 3,
  "contract": {"name": "Curtain", "properties": [
    {"id": 1, "name": "Shade", "kind": "FLOAT", "direction": "in", "default": 0},
    {"id": 2, "name": "Notice", "kind": "STRING", "direction": "in", "default": "", "maxBytes": 64}
  ]},
  "root": {
    "id": 1, "type": "panel", "colour": [0, 0, 0, 1],
    "children": [{
      "id": 2, "type": "label", "size": 24, "colour": [1, 1, 1, 1],
      "layout": {
        "x": {"anchor": 0.5, "size": {"mode": "FIT"}},
        "y": {"anchor": 0.5, "size": {"mode": "FIXED", "value": 40}},
        "pivot": [0.5, 0.5]
      }
    }]
  },
  "bindings": [
    {"node": 1, "prop": "opacity", "source": "Shade"},
    {"node": 2, "prop": "text", "source": "Notice"}
  ]
}
```

In the first scene only, attach `LevelFade` to a new empty object at the root. Press Play. The screen fades
to black over one second. `Scene.Keep` lets that object finish the fade and remove itself in the next level.

```csharp
using System;
using Conjure;
namespace Game;
public sealed class LevelFade : ScriptBehaviour
{
    private const string Next = "assets://scenes/two.scene.json";
    private SceneLoad? _load;
    private float _messageTime;
    private float _shade;
    private bool _opening;
    protected override void OnCreate()
    {
        Scene.Keep(Entity);
        var fade = UI.Instances.Fade;
        fade.Notice = "";
        UI.ShowScreen(fade);
    }
    protected override void OnUpdate(float dt)
    {
        var fade = UI.Instances.Fade;
        float step = Time.UnscaledDeltaTime;
        if (_messageTime > 0f) { _messageTime -= step; return; }
        fade.Shade = _shade = Math.Clamp(_shade + (_opening ? -step : step), 0f, 1f);
        if (_opening && _shade == 0f) { UI.Hide(fade); Entity.Destroy(); }
        if (_opening || _shade < 1f) { return; }
        if (_load == null) { Scene.Load(Next, out _load); }
        if (!_load.IsDone) { return; }
        _opening = true;
        if (_load.Error is string reason)
        {
            Log.Warn(reason);
            fade.Notice = "Could not open the level.";
            _messageTime = 2f;
        }
    }
}
```

To try the failure path, change `Next` to a path that does not exist. The player sees a message for two
seconds, then the first level fades back in. Look in **Console** for the reason.

Each call with `out` gives you a new answer, even when the level is already open. On success its objects
exist and the active scripts waiting to start have had their chance to run `OnStart`. Other assets can
still be streaming. To keep the first level open too, use `Scene.Load(Next, out _load, additive: true)`.

**Watch out.** A script on a discarded object cannot finish the fade. Keep the root as above or share the
answer with a script in the next level. Avoid placing a second copy of a kept object in that level.

## Hand the Camera to a Cutscene and Back

Use this for a two-second move to a landmark and a two-second return to the exact view the player left.

1. Keep your game camera at the root. Make a second camera named **Shot**, switch off its Camera component,
   and [frame the landmark](editor-tour.md#set-game-camera-to-this-view) with **Set Game Camera to This View**.
2. Attach `Cutaway` to the game camera and drag the second object into **Shot**.
3. Hold W to move forwards. Tap C. The script saves the view and ignores W until the return trip ends.

```csharp
using System;
using System.Numerics;
using Conjure;
namespace Game;

public sealed class Cutaway : ScriptBehaviour
{
    public Entity Shot;
    private TransformData _home;
    private TransformData _away;
    private float _elapsed = 4f;

    protected override void OnLateUpdate(float dt)
    {
        var eye = Transform;
        if (_elapsed >= 4f)
        {
            if (Input.IsKeyDown(Key.W)) { eye.Position += eye.Forward * dt; }
            if (!Input.IsKeyPressed(Key.C) || !Shot.IsAlive) { return; }
            _home = eye.Local;
            _away = Shot.Transform.World;
            _elapsed = 0f;
        }
        _elapsed = MathF.Min(4f, _elapsed + dt);
        float mix = 1f - MathF.Abs(_elapsed - 2f) * 0.5f;
        mix = mix * mix * (3f - 2f * mix);
        eye.Position = Vector3.Lerp(_home.Position, _away.Position, mix);
        eye.Rotation = Quaternion.Slerp(_home.Rotation, _away.Rotation, mix);
    }
}
```

**Watch out.** Let one script move the camera. Two scripts writing its position can spoil the return.

## A Health Bar

Use this for a bar that drains from the left while its right edge stays put.

Save `life.ui.json` below and register it as `Life` at `assets://ui/life.ui.json`. The green fill stretches
across a dark track. Its [left anchor](ui-documents.md#bindings) follows the fraction of health missing.

```json
{
  "format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 4, "nextMemberId": 2,
  "contract": {"name": "VitalSigns", "properties": [
    {"id": 1, "name": "Missing", "kind": "FLOAT", "direction": "in", "default": 0}
  ]},
  "root": {
    "id": 1, "type": "panel", "colour": [0, 0, 0, 0],
    "children": [{
      "id": 2, "type": "panel", "colour": [0.06, 0.04, 0.04, 1],
      "layout": {
        "x": {"anchor": [0, 1], "insets": [24, 24]},
        "y": {"anchor": 0, "position": 24, "size": {"mode": "FIXED", "value": 20}},
        "pivot": [0, 0]
      },
      "children": [{
        "id": 3, "type": "panel", "colour": [0.1, 0.8, 0.25, 1],
        "layout": {"x": {"anchor": [0, 1], "insets": [0, 0]}, "y": {"anchor": [0, 1], "insets": [0, 0]}}
      }]
    }]
  },
  "bindings": [{"node": 3, "prop": "layout.x.anchor.start", "source": "Missing"}]
}
```

Attach `HealthBar` to the player. Tap H to take ten points of damage and R to recover ten. After three hits,
70 points remain, so the green part should cover the last 70% of the track.

```csharp
using System;
using Conjure;
namespace Game;

public sealed class HealthBar : ScriptBehaviour
{
    private int _health = 100;

    protected override void OnCreate()
    {
        UI.ShowScreen(UI.Instances.Life);
        ChangeHealth(0);
    }

    public void ChangeHealth(int amount)
    {
        _health = Math.Clamp(_health + amount, 0, 100);
        var bar = UI.Instances.Life;
        bar.Missing = 1f - _health / 100f;
    }

    protected override void OnUpdate(float dt)
    {
        if (Input.IsKeyPressed(Key.H)) { ChangeHealth(-10); }
        if (Input.IsKeyPressed(Key.R)) { ChangeHealth(10); }
    }
}
```

**Watch out.** Divide by `100f`. Dividing two whole numbers would leave the bar empty at 99 health.
<!-- doc-content:body:end -->
