[Create with Conjure](index.md)

# One Tile, Many Positions
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Turn the stitched square from [First Flight Project](grid-sweeper-first-flight-project.md) into a
six-by-six board. When you reopen the scene, you'll see two gold relics, a green dock, and a pair of
safe first moves from the bottom left. The board will be ready for the drone.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Save One Reusable Cell

1. Open your Grid Sweeper project. In **Hierarchy**, select `A1`. Check **Position** is
   `-2.5, 2.5, 0` and **Sprite** shows **Size** `1, 1`. This is the tile you'll copy.
2. Choose **Entity > Create Prefab...**. A prefab is a saved object you can place again.
   Enter `Cell` for **Name**, choose `prefabs` for **Location**, and press **Create**.
3. Look in **Assets** under `prefabs` for `Cell.prefab.json`. Select the tile again. The **Prefab** banner
   in the Inspector tells you that this object already uses Cell. Count it as your first square.

<!-- screenshot: grid-sweeper-one-tile-many-positions/prefab: the first tile's Prefab banner and Cell in Assets; Grid Sweeper editing relay with the first tile selected after Create Prefab, prefabs open, Midnight theme, 100 % scale -->
![The first tile with its Prefab banner in the Inspector, and Cell in the prefabs folder](images/grid-sweeper-one-tile-many-positions/prefab.jxl)

## Make the Top Row

1. Drag Cell from **Assets** onto the scene's own row in **Hierarchy**. This makes a separate object
   at the saved position. For now it covers the first tile exactly.
2. With the new row selected, press F2, type `B1`, and press Enter. In **Transform**, change
   **Position** X to `-1.5`. Leave Y at `2.5` and Z at `0`.
3. Check **Game**. You should see two tiles side by side. Place `C1`, `D1`, `E1`, and `F1` the same way.
   Read X from the table. Each step to the right adds one metre.

| Top row | `A1` | `B1` | `C1` | `D1` | `E1` | `F1` |
|---|---|---|---|---|---|---|
| X | −2.5 | −1.5 | −0.5 | 0.5 | 1.5 | 2.5 |

Look in **Hierarchy**. All six names should be at the same level. If one sits under another, use
**Edit > Undo** to go back through that placement, then drop on the scene's row.

## Fill the Other Five Rows

Keep the same column positions. For each new row, place six more copies from Cell and change Y
as well as X. Keep Z at `0`. Name the second row `A2` through `F2`, the third `A3` through `F3`, and
so on. The script will find each square by that name.

| Row | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|
| Y | 1.5 | 0.5 | −0.5 | −1.5 | −2.5 |

After each row, check that both ends line up with the row above. For example, `E3` should sit
at `1.5, 0.5, 0`, directly below `E2`. The last square, `F6`, sits at `2.5, -2.5, 0`.
You now have 36 tiles and just one prefab file.

## Reveal the Starting Clues

Select `A6`, the bottom-left tile, and find **UV rect** in **Sprite**. Change X to
`0.875` and Y to `0.25`. Leave W and H at `0.125` each. You should see a small zero on the tile.
The first two numbers slide a square window over the sheet while the last two keep it one frame
wide and high.

Edit the other five squares below in the same way. These are individual changes to the copies.
Leave **Apply** in the Prefab banner alone. It would write changes back to the shared Cell.

| Square | X | Y | What appears |
|---|---:|---:|---|
| `A6` | 0.875 | 0.25 | The starting reading of zero |
| `A5` | 0.375 | 0.125 | A ring with a tab pointing down |
| `B6` | 0.5 | 0.125 | A ring with a tab pointing left |
| `C5` | 0.625 | 0.125 | A gold relic |
| `E3` | 0.625 | 0.125 | The second relic |
| `F1` | 0.25 | 0.25 | The green docking brackets |

A reading counts broken squares that share a side. From the bottom-left corner there are just two
neighbours. A zero clears them both, so the drone will be able to fly up or right. Their tabs point
back to the start. The other 30 tiles should still show stitches.

<!-- screenshot: grid-sweeper-one-tile-many-positions/start: the complete board with the starting zero and the two white tabs; Grid Sweeper editing relay, the bottom-left tile selected with Sprite open in the Inspector, Game visible, Midnight theme, 100 % scale -->
![The complete board, with the zero in the bottom-left corner and a white tab on each square beside it](images/grid-sweeper-one-tile-many-positions/start.jxl)

## Reopen the Board

Press Ctrl+S. Open `scenes` in **Assets**, right-click `relay.scene.json`, and choose **Open scene**.
Check that the two relics are still on `C5` and `E3`, and that both white tabs point towards `A6`.
You'll put the drone there in [Read the Relay](grid-sweeper-read-the-relay.md).

## Place the Cells With an Agent

Start from the saved one-tile scene. Ask `entity.get` for `A1`.
In the first line below, replace `TILE_GUID` with its `guid`. The second line places the next tile, so
replace `TILE_NAME` with `B1`.
Send each line as a separate request as in
[Driving the Editor from an Agent](driving-the-editor-from-an-agent.md). Wait for success before
placing the next copy.

```text
{"id":20,"cmd":"prefab.create","args":{"entity":"TILE_GUID","path":"prefabs/Cell.prefab.json"}}
{"id":21,"cmd":"prefab.instantiate","args":{"prefab":"prefabs/Cell.prefab.json","name":"TILE_NAME","transform":{"position":[-1.5,2.5,0]}}}
```

Repeat the second request for every other empty place, using a new request ID, name, and position
each time. Continue with `C1` at `[-0.5,2.5,0]`. Finish the top row, then fill rows 2 to 6 from left to right.
There should be 35 `prefab.instantiate` requests altogether.

The command takes two corners for `sprite.uvRect`. Add the width to X and the height to Y to get
the second corner. For the dock at `F1`, `0.25 + 0.125` gives `0.375` on both axes.

```text
{"id":56,"cmd":"component.set","args":{"entity":"F1","path":"sprite.uvRect","value":[0.25,0.25,0.375,0.375]}}
```

Do the same for the other five squares. Send `scene.save` with `{}`, then `scene.open` with
`{"path":"scenes/relay.scene.json"}`. Expect 38 objects, including Camera and Dishes.
Check the 36 cells separately.

```text
{"id":64,"cmd":"scene.query","args":{"with":["prefab_instance","sprite"],"fields":["transform.position","sprite.uvRect","sprite.size"],"limit":36}}
```
<!-- doc-content:body:end -->
