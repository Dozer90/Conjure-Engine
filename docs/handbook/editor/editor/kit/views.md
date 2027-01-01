---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# views.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/views.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit&#x27;s data views: the tree view (the hierarchy), the grid view (thumbnails), the list view (the console&#x27;s log lines and the history&#x27;s entries), the table view (the Persist table) and the empty state.</p>

## Structs

| File | Description |
|---|---|
| [`kit::empty_state_parts`](views/kit-empty-state-parts.md) | Where an empty state&#x27;s parts land, each empty when it has no such part. |
| [`kit::empty_state_props`](views/kit-empty-state-props.md) | What a view or panel shows when it has nothing to show: a centred icon (<code>EMPTY_STATE_ICON</code>, faint), one line (<code>BODY</code>, muted; wrapped into centred lines of whole words where it is wider than the area, so a hint is read whole in a narrow panel) and an optional action (a <code>FRAMED</code> button, <code>CONTROL_SMALL</code> tall). |
| [`kit::grid_tile`](views/kit-grid-tile.md) | One tile of a grid (Thumbnail): a <code>THUMBNAIL</code> square (radius <code>RADIUS_GROUP</code>, sunken, a 1 px line edge) showing the asset&#x27;s thumbnail where it has one, or its type icon (<code>GRID_ICON</code>, muted) centred where it has none, and its caption under it (<code>CAPTION_WIDTH</code> wide, <code>CAPTION</code>, one line with an ellipsis), on the tile&#x27;s fill. A tile is a ghost as a tree row is: clear at rest, <code>GHOST_HOVERED</code> and <code>GHOST_HELD</code>; selected, <code>ACCENT_SOFT</code> and its steps with the caption in <code>ACCENT_TEXT</code>. A dimmed tile draws its caption and icon in <code>DIMMED_TEXT</code>. In a banded grid (<code>grid_view_props::bands</code>) the square stands on a <code>GRID_BAND</code> strip in the tile&#x27;s band colour that follows its rounded corners (a tile without one: its square reaches down over the strip), and its icon is an asset icon, filled and large (<code>GRID_ASSET_ICON</code>, strong). A mark lies in the square&#x27;s top right corner. In a grid with notes (<code>grid_view_props::notes</code>) a second line under the caption, in <code>CAPTION</code> muted, says where the tile&#x27;s asset lies: a path too long for it loses its first folders to an ellipsis, not its last. |
| [`kit::grid_tile_parts`](views/kit-grid-tile-parts.md) | Where a grid tile&#x27;s parts land in its rectangle: its fill (the whole tile), the thumbnail square, the band&#x27;s strip under it (empty in a grid without bands), the caption and the note under that (empty without notes). |
| [`kit::grid_view_events`](views/kit-grid-view-events.md) | What the user asked of a grid in one frame; each at most once a frame. |
| [`kit::grid_view_props`](views/kit-grid-view-props.md) | A grid&#x27;s tiles and behaviour (<code>size</code> as <code><a href="views/kit-tree-view-props.html">tree_view_props</a></code>&#x27;). |
| [`kit::history_entry`](views/kit-history-entry.md) | One undo history entry: its label and a detail (who made it), <code>undone</code> for an entry after the stack&#x27;s cursor (<code>DIMMED_TEXT</code>, muted on a stepped fill) and <code>current</code> for the last one applied (the selected look). |
| [`kit::list_view_props`](views/kit-list-view-props.md) | A list&#x27;s rows and behaviour (<code>size</code> as <code><a href="views/kit-tree-view-props.html">tree_view_props</a></code>&#x27;). |
| [`kit::log_level_colours`](views/kit-log-level-colours.md) | A log level&#x27;s colours: the level&#x27;s label and the message. <code>TRACE</code> and <code>DEBUG</code> muted; <code>INFO</code> the accent and text; <code>WARN</code> the play colour and playText; <code>ERR</code> and <code>FATAL</code> error for both. |
| [`kit::log_line`](views/kit-log-line.md) | One console line (.log): its time, level, category and message. |
| [`kit::log_line_columns`](views/kit-log-line-columns.md) | Where a log line&#x27;s columns land: time (12 cells of the <code>LOG</code> font&#x27;s advance), level (40, at least 5 cells: &quot;ERROR&quot;), category (64, at least 9 cells: &quot;scripting&quot;) and the message (the rest), <code>GAP_LOG</code> apart after <code>PAD_CONTROL</code>, to <code>PAD_CONTROL</code> before the end. <code>time</code> is empty without the time column. |
| [`kit::split_view_props`](views/kit-split-view-props.md) | Two panes side by side. Widths in pixels at 100 %. |
| [`kit::table_column`](views/kit-table-column.md) | One column of a table: its header (<code>CAPTION</code>, faint), its track (<code>FIXED</code> or <code>FIT</code> pixels at 100 %, or <code>FILL</code> by weight with a least size at 100 %, as a column template&#x27;s &quot;150&quot; and &quot;1fr&quot; give: <code>row_layout::from_template</code>), how its header and text cells align, and whether a click on its header sorts by it and a drag of its header&#x27;s trailing edge resizes it (<code>FIXED</code> and <code>FIT</code> columns: a <code>FILL</code> column takes what the others leave, so a column after the <code>FILL</code> one is resized by its leading edge, the boundary that moves). <code>least</code> is for a table too narrow for all its columns: on the <code>FILL</code> column the width the others leave it, on another column how narrow it gets for that. |
| [`kit::table_row_props`](views/kit-table-row-props.md) | How a table row looks. |
| [`kit::table_sort`](views/kit-table-sort.md) | The column a table is sorted by and which way (<code>NO_VIEW_ROW</code> and <code>NONE</code>: unsorted). |
| [`kit::table_view::rows_grip`](views/kit-table-view-rows-grip.md) | A resizable column&#x27;s divider strip down the rows (in the rows&#x27; window, before any row): its id and what the pointer does there this frame. The header&#x27;s grip and it are one divider. |
| [`kit::table_view_props`](views/kit-table-view-props.md) | A table&#x27;s columns and rows. <code>sort</code> is the order a table starts with, before its header was clicked; <code>size</code> as <code><a href="views/kit-tree-view-props.html">tree_view_props</a></code>&#x27;. At most <code>MAX_ROW_SLOTS</code> columns. |
| [`kit::text_run`](views/kit-text-run.md) | A coloured run of text in a cell (a value before and after an edit). |
| [`kit::tree_drop`](views/kit-tree-drop.md) | A row dropped on the view: the dragged row, the row it was dropped on (<code>NO_VIEW_ROW</code> for <code>END</code>) and where, both indices of the rows drawn in the frame of the drop. |
| [`kit::tree_row`](views/kit-tree-row.md) | One row of a tree (.hr): 22 tall, indented <code>VIEW_ROW_INSET</code> plus <code>TREE_INDENT_BASE</code> plus <code>TREE_INDENT</code> per depth; a 10 px chevron (or its space), the 14 px type icon, the name, then the trailing parts right-aligned: a badge (an 11 px icon and a text in its tone: &quot;cannot be applied&quot;), a count (muted: &quot;64&quot;, a child count), the 11 px pin in persist and the 6 px change dot in play. A slot whose data the caller does not have is left empty; with <code>markers</code> the pin&#x27;s and the dot&#x27;s columns are kept even when empty, so a tree&#x27;s pins and dots line up down its rows (the Hierarchy in play). A dimmed row draws its name and its icon, every paint of it, in <code>DIMMED_TEXT</code> (one dim rule, the icon at 3:1 or more). |
| [`kit::tree_row_parts`](views/kit-tree-row-parts.md) | Where the parts of a tree row land, each empty when the row has no such part. <code>fill</code> is the row&#x27;s fill and focus ring, inset <code>VIEW_ROW_INSET</code> from the row&#x27;s sides; <code>chevron</code> is also the area a click toggles the row in. With <code>tree_row::markers</code> or <code>tree_row::pinned</code>, <code>pin</code> and <code>dot</code> are their reserved columns whether or not the row draws them. |
| [`kit::tree_select`](views/kit-tree-select.md) | A selection change the view asks for. |
| [`kit::tree_toggle`](views/kit-tree-toggle.md) | An expansion change the view asks for: a click on the chevron, Left or Right. |
| [`kit::tree_view_events`](views/kit-tree-view-events.md) | What the user asked of a tree in one frame; each at most once a frame. |
| [`kit::tree_view_props`](views/kit-tree-view-props.md) | A tree&#x27;s rows and behaviour. <code>size</code> follows ImGui&#x27;s child sizes: 0 takes the space left in that direction, a negative value leaves that much of it. |

## Classes

| File | Description |
|---|---|
| [`kit::grid_view`](views/kit-grid-view.md) | A virtualised grid of tiles (the Assets panel&#x27;s Tiles): rows of as many tiles as fit (<code>grid_columns</code>), <code>GAP_ROW</code> apart, through ImGui&#x27;s list clipper over the rows, so the cost of a frame does not grow with the tiles outside the view. The caller draws the tiles the view asks for, by index, in the loop of <code><a href="views/kit-tree-view.html">tree_view</a></code>. - The pointer: a click selects (Ctrl toggles, Shift asks for a range, with <code>multiSelect</code>), a double click activates, the right button opens the caller&#x27;s menu (<code>events()</code>.context) and takes the keyboard to its tile, a click below the tiles clears. - The keyboard, while the view has it: Left and Right move to the tile before or after, Up and Down a row, Home and End to the first and last tile, Page Up and Page Down a page of rows (each selecting the tile, or extending the range with Shift); Enter activates, once however long it is held. When the keyboard&#x27;s tile went, the first arrow selects the tile that took its place, and Enter opens nothing before that. The view claims these keys from ImGui&#x27;s navigation. - Drag (<code>dragSource</code>): a tile with a payload dragged out carries it as <code>GRID_DRAG_PAYLOAD</code>, a kit tooltip showing its caption at the pointer; the dragged tile keeps its look at rest while it is carried. <code>dragged_tile()</code> reads it at a drop target. - A tile&#x27;s hint shows in a tooltip while the pointer rests on it. Inside a <code><a href="widget/kit-disabled-scope.html">disabled_scope</a></code> the view takes no pointer, no key and no drag. Cannot be copied or moved. |
| [`kit::list_view`](views/kit-list-view.md) | A virtualised list of <code>LOG</code> lines or <code>HISTORY</code> entries, drawn as <code><a href="views/kit-tree-view.html">tree_view</a></code> draws its rows (the clipper, the index loop). A log line is one line: a message too long for its column ends in an ellipsis, a message of several lines shows its first with an ellipsis after it, and either shows whole in a tooltip while the pointer rests on it. A resizable <code>LOG</code> list shows one unbroken 1 px line2 line down the gap after each of its time, level and category columns through the lines shown (line2 under the pointer and while dragged too, the pointer the horizontal resize arrows): dragging it from any line resizes the column (never under <code>TABLE_MIN_COLUMN</code>, nor so wide the message goes under <code>TABLE_MIN_COLUMN</code>; the message takes what is left and a cut text ends in an ellipsis; a list narrowed after a drag places the dragged columns narrower, as <code>arrange_log_line</code> says, and a drag there starts from the widths shown, as a table&#x27;s), a double click gives the column its own width back. A click, or a wobble under the drag threshold, changes no width. The widths are kept for the session in the view&#x27;s window state, as a table&#x27;s, and take effect from the next frame. A history entry is a row that presses (the caller undoes or redoes to it). With <code>follow</code> the view keeps to its bottom while it is there, a change of its height included. Cannot be copied or moved. |
| [`kit::split_view`](views/kit-split-view.md) | Two panes side by side over the space left in the window from the layout cursor (at a line&#x27;s start), with a divider between them: one unbroken line2 line from top to bottom (the tables&#x27; divider), whose strip drags the first pane&#x27;s width under the resize pointer and gives it its default back on a double click. The caller draws the first pane <code>first_width()</code> wide, calls <code>second()</code>, and draws the second pane in the space left: <code><a href="views/kit-split-view.html">kit::split_view</a></code> <code>split(&quot;folders&quot;, {.persistScope = &quot;split:assets&quot;})</code>; <code><a href="views/kit-tree-view.html">kit::tree_view</a></code> <code>tree(&quot;tree&quot;, {.rows = count, .size = {split.first_width(), 0.0f}})</code>; ... <code>split.second()</code>; <code><a href="views/kit-table-view.html">kit::table_view</a></code> <code>table(&quot;files&quot;, props)</code>; ... The strip lies between the panes, over neither. A drag takes effect from the next frame. The dragged width is kept while a narrow window shows less of it. In a window too narrow for both panes <code>first_width()</code> is 0: draw no first pane then, as a view 0 wide takes all the width there is. Cannot be copied or moved. |
| [`kit::table_row`](views/kit-table-row.md) | One row of a <code><a href="views/kit-table-view.html">table_view</a></code> while it is drawn (a <code>TABLE_ROW</code> item keyed &quot;row&quot; under its index, or under its key in a keyed table): its fill, its rule, and cells to draw texts or widgets in. With <code>allowOverlap</code> a cell&#x27;s widget takes the pointer over the row. The layout cursor is put back under the row when it ends, whatever its cells submitted. Cannot be copied or moved. |
| [`kit::table_view`](views/kit-table-view.md) | A virtualised table: a 24 px header row of kit-drawn cells over a scrolling window of 30 px rows, with a 1 px line rule under the header and under each row, the columns arranged by the pure <code>arrange_columns()</code>. A click on a sortable header sorts by its column (ascending, then descending; a chevron shows which); a drag of a resizable column&#x27;s trailing edge (the gap after it, or before it for a column after the <code>FILL</code> one, where one unbroken 1 px line2 line runs from the header&#x27;s top down through every row shown, selected ones included, line2 under the pointer and while dragged too) resizes it so the edge follows the pointer, from the header or from any row&#x27;s part of the gap (a click there selects no row), and a double click there gives it back its track. A drag never narrows a column under <code>TABLE_MIN_COLUMN</code>, nor widens it past what leaves the <code>FILL</code> column its least (<code>TABLE_MIN_COLUMN</code>, or its track&#x27;s own where it is more), so the columns after it stay in view: there the edge stops and the pointer runs on. A table narrowed after a drag places its dragged columns narrower so the <code>FILL</code> column keeps its least (<code>arrange_columns</code>), keeping the widths dragged to for when it widens again: a click on an edge there changes no width, and once a drag there moves, every dragged column keeps the width it is shown at, so the edge follows the pointer from where it was. The order and the widths are kept for the session in the state of the window the table is drawn in, and take effect from the next frame. Rows are drawn through <code><a href="views/kit-table-row.html">table_row</a></code> in the index loop. A double click on a selectable table&#x27;s row, or Enter on the row the keyboard is on, activates it (<code>table_row::activated()</code>); with <code>dragSource</code> a row with a payload dragged out carries it as <code>GRID_DRAG_PAYLOAD</code>, the kit&#x27;s tooltip showing its <code>dragLabel</code> at the pointer and the row keeping its look at rest while it is carried. Cannot be copied or moved. |
| [`kit::tree_view`](views/kit-tree-view.md) | A virtualised tree: 22 px rows from the caller&#x27;s flat, pre-order list of visible rows (the expansion and any filter are the caller&#x27;s: it passes the rows that show, with their depths). It submits only the rows the window shows, plus the keyboard&#x27;s cursor row, the row being renamed and the row being dragged, so the cost of a frame does not grow with the rows outside the view. Its rows run the view&#x27;s whole width (their fills <code>VIEW_ROW_INSET</code> in from either side: 4 to 258 in the mockup&#x27;s 262 px hierarchy): its scrollbar takes no gutter but lies over the rows at the view&#x27;s right edge, its grab painted over them. - The pointer: a click selects (Ctrl toggles, Shift asks for a range, with <code>multiSelect</code>), a click on the chevron toggles the row, a double click activates it, the right button opens the caller&#x27;s menu (<code>events()</code>.context), a click below the rows clears the selection. - The keyboard, while the view has it: Up and Down move to the row above or below, Home and End to the first and last row, Page Up and Page Down a page (each selecting it, or extending the range with Shift), Left collapses an expanded row or moves to the parent, Right expands a collapsed row or moves to its first child (the row after it, when that row names it as its parent), Enter activates. No move goes above <code>firstKeyRow</code> (Home goes to it, Left on a row whose parent lies above it stays). The view claims these keys from ImGui&#x27;s navigation while it has the focus. - Drag and drop (<code>dragDrop</code>): a row dragged over another shows an insert line (2 px) before or after it at its depth, or an outline around it for a drop inside, as far as the row&#x27;s drops allow; the marker takes the ink of the row it lies over, <code>ACCENT_TEXT</code> on a selected row&#x27;s fill and <code>DROP_LINE</code> elsewhere, so a line on the border of two rows is drawn half in each (it shows on High contrast&#x27;s yellow selection); an outline on a selected row lies its own width inside the row&#x27;s fill, so the fill shows on both its sides (on High contrast&#x27;s yellow, an outline at the fill&#x27;s edge only made the row look smaller); over the lower part of an expanded row that takes children it shows the line before its first child (reported as <code>BEFORE</code> that child) when the next row is that child, after the row otherwise (a filter hid its children); below the rows it drops at the <code>END</code>. A row is never dropped on itself, and a row that is not draggable is never picked up. The dragged row keeps its look at rest while it is carried (its held fill would leave a dark band for the whole drag). <code>preview_drop()</code> shows a marker without a drag (the Widget gallery&#x27;s sample). - Inline rename (<code>rename()</code>): the row&#x27;s name becomes a text field through the kit&#x27;s edit session, <code>GAP_ICON_TEXT</code> after the type icon&#x27;s column; Enter or a click elsewhere commits, Escape reverts (<code>events()</code>.rename). - A row&#x27;s hint shows in a tooltip while the pointer rests on its trailing parts. Inside a <code><a href="widget/kit-disabled-scope.html">disabled_scope</a></code> the view takes no pointer, no key and no drop. Cannot be copied or moved. |

## Enumerations

### `kit::drop_place` {#symbol-kit-drop-place}

```cpp
enum class drop_place : u8 {
    BEFORE = 0,
    AFTER,
    INSIDE,
    END
};
```

Where a dragged row goes relative to the row it was dropped on: <code>BEFORE</code> or <code>AFTER</code> it (a sibling) or <code>INSIDE</code> it (a child); <code>END</code> is the empty area below the rows (the target is <code>NO_VIEW_ROW</code>).

### `kit::list_look` {#symbol-kit-list-look}

```cpp
enum class list_look : u8 {
    LOG = 0,
    HISTORY
};
```

What a list view&#x27;s rows are: <code>LOG</code> lines (the console: <code>LOG_ROW</code> 19 tall in <code>LOG</code> on the panel, columns time, level, category and message) or <code>HISTORY</code> entries (the undo history: <code>ROW</code> 22 tall in <code>BODY</code> on the panel, the label and the detail).

### `kit::select_mode` {#symbol-kit-select-mode}

```cpp
enum class select_mode : u8 {
    REPLACE = 0,
    TOGGLE,
    RANGE,
    RANGE_ADD,
    CLEAR
};
```

How a click (or a key) asks the selection to change: <code>REPLACE</code> (a plain click, a key), <code>TOGGLE</code> (Ctrl+click), <code>RANGE</code> (Shift+click or Shift with a key: from the caller&#x27;s anchor to the row), <code>RANGE_ADD</code> (Ctrl+Shift+click: the range added to the selection) and <code>CLEAR</code> (a click on the empty area below the rows).

### `kit::sort_direction` {#symbol-kit-sort-direction}

```cpp
enum class sort_direction : u8 {
    NONE = 0,
    ASCENDING,
    DESCENDING
};
```

A sort order.

### `kit::tree_drop_flags` {#symbol-kit-tree-drop-flags}

```cpp
enum class tree_drop_flags : u8 {
    NONE = 0,
    BEFORE = 1 << 0,
    AFTER = 1 << 1,
    INSIDE = 1 << 2,
    ALL = BEFORE | AFTER | INSIDE
};
```

Where a tree row takes a dragged row: <code>BEFORE</code> or <code>AFTER</code> it (a sibling) and <code>INSIDE</code> it (a child). <code>NONE</code> refuses it (the dragged row&#x27;s own descendants, which a drop would put inside themselves); <code>INSIDE</code> alone is the scene&#x27;s root, which has no siblings.

### `kit::tree_view::key_move` {#symbol-kit-tree-view-key-move}

```cpp
enum class key_move : u8 {
    NONE = 0,
    UP,
    DOWN,
    PAGE_UP,
    PAGE_DOWN
};
```

A move of the keyboard&#x27;s row relative to where it was, made from where the view last drew it and made again from where it is drawn now when rows above it came or went.

### `kit::tree_view::pending_key` {#symbol-kit-tree-view-pending-key}

```cpp
enum class pending_key : u8 {
    NONE = 0,
    LEFT,
    RIGHT,
    ENTER,
    OPEN,
    FIRST_CHILD
};
```

A key that waits for a row to be drawn, whose data it needs: <code>LEFT</code>, <code>RIGHT</code> and <code>ENTER</code> the keyboard&#x27;s row, <code>FIRST_CHILD</code> the row after it (Right on an expanded row).

## Forward Declarations

### `kit::detail::view_frame` {#symbol-kit-detail-view-frame}

```cpp
struct view_frame;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::EMPTY_STATE_ICON"></a><code>kit::EMPTY_STATE_ICON</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">24.0</span>f</code> | An empty state&#x27;s icon, in pixels at 100 %. |
| <a id="variable-kit::GRID_ASSET_ICON"></a><code>kit::GRID_ASSET_ICON</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">58.0</span>f</code> |  |
| <a id="variable-kit::GRID_BAND"></a><code>kit::GRID_BAND</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | A banded grid&#x27;s tiles (<code>grid_view_props::bands</code>), in pixels at 100 %: the band&#x27;s height under the thumbnail square, the size of its filled asset icons and of the mark in the square&#x27;s top right corner. |
| <a id="variable-kit::GRID_DRAG_PAYLOAD"></a><code>kit::GRID_DRAG_PAYLOAD</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.kit.tile"</span></code> | The ImGui payload type a tile dragged from a grid view, or a row dragged from a table view, carries: its payload text (<code>grid_tile::payload</code>, <code>table_row_props::payload</code>: an asset&#x27;s path or guid). |
| <a id="variable-kit::GRID_ICON"></a><code>kit::GRID_ICON</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">32.0</span>f</code> | The size of the asset type icon a tile without a thumbnail shows, in pixels at 100 %. |
| <a id="variable-kit::GRID_MARK"></a><code>kit::GRID_MARK</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">16.0</span>f</code> |  |
| <a id="variable-kit::GRID_TILE_PADDING"></a><code>kit::GRID_TILE_PADDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | How far a grid tile&#x27;s fill reaches around its thumbnail and caption, in pixels at 100 %. |
| <a id="variable-kit::LOG_RESIZABLE_COLUMNS"></a><code>kit::LOG_RESIZABLE_COLUMNS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">3</span></code> | How many log columns a resizable <code><a href="views/kit-list-view.html">list_view</a></code> lets the user drag: time, level and category (the message takes the rest). |
| <a id="variable-kit::NO_VIEW_ROW"></a><code>kit::NO_VIEW_ROW</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature">~static_cast&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt;(<span class="mi">0</span>)</code> | &quot;No row&quot;: an index past every row (a click on the empty area below the rows, a drop at the end). |
| <a id="variable-kit::TABLE_MIN_COLUMN"></a><code>kit::TABLE_MIN_COLUMN</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">24.0</span>f</code> | The least width a table column keeps when the user narrows it, and the least a <code>FILL</code> column (or a log&#x27;s message) keeps when the user widens another, in pixels at 100 %. |
| <a id="variable-kit::VIEW_ROW_INSET"></a><code>kit::VIEW_ROW_INSET</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | How far a row&#x27;s fill lies inside the view&#x27;s sides, in pixels at 100 % (the mockup&#x27;s selected tree row spans x 4 to 258 in the 262 px hierarchy). |
| <a id="variable-kit::VIEW_ROW_PADDING"></a><code>kit::VIEW_ROW_PADDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">8.0</span>f</code> | How far a row&#x27;s trailing parts end inside its fill, in pixels at 100 %. |

## Macros

### `kit::CONJURE_ENUM_FLAGS` {#symbol-kit-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(tree_drop_flags)
```

## Functions

### Public

#### `kit::arrange_columns` {#function-kit-arrange-columns}

<div class="function-declaration" id="function-kit-arrange-columns-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-row-arrangement.html">row_arrangement</a> arrange_columns( std::span&lt;<span class="k">const</span> <a href="views/kit-table-column.html">table_column</a>&gt; columns, <a href="../../../engine/core/types.html#symbol-f32">f32</a> origin, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; widths = {} );</code></pre></div>

<p>Where a table&#x27;s columns land across <code>width</code> from <code>origin</code>: <code>PAD_CONTROL</code> at both ends and <code>GAP_LOG</code> (10) between columns, each column its track at the tokens&#x27; scale, or its width in <code>widths</code> (pixels at 100 %, one per column) where that is above 0: the width the user dragged it to. Where the dragged widths would leave a <code>FILL</code> column under its least (<code>fill_least</code>; a table narrowed after a drag), the columns dragged wider than their track are placed narrower, each giving back in proportion to what it was widened by, down to its track at most, until every <code>FILL</code> column has its least. Where that is not enough, the columns with a <code>least</code> narrow to it, the last one first. <code>widths</code> itself is unchanged, so they come back as the table widens again. Pure.</p>

#### `kit::arrange_empty_state` {#function-kit-arrange-empty-state}

<div class="function-declaration" id="function-kit-arrange-empty-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="views/kit-empty-state-parts.html">empty_state_parts</a> arrange_empty_state( <span class="k">const</span> <a href="views/kit-empty-state-props.html">empty_state_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Places an empty state&#x27;s parts centred in <code>area</code>, one under the other; the line is at most as wide as the area, wrapped (<code>empty_state_text_size</code>) where it is wider, the block centred with its wrapped height. Pure.</p>

#### `kit::arrange_grid_tile` {#function-kit-arrange-grid-tile}

<div class="function-declaration" id="function-kit-arrange-grid-tile-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="views/kit-grid-tile-parts.html">grid_tile_parts</a> arrange_grid_tile( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;tile, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <span class="k">bool</span> bands = false, <span class="k">bool</span> notes = false );</code></pre></div>

<p>Places a tile&#x27;s parts in its rectangle: the thumbnail centred across at the padding&#x27;s depth, the caption under it. Pure.</p>

#### `kit::arrange_log_line` {#function-kit-arrange-log-line}

<div class="function-declaration" id="function-kit-arrange-log-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="views/kit-log-line-columns.html">log_line_columns</a> arrange_log_line( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <span class="k">bool</span> showTime, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; widths = {} );</code></pre></div>

<p>Places a log line&#x27;s columns in its rectangle. <code>widths</code> (time, level, category, in pixels at 100 %: the tokens&#x27; scale applies) replaces a column&#x27;s own width where an entry is above 0 and finite, never under <code>TABLE_MIN_COLUMN</code>; a missing or 0 entry keeps the column&#x27;s own. Where the dragged widths would leave the message under <code>TABLE_MIN_COLUMN</code> (a list narrowed after a drag), the columns dragged wider than their own are placed narrower, each giving back in proportion to what it was widened by, down to its own width at most; <code>widths</code> itself is unchanged, so they come back as the rectangle widens again. Pure.</p>

#### `kit::arrange_tree_row` {#function-kit-arrange-tree-row}

<div class="function-declaration" id="function-kit-arrange-tree-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="views/kit-tree-row-parts.html">tree_row_parts</a> arrange_tree_row( <span class="k">const</span> <a href="views/kit-tree-row.html">tree_row</a> &amp;row, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Places a tree row&#x27;s parts in its rectangle <code>area</code> (the view&#x27;s whole width by <code>ROW</code>): the chevron at the row&#x27;s indent, the icon <code>GAP_ROW</code> after it (or its empty column with <code>iconSpace</code>), the name <code>GAP_ROW</code> after that; from the fill&#x27;s end less <code>VIEW_ROW_PADDING</code> leftwards the dot, <code>GAP_CHECK</code>, the count, <code>GAP_ROW</code>, the badge&#x27;s text, <code>GAP_ICON_TEXT</code> and its icon, and <code>GAP_ROW</code> before the name&#x27;s end. With <code>markers</code> the end starts with the dot&#x27;s column (<code>DOT</code>), <code>GAP_CHECK</code> and the pin&#x27;s column (<code>ICON_STATUS</code>), both kept when empty, then <code>GAP_ICON_TEXT</code> before the count; without it a pinned row keeps the same two columns (the dot&#x27;s drawn only when changed), so its pin sits left of the dot with <code>GAP_CHECK</code> between, and a row with neither is laid out as it was before pins. The trailing parts keep their measured widths and the name takes what is left (an ellipsis where it does not fit). Pure.</p>

#### `kit::colours_of` {#function-kit-colours-of}

<div class="function-declaration" id="function-kit-colours-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="views/kit-log-level-colours.html">log_level_colours</a> colours_of(<a href="../../../engine/core/log.html#symbol-log-level">core::log_level</a> level) <span class="k">noexcept</span>;</code></pre></div>

<p>The colours of a log level (<code><a href="views/kit-log-level-colours.html">log_level_colours</a></code>).</p>

#### `kit::dragged_tile` {#function-kit-dragged-tile}

<div class="function-declaration" id="function-kit-dragged-tile-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;std::string_view&gt; dragged_tile();</code></pre></div>

<p>The payload of the tile being dragged from a grid view, or of the row being dragged from a table view, while one is (a drop target shows that it takes it and reads it when it is let go): its <code>grid_tile::payload</code> or <code>table_row_props::payload</code>; nullopt while none is dragged. Valid until the drag ends.</p>

#### `kit::drop_tree_row` {#function-kit-drop-tree-row}

<div class="function-declaration" id="function-kit-drop-tree-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/types.html#symbol-u64">u64</a>&gt; drop_tree_row(<a href="../../../engine/core/types.html#symbol-u32">u32</a> source, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area);</code></pre></div>

<p>The row key released over this target from the given tree. Popups and disabled items block delivery.</p>

#### `kit::empty_state` {#function-kit-empty-state}

<div class="function-declaration" id="function-kit-empty-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> empty_state( std::string_view key, <span class="k">const</span> <a href="views/kit-empty-state-props.html">empty_state_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>An empty state (<code>widget_kind::EMPTY_STATE</code>, passive, recording its line) centred in <code>bounds</code>, or in the space left in the window from the layout cursor; its action a button keyed &quot;action&quot; under <code>key</code>. True in the frame the action is pressed.</p>

#### `kit::empty_state_text_size` {#function-kit-empty-state-text-size}

<div class="function-declaration" id="function-kit-empty-state-text-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> empty_state_text_size( std::string_view text, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics );</code></pre></div>

<p>The size of an empty state&#x27;s line in an area <code>width</code> wide: its natural size where it fits (or the width is not positive), else the widest of its lines wrapped at the width by their count of <code>BODY</code> line heights. Pure.</p>

#### `kit::fill_least` {#function-kit-fill-least}

<div class="function-declaration" id="function-kit-fill-least-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> fill_least(<span class="k">const</span> <a href="views/kit-table-column.html">table_column</a> &amp;column) <span class="k">noexcept</span>;</code></pre></div>

<p>The width, in pixels at 100 %, the other columns leave the <code>FILL</code> column <code>column</code> while they can: the most of its <code>least</code>, its track&#x27;s size and <code>TABLE_MIN_COLUMN</code>.</p>

#### `kit::grid_columns` {#function-kit-grid-columns}

<div class="function-declaration" id="function-kit-grid-columns-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a> grid_columns(<a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens);</code></pre></div>

<p>How many tiles a row of a grid <code>width</code> pixels wide holds: tiles <code>GAP_ROW</code> apart, <code>GAP_ROW</code> in from each side, at least one. Pure.</p>

#### `kit::grid_tile_rect` {#function-kit-grid-tile-rect}

<div class="function-declaration" id="function-kit-grid-tile-rect-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> grid_tile_rect( <a href="../../../engine/core/types.html#symbol-usize">usize</a> index, <a href="../../../engine/core/types.html#symbol-usize">usize</a> columns, <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;origin, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <span class="k">bool</span> bands = false, <span class="k">bool</span> notes = false );</code></pre></div>

<p>The rectangle of tile <code>index</code> of a grid of <code>columns</code> whose rows start at <code>origin</code> (the top left of its first row&#x27;s band, <code>GAP_ROW</code> above the tiles): row index / columns, column index % columns, <code>GAP_ROW</code> apart. Pure.</p>

#### `kit::grid_tile_size` {#function-kit-grid-tile-size}

<div class="function-declaration" id="function-kit-grid-tile-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> grid_tile_size( <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <span class="k">bool</span> bands = false, <span class="k">bool</span> notes = false );</code></pre></div>

<p>A grid tile&#x27;s size: <code>CAPTION_WIDTH</code> and <code>GRID_TILE_PADDING</code> on each side across; <code>GRID_TILE_PADDING</code>, <code>THUMBNAIL</code>, <code>GAP_ICON_TEXT</code>, the caption&#x27;s line and <code>GRID_TILE_PADDING</code> down (84 x 100 at 100 %), <code>GRID_BAND</code> more in a banded grid and another line in one with notes. Pure.</p>

#### `kit::log_line_width` {#function-kit-log-line-width}

<div class="function-declaration" id="function-kit-log-line-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> log_line_width( std::string_view message, <span class="k">bool</span> showTime, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The width of a <code>LOG</code> row that shows <code>message</code> whole: the columns <code>arrange_log_line</code> places before the message, the message as <code><a href="views/kit-list-view.html">list_view</a></code> draws it (for a message of several lines its first line, at most 512 bytes of it, then the ellipsis) and the padding after it, in whole pixels. A list as wide as its widest line cuts none of them. Pure.</p>

#### `kit::log_time_width` {#function-kit-log-time-width}

<div class="function-declaration" id="function-kit-log-time-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> log_time_width(<span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics);</code></pre></div>

<p>The width of the <code>LOG</code> column of a time stamp: 12 cells (&quot;12:02:41.118&quot;), measured from the code font&#x27;s own advance so any code font keeps the column (the metrics carry the scale). Pure.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="views/kit-empty-state-props.html">empty_state_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The empty state&#x27;s natural size: the widest part by the parts&#x27; heights with <code>GAP_HEADER</code> between them. Pure.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="views.html#symbol-kit-select-mode">select_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;replace&quot;, &quot;toggle&quot;, &quot;range&quot;, &quot;<code>range_add</code>&quot;, &quot;clear&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="views.html#symbol-kit-drop-place">drop_place</a> place) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;before&quot;, &quot;after&quot;, &quot;inside&quot;, &quot;end&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="views.html#symbol-kit-list-look">list_look</a> look) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;log&quot;, &quot;history&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="views.html#symbol-kit-sort-direction">sort_direction</a> direction) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;none&quot;, &quot;ascending&quot;, &quot;descending&quot;; &quot;&quot; outside the enumeration.</p>

#### `kit::view_px` {#function-kit-view-px}

<div class="function-declaration" id="function-kit-view-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> view_px(<a href="../../../engine/core/types.html#symbol-f32">f32</a> base, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A size in pixels at 100 % at the tokens&#x27; scale, rounded to a whole pixel (the views&#x27; constants above).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
