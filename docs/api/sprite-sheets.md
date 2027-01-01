[Create with Conjure](index.md)

# Sprite Sheets And Clips
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A sprite sheet stores several frames in one image. Give each pose a name, then play a range of
frames as a clip. Two objects can use the same sheet and play at different speeds.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Set Up A Four-Frame Run

Start with a 128 × 32 pixel strip of four running poses in your project's **Assets**. Right-click it, choose
**Properties**, set **Pixels per Unit** to 32, and press **Cut Sprite Sheet...**. The window shows the whole
picture with a number on every frame that has room for one.

1. Leave **Cut By** on **Grid**. Set **Columns** to 4 and **Rows** to 1. The text beside them now says that a
   frame is 32 × 32 pixels.
2. Click the first frame and type `Stand` in **Name**. Go on with the arrows beside the frame's number, and call
   the others `Push`, `Reach`, and `Land`. A frame without a name of its own is called `Frame 1`, `Frame 2`, and so on.
3. Press **Add Clip**. Name the clip `Run`, from **First Frame** 1 to **Last Frame** 4 at 8 **FPS**.
4. Press **Apply**. The picture is imported once with the new cut and the other edits that wait in **Properties**.
   One **Undo** takes all of it back. While something is wrong, the window says what, and **Apply** stays off.

If you cannot see the preview, you can still enter the numbers. **Cancel** or Escape discards the cut
you were working on and leaves your earlier edits in **Properties**. If the window says the picture
or its settings changed, reopen **Cut Sprite Sheet...** to work from the latest file. If the settings
file is read-only, [fix its permissions](editor-tour.md#import-settings) and try **Apply** again.

An agent connected to the editor can also cut the sheet. Give it the file name and a request like this.

> Import Runner.png as a texture with 32 pixels per unit. Use a sprite sheet grid of four columns
> and one row. Name the frames Stand, Push, Reach, and Land. Add a clip called Run from frame 1
> through frame 4 at 8 frames per second.

The editor command is `asset.import`, which you can also send yourself from the
[AI Session](editor-tour.md#ai-session) panel. Its `options.spriteSheet` setting describes the layout, names,
and clips, as in [this complete example](../handbook/engine/assets/guides/database-and-import.md#sprite-sheet-settings).

Now put the sheet into a scene.

1. Drag the imported texture from **Assets** into the **Scene** view. To make the new object a child of
   another one, drop it on that object's row in the **Hierarchy** instead.
2. The editor selects the new object. Its **Sprite** starts on the first frame. At 32 pixels per
   unit, each 32 × 32 cell makes a sprite one metre wide and one metre tall.
3. In **Sprite**, choose `Stand` under **Frame**. For a still pose, leave **Animated** off.
   To watch the cycle, tick **Animated**, choose `Run` under **Clip**, and press **Play**.
   Four frames at eight frames per second take half a second.

A plain texture drops as a single **Sprite** sized from the whole image. **Pixels per Unit** defaults
to 100 and accepts 1 to 16,384. To change it, right-click the texture in **Assets**, choose **Properties**,
and press **Apply** after your edit. Changing the import settings leaves existing sprite sizes alone.

To use a sheet on an existing Sprite, assign its texture. When the sheet has clips, you can
tick **Animated**. The first time, Conjure picks the first clip. Untick **Animated** to show
the still frame again. This clears **Clip** and keeps **Speed** and **Loop**.

Conjure remembers the clip on this computer for that object and picture. Tick **Animated**
again to use it. If the clip is gone, the Inspector asks you to choose one.

For artwork with transparent edges, choose **sRGB** and turn on **Mipmaps** in the texture's
[import settings](editor-tour.md#import-settings). When the sprite looks small on screen, the smaller
copies give more weight to visible colours. For example, a white star on a transparent black background
keeps its white tips as they fade.

## Choose The Frames

Frames start at 1 in the top left. Count across each row before moving down to the next.

- **Grid** (mode `grid`) uses column and row counts. Both must divide the image exactly.
- **Cell Size** (mode `cell`) uses the width and height of one frame in pixels. A margin skips pixels at the left
  and top. Spacing skips pixels between cells. Both default to zero. Only complete cells count, so
  the right and bottom strips can be left over. The window marks them with slanting lines and says how wide they
  are. At least one cell must fit.

A sheet can hold up to 4,096 frames and 128 clips. If you supply names, give every frame one.
Frame names must be unique within the sheet, and clip names must be unique among clips. Match case
and spaces exactly. Use nonblank names of up to 64 UTF-8 bytes (an accented letter takes two) without
control characters such as tabs. The importer rejects names such as `#0123456789abcdef` that a scene
reads as a numeric identifier.

A clip plays from its first frame through its last, including both. Its rate is a whole number from
1 to 120 frames per second, with 12 as the default. The Inspector's **Speed** multiplier defaults to
1. Use 0 to pause, 0.5 for half speed, or up to 16 for faster playback. **Loop** starts on.
Turn it off to hold the last frame when the clip finishes.

## Play A Clip From C#

Attach this [script](first-csharp-script.md) to the sprite from the example. Leave **Animated** off.
The script plays `Run` once at twice its usual speed.

```csharp
using Conjure;
using Conjure.Components;

public sealed class RunOnce : ScriptBehaviour
{
    protected override void OnStart()
    {
        var settings = Entity.GetComponent<SpriteAnimationData>();
        settings.Loop = false;
        settings.Speed = 2.0f;
        Entity.SetComponent(settings);
        Entity.SpriteAnimation.Play("Run");
    }
}
```

Calling `Play("Run")` on the same active clip lets it continue. To start again from its
first frame, call `Entity.SpriteAnimation.Play("Run", restart: true)`.
`Entity.SpriteAnimation.Stop()` returns to **Frame**. A blank **Frame** uses the first cell.
The change shows in the same frame, once all scripts have run.

`Entity.SpriteAnimation.IsPlaying` stays true while a running clip is paused at speed zero.
It can also be true just after `Play`, before the clip shows, or while the texture loads.
It becomes false when a non-looping clip finishes, even though its last frame stays on screen.

## Time A Hit Or A Footstep

To land a hit on the third pose of a one-shot `Attack`, check how often the animation entered pose 3.
For footsteps, play a sound each time the runner reaches `Push` or `Land`, poses 2 and 4 of `Run`.
This works even if a slow game frame takes the runner past both feet touching the ground.

Attach this script to the sprite alongside the script that plays the clips. Assign a sound to
**Footstep** in the Inspector. Replace the Console message with your game's hit check.

```csharp
using Conjure;

public sealed class SpriteCues : ScriptBehaviour
{
    public AssetRef<AudioClipAsset> Footstep;
    private SpriteFrame _pose;

    protected override void OnUpdate(float deltaTime)
    {
        Entity.SpriteAnimation.ReadFrame(ref _pose);
        if (_pose.Entries("Attack", 3) != 0)
        {
            Log.Info("Hit");
        }

        ulong steps = _pose.Entries("Run", 2) + _pose.Entries("Run", 4);
        for (ulong i = 0; i < steps; ++i)
        {
            if (Footstep.IsLoaded) { Audio.PlayOneShot(Footstep); }
        }
    }
}
```

Keep one `SpriteFrame` field per sprite you follow. Read it once per `OnUpdate`. The first read
counts just the latest advance. Later reads count each entry since your previous read, including
whole loops. You can ask `Entries` several questions about the same read. Reading again before the
picture changes gives zero new entries. Two scripts with their own fields hear the same cues.

The pose comes from the last completed picture update (SYNC). All `OnFixedUpdate` calls,
`OnUpdate`, and `OnLateUpdate` see that pose. Conjure chooses the next picture after
`OnLateUpdate`, so a `Play` or `Stop` request shows up in the next round of callbacks.
Read every update to catch a short clip before another clip replaces it.

| What you read | `Name` | `Index` within the clip | `Position` in seconds |
|---|---|---|---|
| Before the first picture, while loading, disabled, or missing a sheet, frame, or clip | Empty | 0 | 0 |
| Still pose or after `Stop` | Chosen frame, or the first cell for **First Frame** | 0 | 0 |
| Starting or restarting a clip | First pose | 1 | 0 |
| Running | Current pose | Counts from 1, even if the clip starts partway across the sheet | Time in this lap, including part of a pose |
| Speed or time scale set to zero | Held pose | Held index | Held time |
| Finished with **Loop** off | Last pose | Number of poses | Full duration, 0.5 seconds for four poses at 8 FPS |

`Name` is a read-only span of text. Use `_pose.Name.ToString()` to keep a copy. **Frame** on the
component still means the chosen still pose. At time scale zero, Update and LateUpdate continue
without fixed ticks. The editor's **Pause** stops the callbacks until you step or resume.

Starting or restarting counts pose 1 once. Repeating `Play` on a running clip continues it.
A held pose gives no extra hits. A still, a missing pose, a different clip name, or an index
outside the clip gives zero entries.

## If A Name Goes Missing

If the saved frame or clip cannot be found, check the warning in the Console. The sprite uses its
ordinary **UV rect**, the rectangle of the texture it would draw without animation. By default that
shows the whole sheet. Restore the name on the sheet or update the component to use an existing name.

Calling `Play` with an unknown clip on a loaded sheet throws `ArgumentException` and leaves the current
clip alone. If the texture is still loading, the name is checked when it arrives.
<!-- doc-content:body:end -->
