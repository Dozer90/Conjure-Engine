---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# containers.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/containers.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit&#x27;s containers: the viewport bars and the screen, the toolbar strip with its groups, the status strip, the panel shell with the dock chrome, the property containers (grid, section, row, group), the overlay cards and banners, and the picture. Containers are scopes that cannot be copied or moved.</p>

## Structs

| File | Description |
|---|---|
| [`kit::banner_props`](containers/kit-banner-props.md) | A banner&#x27;s tone and place: <code>PREFAB</code> (prefabSoft with a prefabLine edge, padding 5 8: the inspector&#x27;s prefab banner) or <code>PLAY</code> (playSoft, no edge, padding 4 10: a banner in the play tone), <code>RADIUS_CONTROL</code>, spans <code>GAP_ROW</code> apart. Without an anchor it goes in the flow across the width left on the line (or where the layout host puts it), its trailing spans right-aligned; spans wider than that are cut to lie inside it, the trailing ones kept whole first and the last leading ones cut first, with an ellipsis. With an anchor it is as wide as its spans, at the anchor. Other tones count as <code>PREFAB</code>. |
| [`kit::dock_chrome::pending_undock`](containers/kit-dock-chrome-pending-undock.md) | A window <code>undock()</code> took out of its node, and the centred rectangle for its first floating frame. |
| [`kit::header_action_state`](containers/kit-header-action-state.md) | One header action as the frame that submitted it registered it: its key, icon, place at the bar&#x27;s trailing edge and the state it is drawn in. |
| [`kit::overlay_anchor`](containers/kit-overlay-anchor.md) | Where an overlay goes: <code>offset</code> (pixels at 100 %, scaled and rounded as the metrics are) in from <code>corner</code> of <code>area</code> on both axes (the mockup&#x27;s stats chip 12, 12 from the top left; its cursor chip 12 across, 10 up from the bottom left). |
| [`kit::overlay_arrangement`](containers/kit-overlay-arrangement.md) | Where an overlay&#x27;s spans landed, relative to its top-left corner: one rectangle per span in order, and the overlay&#x27;s size with its padding. |
| [`kit::overlay_card_props`](containers/kit-overlay-card-props.md) | An overlay card&#x27;s anchor and look. |
| [`kit::overlay_span`](containers/kit-overlay-span.md) | One span of an overlay card or a banner: an optional leading icon (<code>ICON_STATUS</code> in the span&#x27;s colour, <code>GAP_ICON_TEXT</code> before the text) and the text in a role and colour. In a card, <code>lineBreak</code> starts a new line with the span; <code>trailing</code> spans go right-aligned after a flexible space, in their order. |
| [`kit::picture_props`](containers/kit-picture-props.md) | A picture: a texture of the ImGui renderer over its backdrop, with the play border. |
| [`kit::picture_reply`](containers/kit-picture-reply.md) | What a picture reported in its frame, and where it went. |
| [`kit::property_grid_props`](containers/kit-property-grid-props.md) | A property grid&#x27;s options. |
| [`kit::property_group_props`](containers/kit-property-group-props.md) | A group&#x27;s label, marks and summary. |
| [`kit::property_list_item`](containers/kit-property-list-item.md) | A movable list row. Its owner sets moving on the row being carried and reads a grip press or removal. |
| [`kit::property_list_range`](containers/kit-property-list-range.md) | The half-open range of rows to submit for a property list. |
| [`kit::property_row_props`](containers/kit-property-row-props.md) | A property row&#x27;s label, marks and shape. |
| [`kit::property_row_slots`](containers/kit-property-row-slots.md) | The space where the slots of a property row land: the status column (the row&#x27;s pin or its change dot), the label and the values. |
| [`kit::property_section_props`](containers/kit-property-section-props.md) | A property section&#x27;s icon, optional checkbox, and title. Off mutes the icon and title only. From the right: the pin (<code>marks.pinnable</code>, in a grid where pins exist), the change dot (<code>marks.changedByPlay</code>), and a <code>MONO</code> tag in accent (&quot;Game&quot;), each only when given. The header repeats what its rows show only while they are hidden: the change dot shows on a collapsed section, and on an open one only when none of its rows or groups drew a change dot of their own (a section of no rows, a change of a value no row shows), drawn as the section ends; its place is kept either way (a row&#x27;s dot counts only where the row drew it, not where its pin took the status column). A <code>PARTIAL</code> pin is drawn plain, as <code>OFF</code>, on an open section (its press still pins the whole), where the rows&#x27; own pins show. The pin sits at the header&#x27;s right edge; rows reserve no pin slot of their own. The trailing parts are keyed under a scope of their own, so no row of the section shares their ids whatever its key. |
| [`kit::row_marks`](containers/kit-row-marks.md) | The marks a property row (or a section&#x27;s header, or a group&#x27;s row) shows during play, which replace the field hooks the stock inspector drew them with: the 6 px change dot in play when play changed the value, the persisted mark on its values (<code>field_mark_flags::PERSISTED</code> through <code>property_row::field_marks()</code>), and its pin. A row or group row shows the pin in its status column while <code>pin</code> is not <code>OFF</code>, and while it is <code>pinnable</code> and the pointer is on it (in place of the dot both times); a click on that pin or an Alt + left click on the row pins it. A section&#x27;s header shows its pin at its right edge while <code>pinnable</code> in a grid where pins exist (<code>property_grid_props::pinColumn</code>). |
| [`kit::screen_props`](containers/kit-screen-props.md) | How a screen lays out its content, in pixels at 100 % (scaled and snapped as the metrics are): one column at most <code>columnWidth</code> wide (0: the whole width), centred in the work area, <code>margin</code> below the work area&#x27;s top and, when the work area is narrower than the column and two margins, from its sides. A size that is not finite or not positive is none. |
| [`kit::status_arrangement`](containers/kit-status-arrangement.md) | Where a status strip&#x27;s segments landed: one box per segment, in order, and how much too narrow the strip was. |
| [`kit::status_segment`](containers/kit-status-segment.md) | One segment of the status bar: an optional leading dot (<code>STATUS_DOT</code> in online, <code>GAP_CHECK</code> before the text) or icon (<code>ICON_STATUS</code> in the text&#x27;s colour, <code>GAP_ICON_TEXT</code> before the text), then the text in a role and colour. Trailing segments come after the flexible space, right-aligned, in their order. |
| [`kit::tab_decoration`](containers/kit-tab-decoration.md) | What a panel&#x27;s dock tab shows besides its title: a 12 px icon of the kit&#x27;s registry before the title (in a colour of its own on a file&#x27;s tab, in the title&#x27;s otherwise), then a badge pill in a tone (a count: the Persist panel&#x27;s pins), the 7 px connected dot in online (an agent is connected) and the 6 px unsaved dot in play (unsaved changes). A panel publishes it every frame through its <code><a href="containers/kit-panel-shell.html">panel_shell</a></code>; what a frame does not set is not shown. |

## Classes

| File | Description |
|---|---|
| [`kit::banner`](containers/kit-banner.md) | A banner (<code>widget_kind::OVERLAY</code>, passive, keyed <code>key</code>) of one line of spans. The key is copied (at most <code>MAX_OVERLAY_KEY</code> bytes); the span texts must outlive the banner. Main thread, inside an ImGui frame and window, with a current kit context. Cannot be copied or moved. |
| [`kit::dock_chrome`](containers/kit-dock-chrome.md) | The dock chrome of the ImGui context the workspace draws in: while NewFrame updates the floating dock nodes (two context hooks), the chrome font is ImGui&#x27;s default font, the chrome metrics are its style&#x27;s and the tab items count as the kit&#x27;s (the stock-item counter); Ctrl+Tab window switching, whose list shows window names, is off; <code>paint()</code> draws the decoration; and <code>undock()</code> takes a panel out of its node. Main thread. Cannot be copied or moved (the hooks hold its address). |
| [`kit::dockspace_scope`](containers/kit-dockspace-scope.md) | Pushes the dock chrome&#x27;s font and metrics, and counts the items submitted as the kit&#x27;s, around the dockspace&#x27;s submission (where ImGui lays out and submits the docked nodes&#x27; tab bars). Nothing without a current kit context or the chrome font. Cannot be copied or moved. |
| [`kit::overlay_card`](containers/kit-overlay-card.md) | A card over a picture (<code>widget_kind::OVERLAY</code>, passive, keyed <code>key</code>): the overlay fill inside a 1 px <code>LINE</code> edge at its anchor with its spans (the edge keeps it apart from an empty picture: High contrast&#x27;s overlay is black on a black backdrop). The key is copied (at most <code>MAX_OVERLAY_KEY</code> bytes); the span texts must outlive the card. Main thread, inside an ImGui frame and window, with a current kit context. Cannot be copied or moved. |
| [`kit::panel_chrome`](containers/kit-panel-chrome.md) | What the dock chrome keeps of one panel between frames: its title and registry name, the name its window is begun with, the decoration and header actions it published, the footer&#x27;s texts and the window it was drawn in. <code><a href="../ui/editor-panel/ui-editor-panel.html">editor_panel</a></code> owns one; <code><a href="containers/kit-panel-shell.html">panel_shell</a></code> writes it and <code>dock_chrome::paint</code> reads it. Cannot be copied or moved (a shell keeps its address while it lives). |
| [`kit::panel_shell`](containers/kit-panel-shell.md) | The body of a panel for one frame: it publishes the tab decoration, begins and ends the panel&#x27;s window with the dock chrome, adds header actions, wraps the content below the panel&#x27;s strips in a scrolling child and shows a footer. A shell without a current kit context, without the chrome font in the atlas or for a panel without a registry name begins a plain window (&quot;&lt;title&gt;###&lt;registry name&gt;&quot;, NoCollapse, no close button), adds header actions as icon buttons at the layout cursor and draws no chrome. Main thread, inside an ImGui frame. Cannot be copied or moved. |
| [`kit::property_grid`](containers/kit-property-grid.md) | The inspector&#x27;s body for one frame: the sections and blocks submitted inside stack below the layout cursor across the width left on the line, or <code>props.width</code> (no spacing of ImGui&#x27;s own between them: ItemSpacing is 0 inside). It scopes the ids of what is inside under its key and resolves its reveal request: a request whose target was not met counts a miss when the grid closes. Cannot be copied or moved. |
| [`kit::property_group`](containers/kit-property-group.md) | A nested struct, list or JSON object of a section: a row whose label slot holds a chevron (<code>ICON_TINY</code>, a quarter turn while collapsed) and the label after <code>GAP_ICON_TEXT</code> (cut and shown whole as a <code><a href="containers/kit-property-row.html">property_row</a></code>&#x27;s), and while open, the rows submitted after it (until it closes) one depth further in, their labels indented by the chevron and its gap so they line up with the group&#x27;s label. Its status column shows the pin or the change dot as a <code><a href="containers/kit-property-row.html">property_row</a></code>&#x27;s does (the label in persist while it is pinned), and offers its pin under the pointer as a row does; a click on the pin never toggles the group. An Alt + left click on it while <code>marks.pinnable</code> pins the whole (<code>pin_pressed()</code>, <code>alt_pin_at()</code>) without toggling it, as on a row. A right click on it, right of that column, asks for its menu (<code>menu_requested()</code>). A click, Enter or Space toggles it, Left closes and Right opens it; its open state is kept per id. A pending reveal of a row inside opens it. Its key scopes the ids of what is inside. Recorded as a <code>PROPERTY_GROUP</code> (interactive) keyed by <code>key</code>, its label as text. Cannot be copied or moved. |
| [`kit::property_reveal`](containers/kit-property-reveal.md) | A request to show a section or a row of a property grid, and the highlight that follows (the Persist panel&#x27;s &quot;go to the pin&quot;). The owner of the grid keeps one and hands it to the grid every frame (<code>property_grid_props::reveal</code>). A request names a section&#x27;s key and, optionally, a row&#x27;s key: the grid that meets the section opens it, opens each group on the way (a group whose key the row&#x27;s key extends, as a path does: the group &quot;/material&quot; for the row &quot;/material/colour&quot;, or &quot;material&quot; for &quot;<code>material.colour</code>&quot; or &quot;material[0]&quot;; a row whose key the request&#x27;s extends is met for a part of its value: &quot;/position&quot; for &quot;/position/0&quot;), scrolls the row (or, without one, the section&#x27;s header) into view and highlights it in the persist tone for <code>REVEAL_HOLD_SECONDS</code>, fading over <code>REVEAL_FADE_SECONDS</code>. A custom block of the grid is revealed by its own key through <code>property_grid::reveal()</code>. A request whose target the grid does not meet in <code>REVEAL_PATIENCE</code> of its frames is dropped. Main thread. |
| [`kit::property_row`](containers/kit-property-row.md) | One property of a section: its slots (<code>arrange_property_row</code>) on the body&#x27;s next line, <code>ROW</code> tall per value line: the status column, the label in <code>BODY</code> muted (indented under the groups around it, always one line), and the values (the caller&#x27;s widgets: given <code>values()</code> or <code>line()</code>, or placed by the row, which is the layout host while it lives, left to right in what is left of the values, a widget of width 0 taking the rest). The status column shows, by the first line: while <code>marks.pin</code> is not <code>OFF</code>, the pin (<code>ICON_STATUS</code> in persist: the filled <code>persist.pin</code> <code>PINNED</code> or <code>COVERED</code>, the outline <code>persist.pin.outline</code> <code>PARTIAL</code>; recorded as a <code>PIN_TOGGLE</code> keyed &quot;pin&quot;, named and tipped by <code>pinLabel</code>), which a click or the keyboard presses (<code>pin_pressed()</code>) unless <code>COVERED</code>, where it is passive, and the label then takes persist; while it is <code>OFF</code>, <code>marks.pinnable</code> is set and the pointer is on the row, the outline pin in faint, muted under the pointer, for a click that pins the row (its tooltip <code>pinLabel</code>, with <code>changeLabel</code> under it on a changed row; not while something else is held or dragged, under a popup or disabled, and never a stop of the keyboard&#x27;s); otherwise the play change dot (<code>DOT</code>, centred) when <code>marks.changedByPlay</code>; otherwise nothing. The label starts at the same x whatever the column shows, and keeps its ink while the pin is only offered. A label its slot cuts (<code>cuts_text</code>) ends in an ellipsis after the last full character that fits, and shows whole while the pointer rests on the slot: in place, on the same line from the same x, over the values, on a popup&#x27;s surface with its edge and shadow, past the panel&#x27;s edge where it needs to but never past the display&#x27;s. It shows at once and is gone once the pointer leaves the slot, never takes the pointer, and does not show while a mouse button is down, a popup is open, something is dragged or it would cover the field being typed in. Where the slot is too narrow for even the ellipsis, the row&#x27;s whole label column is where the pointer rests. The row&#x27;s tooltip keeps clear of it. Alt + left click on a row whose <code>marks.pinnable</code> is set (play) pins it: the row claims the left button in its constructor, before its values are submitted (ImGui&#x27;s key ownership, held until the button is released), so its values start no edit, drag or popup and do not act on the release; <code>pin_pressed()</code> reports it and <code>alt_pin_at()</code> gives the click&#x27;s point. The click lands anywhere on the row as it was the frame before (every value line; the first line in a row&#x27;s first frame). The Alt press and release around it do not move the keyboard to a menu bar. Without <code>marks.pinnable</code> an Alt + left click is an ordinary click. A right click on the row right of its status column asks for the row&#x27;s own menu (<code>menu_requested()</code>), unless the value under the pointer opened one (a colour swatch&#x27;s Copy and Paste). The ids of what is submitted inside are scoped under the row&#x27;s key, so a row&#x27;s own value may be keyed &quot;value&quot;. A pending reveal of this row, or of a part of its value (a key that extends the row&#x27;s as a path does: &quot;/position/0&quot; of the row &quot;/position&quot;; a row draws its value whole), scrolls it into view and starts its highlight: a persistSoft band behind the row, fading, on which the label takes text (a pinned row&#x27;s label keeps persist where persist reads on persistSoft at <code>MIN_TEXT_CONTRAST</code>, text otherwise), so it reads there. Recorded as a <code>PROPERTY_ROW</code> (passive, hoverable for its tooltip) keyed by <code>key</code>, its label as text in the ink it was drawn in. Cannot be copied or moved. |
| [`kit::property_section`](containers/kit-property-section.md) | One section of a grid (a component): a 1 px line2 line above, the header (<code>HEADER</code> 28, head, <code>PAD_CONTROL</code> in, gap <code>GAP_HEADER</code>: the chevron (<code>ICON_TINY</code>, <code>chevron.down</code>, a quarter turn while collapsed) at 10, the icon at 28, the switch if given, then the <code>HEADING</code> title, and marks at the trailing edge), then, while open, the body: padding 8 at the top, <code>PAD_CONTROL</code> at the sides, 10 at the bottom, and its lines (rows, groups, notes, placed widgets) <code>GAP_SECTION_ROW</code> apart. In a resizable grid an open section of rows or groups draws its divider: one 1 px line2 line down its label gap from just below the header to its bottom, in pieces around the full-width notes and placed widgets across it, which a drag moves for this section&#x27;s rows alone (<code>property_grid_props::resizable</code>). A click, Enter or Space on the header (anywhere on it, the gap&#x27;s x too) toggles it, Left closes it and Right opens it while the keyboard is on it; its open state is kept per id in the window&#x27;s state storage. The right button released over the header asks for its context menu (<code>menu_requested()</code>). Recorded as a <code>SECTION</code> (the header, interactive) keyed by <code>key</code>, its title as text. While it is open it is the kit&#x27;s layout host. Cannot be copied or moved. |
| [`kit::screen`](containers/kit-screen.md) | A window over the main viewport&#x27;s work area, behind every other window (the start screen): no title bar, no border, no move, resize or docking, no saved settings, never brought to the front by a click. Its content is one column, centred by the window&#x27;s padding so every widget in it fills the column&#x27;s width, its widgets <code>GAP_ROW</code> apart. A column taller than the work area scrolls, and the screen&#x27;s scrollbar (the 6 px <code>PRIMITIVE</code> one) shows that it does. Cannot be copied or moved. |
| [`kit::status_strip`](containers/kit-status-strip.md) | The status bar&#x27;s strip: collects segments and, when it closes, arranges and paints them at the layout cursor across the width left on the line. The segments&#x27; texts must outlive the strip. Cannot be copied or moved. |
| [`kit::toolbar_group`](containers/kit-toolbar-group.md) | A cluster of widgets inside a strip, itself one item of the strip. Cannot be copied or moved. |
| [`kit::toolbar_strip`](containers/kit-toolbar-strip.md) | A bar of widgets placed left to right. Cannot be copied or moved. |
| [`kit::viewport_bar`](containers/kit-viewport-bar.md) | A fixed bar across the main viewport (ImGui&#x27;s viewport side bar): a window that cannot be moved, resized, docked or scrolled, keeps no settings, has no padding and no border, and takes <code>height</code> pixels at <code>edge</code>. <code>navigable</code> <code>false</code> keeps keyboard navigation out of it (the status bar). Cannot be copied or moved. |

## Enumerations

### `kit::bar_edge` {#symbol-kit-bar-edge}

```cpp
enum class bar_edge : u8 {
    TOP = 0,        // under the bars submitted before it this frame (the menu bar)
    BOTTOM
};
```

The edge of the main viewport a <code><a href="containers/kit-viewport-bar.html">viewport_bar</a></code> runs along.

### `kit::group_look` {#symbol-kit-group-look}

```cpp
enum class group_look : u8 {
    PLAIN = 0,
    SEGMENTED
};
```

How a toolbar group looks: <code>PLAIN</code> only clusters its widgets (the strip&#x27;s gap between them), <code>SEGMENTED</code> puts them on a sunken track 30 tall.

### `kit::overlay_corner` {#symbol-kit-overlay-corner}

```cpp
enum class overlay_corner : u8 {
    TOP_LEFT = 0,
    TOP_RIGHT,
    BOTTOM_LEFT,
    BOTTOM_RIGHT
};
```

The corner of a rectangle an overlay is anchored to.

### `kit::overlay_look` {#symbol-kit-overlay-look}

```cpp
enum class overlay_look : u8 {
    CHIP = 0,
    CARD
};
```

How an overlay card is drawn on the picture&#x27;s overlay fill: <code>CHIP</code> padding 4 8 and <code>RADIUS_CONTROL</code> (the cursor chip), <code>CARD</code> padding 8 10, <code>RADIUS_GROUP</code> and <code>OVERLAY_LINE_GAP</code> between lines (the stats chip).

### `kit::picture_backdrop` {#symbol-kit-picture-backdrop}

```cpp
enum class picture_backdrop : u8 {
    NONE = 0,
    VIEWPORT,
    BLACK
};
```

What a picture shows where its texture draws nothing (a render target is transparent where the scene drew nothing): <code>NONE</code> nothing (the window shows through), <code>VIEWPORT</code> the theme&#x27;s viewport backdrop (<code>fill_token::VIEWPORT</code>: the Scene view), <code>BLACK</code> opaque black (the Game view: what a shipped game shows behind its picture; data, not a theme colour).

### `kit::picture_input` {#symbol-kit-picture-input}

```cpp
enum class picture_input : u8 {
    NONE = 0,
    SURFACE
};
```

How a picture takes input: <code>NONE</code> passive and never hovered (the gizmo has the pointer), <code>SURFACE</code> an input surface that every mouse button holds and presses, out of keyboard navigation, which a later item may overlap (the camera drags, a pick, the game&#x27;s mouse).

### `kit::pin_state` {#symbol-kit-pin-state}

```cpp
enum class pin_state : u8 {
    OFF = 0,
    PINNED,
    COVERED,
    PARTIAL
};
```

What a pin shows about what the play session keeps of its target (the inspector&#x27;s pins): <code>OFF</code> nothing (the outline pin in faint; pressing pins it), <code>PINNED</code> a pin names exactly this target (the filled pin in persist on persistSoft; pressing unpins it), <code>COVERED</code> a wider pin keeps it (its component&#x27;s, its entity&#x27;s: the outline pin in persist on persistSoft, never pressed), <code>PARTIAL</code> pins inside keep part of it (the outline pin in persist; pressing pins the whole).

### `kit::strip_size` {#symbol-kit-strip-size}

```cpp
enum class strip_size : u8 {
    MAIN = 0,
    SUB,
    TOOL
};
```

A strip&#x27;s size: <code>MAIN</code> 40 (the toolbar: chrome fill, padding <code>PAD_CONTROL</code>, gap <code>GAP_TOOLBAR</code>), <code>SUB</code> 32 (the view-options strip: padding <code>PAD_SEARCH</code>, gap <code>GAP_HEADER</code>), <code>TOOL</code> 30 (a panel&#x27;s tool row: padding <code>PAD_CONTROL</code>, gap <code>GAP_HEADER</code>). <code>SUB</code> and <code>TOOL</code> are not filled: they show the panel behind them.

## Forward Declarations

### `ImDrawListSplitter` {#symbol-imdrawlistsplitter}

```cpp
struct ImDrawListSplitter;
```

### `ImFont` {#symbol-imfont}

```cpp
struct ImFont;
```

### `ImGuiContext` {#symbol-imguicontext}

```cpp
struct ImGuiContext;
```

### `ImGuiWindow` {#symbol-imguiwindow}

```cpp
struct ImGuiWindow;
```

### `kit::dock_chrome::hook_bridge` {#symbol-kit-dock-chrome-hook-bridge}

```cpp
struct hook_bridge;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::FLOATING_PANEL_HEIGHT"></a><code>kit::FLOATING_PANEL_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">560.0</span>f</code> |  |
| <a id="variable-kit::FLOATING_PANEL_SHADOW"></a><code>kit::FLOATING_PANEL_SHADOW</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">8.0</span>f</code> | The soft shadow around a floating panel, in pixels at 100 % (as a popup&#x27;s, <code>POPUP_SHADOW</code>). |
| <a id="variable-kit::FLOATING_PANEL_WIDTH"></a><code>kit::FLOATING_PANEL_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">480.0</span>f</code> | The size a panel first opened floating takes, in pixels at 100 % (the kit&#x27;s scale applies), unless the panel names its own (<code>panel_shell::set_floating_size</code>): a usable window, never the size of its first frame&#x27;s contents. |
| <a id="variable-kit::MAX_BAR_NAME"></a><code>kit::MAX_BAR_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">63</span></code> | The longest window name a <code><a href="containers/kit-viewport-bar.html">viewport_bar</a></code> or a screen takes, in bytes (ImGui needs it NUL-terminated, so it is copied). |
| <a id="variable-kit::MAX_CHANGE_LABEL"></a><code>kit::MAX_CHANGE_LABEL</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">127</span></code> | The longest change-dot tooltip an open section keeps for its late dot, in bytes (a longer one is cut at a character boundary). |
| <a id="variable-kit::MAX_DIVIDER_PIECES"></a><code>kit::MAX_DIVIDER_PIECES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">16</span></code> | The most pieces a section&#x27;s divider line keeps between the notes that cover it; past them, the rest of the section draws no line. |
| <a id="variable-kit::MAX_OVERLAY_KEY"></a><code>kit::MAX_OVERLAY_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">63</span></code> | The longest key an overlay card or a banner takes, in bytes: the key is copied, so it need not outlive the scope (a key made with <code>std::format</code> for the view it is drawn in). |
| <a id="variable-kit::MAX_OVERLAY_SPANS"></a><code>kit::MAX_OVERLAY_SPANS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">16</span></code> | The most spans one card or banner holds. |
| <a id="variable-kit::MAX_STATUS_SEGMENTS"></a><code>kit::MAX_STATUS_SEGMENTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">16</span></code> | The most segments a <code><a href="containers/kit-status-strip.html">status_strip</a></code> holds. |
| <a id="variable-kit::OVERLAY_LINE_GAP"></a><code>kit::OVERLAY_LINE_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">3.0</span>f</code> | The gap between a card&#x27;s lines, in pixels at 100 % (the stats chip&#x27;s gap 3). |
| <a id="variable-kit::OWN_WINDOW_LEAST"></a><code>kit::OWN_WINDOW_LEAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a></code> | <code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">640.0</span>f,<wbr> <span class="mi">360.0</span>f)</code> | The least size of a window of its own (<code>panel_shell::set_window</code>), in pixels at 100 %. |
| <a id="variable-kit::PAGE_BLOCK_GAP"></a><code>kit::PAGE_BLOCK_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">14.0</span>f</code> |  |
| <a id="variable-kit::PAGE_LABEL"></a><code>kit::PAGE_LABEL</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">200.0</span>f</code> |  |
| <a id="variable-kit::PAGE_LABEL_GAP"></a><code>kit::PAGE_LABEL_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">14.0</span>f</code> |  |
| <a id="variable-kit::PAGE_ROW"></a><code>kit::PAGE_ROW</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">26.0</span>f</code> | The sizes of a page (<code>property_grid_props::page</code>), in pixels at 100 %: a row&#x27;s height and the gap under it, the label column and the gap after it, the line of the page&#x27;s title, and the gap between the page&#x27;s blocks (its title, its rows, a subheading). |
| <a id="variable-kit::PAGE_ROW_GAP"></a><code>kit::PAGE_ROW_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">9.0</span>f</code> |  |
| <a id="variable-kit::PAGE_TITLE_LINE"></a><code>kit::PAGE_TITLE_LINE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">20.0</span>f</code> |  |
| <a id="variable-kit::PREFAB_BANNER_HEIGHT"></a><code>kit::PREFAB_BANNER_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">28.0</span>f</code> | The least height of a <code>PREFAB</code> banner in the flow, in pixels at 100 % (the mockup&#x27;s prefab banner,its CSS line box with the padding and the edge): its spans are centred in it. |
| <a id="variable-kit::PROPERTY_VALUES_WIDTH"></a><code>kit::PROPERTY_VALUES_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">190.0</span>f</code> | The least values slot, at 100 %, that a grid of long labels keeps for its rows (<code>property_label_room</code>): room for a vector&#x27;s three fields, each after its 15 px tag. An inspector 340 px wide gives its rows&#x27; values 211. |
| <a id="variable-kit::REVEAL_FADE_SECONDS"></a><code>kit::REVEAL_FADE_SECONDS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.6</span>f</code> | How long the highlight then takes to fade out, in seconds. |
| <a id="variable-kit::REVEAL_HOLD_SECONDS"></a><code>kit::REVEAL_HOLD_SECONDS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1.0</span>f</code> | How long a revealed row stays highlighted at full strength, in seconds of ImGui&#x27;s clock. |
| <a id="variable-kit::REVEAL_PATIENCE"></a><code>kit::REVEAL_PATIENCE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">3</span></code> | How many frames of a grid a reveal request waits for its target before it is dropped (the target&#x27;s entity may be selected in the frame the request is made and shown from the next). |
| <a id="variable-kit::WINDOW_CLOSE_KEY"></a><code>kit::WINDOW_CLOSE_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"window_close"</span></code> |  |
| <a id="variable-kit::WINDOW_HEADER_KEY"></a><code>kit::WINDOW_HEADER_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"window_header"</span></code> | The keys of a window of its own in the frame record: its header (a <code>CONTAINER</code> with the title as its text) and the close button at the header&#x27;s right. |

## Functions

### Public

#### `kit::arrange_overlay` {#function-kit-arrange-overlay}

<div class="function-declaration" id="function-kit-arrange-overlay-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="containers/kit-overlay-arrangement.html">overlay_arrangement</a> arrange_overlay( std::span&lt;<span class="k">const</span> <a href="containers/kit-overlay-span.html">overlay_span</a>&gt; spans, <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;padding, <a href="../../../engine/core/types.html#symbol-f32">f32</a> lineGap, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Arranges spans (at most <code>MAX_OVERLAY_SPANS</code>) from the origin: <code>padding</code> (x, y, at the tokens&#x27; scale already) inside, a line&#x27;s spans <code>GAP_ROW</code> apart (an icon and its text counted as one span), lines <code>lineGap</code> apart, each line as tall as its tallest role and its spans centred on it. <code>width</code> 0 sizes the overlay to its widest line; a larger one keeps that width, each line&#x27;s trailing spans then right-aligned before the padding (a banner across a panel). The size is rounded up to whole pixels. Pure.</p>

#### `kit::arrange_property_row` {#function-kit-arrange-property-row}

<div class="function-declaration" id="function-kit-arrange-property-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="containers/kit-property-row-slots.html">property_row_slots</a> arrange_property_row( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;row, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <a href="../../../engine/core/types.html#symbol-f32">f32</a> labelWidth = <span class="mi">0.0</span>f ) <span class="k">noexcept</span>;</code></pre></div>

<p>The slots of a property row at <code>row</code> (the body&#x27;s width): [status <code>ICON_STATUS</code>][label][values, the rest], the label <code>GAP_ROW</code> after the status column and <code>property_label_width(labelWidth)</code> wide (<code>LABEL_WIDTH</code> by default). From the label to the values are half of <code>GAP_ROW</code>, the section&#x27;s divider line and <code>PAD_CONTROL</code>, the values&#x27; room at the row&#x27;s end too: 3 | line | 10 at 100 %, whether the grid draws a line or not. The status column is on every row, in edit and in play, so a label starts at the same x whatever the column shows; no row keeps a pin slot at its end. Every slot is the row&#x27;s height (a dot or pin is centred in the status column by the row). At 320 px (a 340 px inspector less its padding) the slots are 11 | 78 | 211 at x 10, 27 and 119. Pure.</p>

#### `kit::arrange_status` {#function-kit-arrange-status}

<div class="function-declaration" id="function-kit-arrange-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="containers/kit-status-arrangement.html">status_arrangement</a> arrange_status( std::span&lt;<span class="k">const</span> <a href="containers/kit-status-segment.html">status_segment</a>&gt; segments, <a href="../../../engine/core/types.html#symbol-f32">f32</a> origin, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Where a status strip&#x27;s segments land (pure): one box per segment in order along the strip from <code>origin</code> over <code>width</code> (padding <code>PAD_CONTROL</code> at both ends, <code>GAP_STATUS</code> between segments and around the flexible space that separates the leading segments from the trailing ones). Too narrow, the leading segments keep their sizes and <code>overflow</code> says by how much.</p>

#### `kit::banner_height` {#function-kit-banner-height}

<div class="function-declaration" id="function-kit-banner-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> banner_height( <a href="tokens.html#symbol-kit-tone">tone</a> emphasis, std::span&lt;<span class="k">const</span> <a href="containers/kit-overlay-span.html">overlay_span</a>&gt; spans, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The height a banner of a tone takes for its spans: their arranged height with the tone&#x27;s padding, and for a <code>PREFAB</code> banner at least <code>PREFAB_BANNER_HEIGHT</code> at the tokens&#x27; scale (rounded). Reserve this for a banner in the flow. Pure.</p>

#### `kit::banner_padding` {#function-kit-banner-padding}

<div class="function-declaration" id="function-kit-banner-padding-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> banner_padding(<a href="tokens.html#symbol-kit-tone">tone</a> emphasis, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>The padding inside a banner of a tone, at the tokens&#x27; scale (x across, y down). Pure.</p>

#### `kit::first_floating_place` {#function-kit-first-floating-place}

<div class="function-declaration" id="function-kit-first-floating-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> first_floating_place( <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size, <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;workMin, <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;workSize, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>The size and place a panel first opened floating takes (no layout file places its window): <code>size</code> (at 100 %) at the tokens&#x27; scale, held to the work area less a tab bar&#x27;s height (<code>TAB_BAR</code>) on each side and at least one tab bar square, centred in the work area. <code>workMin</code> and <code>workSize</code> are the work area&#x27;s corner and size. Pure.</p>

#### `kit::height_of` {#function-kit-height-of}

<div class="function-declaration" id="function-kit-height-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> height_of(<a href="containers.html#symbol-kit-strip-size">strip_size</a> size, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A strip&#x27;s height in pixels at the tokens&#x27; scale, without its bottom line.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="containers/kit-status-segment.html">status_segment</a> &amp;segment, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A segment&#x27;s size: its parts and their gap, by the status bar&#x27;s height. Pure.</p>

#### `kit::picture` {#function-kit-picture}

<div class="function-declaration" id="function-kit-picture-1"><pre><code><span class="na">CONJURE_API</span> <a href="containers/kit-picture-reply.html">picture_reply</a> picture( std::string_view key, <span class="k">const</span> <a href="containers/kit-picture-props.html">picture_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A picture (<code>widget_kind::PICTURE</code>, keyed <code>key</code>; a <code>SURFACE</code> needs a key) in <code>bounds</code>, or at the layout cursor across the width and height left in the window&#x27;s content region: its backdrop, the texture stretched over it (only a texture the caller knows the ImGui renderer holds: an unknown one draws the font atlas), then the play border. Replaces <code>ImGui::Image</code> for the Scene and Game views; overlays go over it after it. Main thread, inside an ImGui frame and window, with a current kit context.</p>

#### `kit::place_overlay` {#function-kit-place-overlay}

<div class="function-declaration" id="function-kit-place-overlay-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> place_overlay( <span class="k">const</span> <a href="containers/kit-overlay-anchor.html">overlay_anchor</a> &amp;anchor, <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle of <code>size</code> at an anchor, its corner on whole pixels. Pure.</p>

#### `kit::property_label_room` {#function-kit-property-label-room}

<div class="function-declaration" id="function-kit-property-label-room-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> property_label_room(<a href="../../../engine/core/types.html#symbol-f32">f32</a> gridWidth, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>The widest label slot, in pixels at 100 % as <code>property_grid_props::labelWidth</code> takes it, that a grid <code>gridWidth</code> pixels wide gives its rows while their values keep <code>PROPERTY_VALUES_WIDTH</code> at the tokens&#x27; scale: the rows&#x27; width (the grid&#x27;s less <code>PAD_CONTROL</code> at each side) less the status column, the values and the gaps between them, whole pixels; never under <code>LABEL_WIDTH</code>, and <code>LABEL_WIDTH</code> for a width that is not finite. A grid of long labels takes the smaller of its widest label and this, so its values never shrink for them. Pure.</p>

#### `kit::property_label_width` {#function-kit-property-label-width}

<div class="function-declaration" id="function-kit-property-label-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> property_label_width(<a href="../../../engine/core/types.html#symbol-f32">f32</a> labelWidth, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>The label slot of a property row in pixels at the tokens&#x27; scale: <code>labelWidth</code> (pixels at 100 %) times the scale, rounded to whole pixels, where that is wider than <code>LABEL_WIDTH</code>; <code>LABEL_WIDTH</code> otherwise, and for a width that is not finite. Pure.</p>

#### `kit::reveal_strength` {#function-kit-reveal-strength}

<div class="function-declaration" id="function-kit-reveal-strength-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> reveal_strength(<a href="../../../engine/core/types.html#symbol-f64">f64</a> elapsed) <span class="k">noexcept</span>;</code></pre></div>

<p>The strength of a reveal&#x27;s highlight <code>elapsed</code> seconds after it started: 1 for <code>REVEAL_HOLD_SECONDS</code>, then down to 0 over <code>REVEAL_FADE_SECONDS</code>; 1 before it started (a negative time), 0 for a time that is not a number. Pure.</p>

#### `kit::spell_window_name` {#function-kit-spell-window-name}

<div class="function-declaration" id="function-kit-spell-window-name-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> spell_window_name(std::string &amp;name, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, std::string_view registryName);</code></pre></div>

<p>The window name that gives a dock tab <code>width</code> pixels: chrome spacer glyphs whose advances add up to the label width ImGui lays such a tab out for (the width less 1: the chrome&#x27;s <code>FramePadding.x</code> is 0 and ImGui adds 1), followed by &quot;###&lt;<code>registryName</code>&gt;&quot;, which is the window&#x27;s identity. <code>width</code> is taken in whole pixels; below 1 it gives no spacers. Written into <code>name</code>, whose memory is reused.</p>

#### `kit::tab_width` {#function-kit-tab-width}

<div class="function-declaration" id="function-kit-tab-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> tab_width( std::string_view title, <span class="k">const</span> <a href="containers/kit-tab-decoration.html">tab_decoration</a> &amp;decoration, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The width of a dock tab showing <code>title</code> and <code>decoration</code> (12 + [12 icon + 6] + title + [6 + badge] + [6 + dot] + [6 + unsaved dot] + 12 + the 1 px divider), its title in <code>BODY</code>, at the tokens&#x27; scale, rounded up to whole pixels. Pure.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="containers.html#symbol-kit-bar-edge">bar_edge</a> edge) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;top&quot;, &quot;bottom&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="containers.html#symbol-kit-strip-size">strip_size</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;main&quot;, &quot;sub&quot;, &quot;tool&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="containers.html#symbol-kit-pin-state">pin_state</a> state) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;off&quot;, &quot;pinned&quot;, &quot;covered&quot;, &quot;partial&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="containers.html#symbol-kit-overlay-corner">overlay_corner</a> corner) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;<code>top_left</code>&quot;, &quot;<code>top_right</code>&quot;, &quot;<code>bottom_left</code>&quot;, &quot;<code>bottom_right</code>&quot;; &quot;&quot; outside the enumeration.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
