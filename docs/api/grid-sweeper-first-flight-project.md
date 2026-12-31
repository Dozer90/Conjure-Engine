[Create with Conjure](index.md)

# First Flight Project
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
By the end of this first Grid Sweeper lesson, you'll see a single stitched tile between two radio dishes
in **Game**. Its size and position leave room for a six-by-six board. You'll also choose the five sounds
your drone will use later.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Gather the Pictures

Open the [Grid Sweeper sample folder](https://github.com/Dozer90/Conjure-Engine/tree/main/samples/games/grid_sweeper).
If you already have the samples, look in `samples/games/grid_sweeper`. Otherwise, download the
two files below from `inputs` and keep their original names. If you downloaded a ZIP, extract it
first. Keep the sample separate from the new game you're about to make.

| Picture | What to look for |
|---|---|
| `Dishes.jxl` | A 1280 × 720 background that fills the camera's view |
| `Relay.jxl` | A 1024 × 1024 sheet of small pictures, starting with the stitched tile at the top left |

You'll need the sample's `assets/scripts` and `inputs/ui` folders in later lessons. Leave them
out of your game for now. Before lesson three, install the
[.NET 10 SDK](first-csharp-script.md#install-the-net-sdk) so Conjure can compile your scripts.

## Start With an Empty Scene

1. Open Conjure and choose **New Project**. Enter `Grid Sweeper` for **Project name** and choose a
   **Location** with room for a new folder.
2. Choose **Empty** under **Template**. Under **Starter Content**, expand **Sounds** and tick **Step**,
   **Switch**, **Pickup**, **Win**, and **Lose**. Leave the other packs unticked.
3. Choose **Create**. In **Assets**, open `Starter/Sounds`. Check for five sound files. **Switch** will
   be the sound of a ping. Return to the top of **Assets**.
4. Choose **Window > Project Settings**. On **Window**, set **Width** to `1280`, **Height** to `720`,
   and **Aspect ratio** to **16:9**. Press Escape. Open **Game**. The message about having no camera
   is expected in this empty scene.

<!-- screenshot: grid-sweeper-first-flight-project/starter: the Empty template, and four of the five chosen sounds ticked in New Project; Grid Sweeper before creation, Sounds expanded and scrolled to its end, Midnight theme, 100 % scale -->
![New Project with the Empty template and the chosen sounds ticked](images/grid-sweeper-first-flight-project/starter.jxl)

## Frame the Background

1. Choose **Entity > Camera**. Select the camera in the **Hierarchy**. In the **Inspector**, under
   **Transform**, set **Position** to `0, -0.05, 10` in X, Y, Z order and **Rotation** to `0, 0, 0`.
2. In **Camera**, expand **Camera data**. Set **Projection** to **Orthographic** and **Orthographic height**
   to `9`. Untick **Post process** in **Camera**. The camera looks straight down the negative Z axis.
   Orthographic projection keeps the tile the same size wherever it sits in front of the camera.
3. Drag both picture files from your file manager into the top of **Assets**. Right-click `Dishes.jxl`
   and choose **Properties**. Set **Colour space** to **sRGB**, **Filter** to **Linear**, **Wrap** to
   **Clamp**, and **Pixels per Unit** to `80`. Leave **Mipmaps** on and press **Apply**.
4. Open **Scene**. If the toolbar says **3D**, click it to switch to **2D**. Drag `Dishes.jxl`
   from **Assets** into **Scene**. In the **Hierarchy**, select the new object,
   press F2, name it `Dishes`, and press Enter. Set **Position** to `0, -0.05, -1` and the **Layer**
   in **Sprite** to `-1`.

Look in **Game**. The dishes should reach the sides of the picture. At 80 pixels per metre the background
is 16 metres wide and 9 high, exactly the view you set up. Moving both camera and background down by
0.05 metres leaves a little more space below the board for the controls.

## Cut the Sheet Into Tiles

1. Open **Properties** for `Relay.jxl`. Use the same colour, filter, wrap, and mipmap settings as
   the background, but set **Pixels per Unit** to `128`.
2. Press **Cut Sprite Sheet...**. Leave **Cut By** on **Grid**. Set **Columns** and **Rows** to `8`
   each. Check that one frame measures 128 × 128 pixels. Press **Apply**. The game will pick frames
   by position, so you can leave the [frame names](sprite-sheets.md) as they are.

<!-- screenshot: grid-sweeper-first-flight-project/cut: Relay divided into eight columns and eight rows with a 128 by 128 frame; Grid Sweeper editing the first scene, Relay.jxl selected in Cut Sprite Sheet before Apply, Midnight theme, 100 % scale -->
![Relay cut into eight columns and eight rows in the Cut Sprite Sheet window](images/grid-sweeper-first-flight-project/cut.jxl)

## Put the First Tile on the Board

1. Drag `Relay.jxl` from **Assets** into **Scene**. Press F2 in the Hierarchy, name the object
   `A1`, and press Enter. That's column A, row 1. In the Inspector,
   right-click the **Sprite animation** header and choose **Remove**. This keeps the tile still when
   you change which picture it shows.
2. In **Sprite**, check **Size** is `1, 1`. Set **UV rect** to `0, 0, 0.125, 0.125` in X, Y, W, H order.
   The rectangle picks a piece of the sheet. Each frame covers one eighth of the width and height.
3. Under **Transform**, set **Position** to `-2.5, 2.5, 0`. Check **Game**. You should see one
   stitched square above and to the left of centre. At 1280 × 720 it occupies 80 × 80 pixels,
   centred at (440, 156).

<!-- screenshot: grid-sweeper-first-flight-project/first-tile: Game showing the single stitched tile and dishes with the tile's Sprite settings; Grid Sweeper editing before adding any other cells, the tile selected, Midnight theme, 100 % scale -->
![The first stitched tile over the dishes in the Game panel, with its Sprite settings beside it](images/grid-sweeper-first-flight-project/first-tile.jxl)

## Save the Starting View

Choose **File > Save scene as...**. Use `relay` for **Name**, choose `scenes` for **Location**, and
press **Save**. Under **Window > Project Settings > Project**, set **Startup scene** to
`scenes/relay.scene.json`. Close Project Settings. The original `main.scene.json` from **Empty**
stays in `scenes`. Keep working in `relay.scene.json`. The next time you open the project, check that the
**Hierarchy** contains the camera, Dishes, and `A1`. Continue with
[One Tile, Many Positions](grid-sweeper-one-tile-many-positions.md) to fill the board.

## Build the Same View With an Agent

Use [Driving the Editor from an Agent](driving-the-editor-from-an-agent.md) for the connection. Give
the agent a fresh project folder and the two picture paths. Have it wait for each successful reply.
The sample's `commands/build_drone_relay.json` also names the frames. You can leave those names
out here because the game picks each frame by position.

1. Send `project.create` with `name` set to `Grid Sweeper`, `path` set to a new folder, and
   `starter` set to `["sounds.step","sounds.switch","sounds.pickup","sounds.win","sounds.lose"]`.
   Omit `template` so the agent can create the first scene itself. Send `project.open` with the same path.
2. Use `project.set_settings` with `{"settings":{"window":{"width":1280,"height":720,"aspect_ratio":"16:9"}}}`.
   Send `asset.import` for each picture with its full `source` path and its file name as `destination`.
   Use `{"colourSpace":"srgb","wrap":"clamp","filter":"linear","pixelsPerUnit":80}` for the background's
   `options`. For Relay use `128` and add `"spriteSheet":{"mode":"grid","x":8,"y":8}` inside `options`.
3. Send `scene.new` with `{"name":"Relay"}`. Use `entity.create` for each row below. Pass each sprite's
   picture as `texture`. Use `component.set` with the returned `guid` as `entity`, the field as `path`,
   and its new `value`.

| Name and `kind` | `position` | Fields to set |
|---|---|---|
| Camera, `camera` | `[0,-0.05,10]` | `camera.cameraData.projection` to `"ORTHOGRAPHIC"`, `camera.cameraData.orthographicHeight` to `9`, and `camera.postProcess` to `false` |
| Dishes, `sprite` with `assets://Dishes.jxl` | `[0,-0.05,-1]` | `sprite.layer` to `-1` |
| `A1`, `sprite` with `assets://Relay.jxl` | `[-2.5,2.5,0]` | First send `component.remove` with the entity and `type` set to `sprite_animation`. Set `sprite.uvRect` to `[0,0,0.125,0.125]`. |

Send `scene.save_as` and then `scene.open` with `{"path":"scenes/relay.scene.json"}`. Check that
`scene.query` finds three objects and `entity.get` for `A1` shows a one-metre square.
<!-- doc-content:body:end -->
