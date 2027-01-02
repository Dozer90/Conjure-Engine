---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# popups.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/popups.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit&#x27;s popups: the main menu bar, menus with hover-open submenus, menu items, separators, context menus, a widget&#x27;s popup menu, the popup list of rows, modal dialogs and the tooltip. They live on ImGui&#x27;s popup stack and keep ImGui&#x27;s behaviour: keyboard navigation, moving between the menu bar&#x27;s menus with the pointer, hover-open submenus with ImGui&#x27;s aim triangle, a click outside closing them, Escape closing the top one and giving the focus back to the window that had it. The kit alone draws them, from tokens: ImGui draws no fill, edge, text, check mark, arrow or close button of its own.</p>

## Structs

| File | Description |
|---|---|
| [`kit::context_menu_props`](popups/kit-context-menu-props.md) | A context menu&#x27;s target, and for a window whether a right click on one of its items opens it too. |
| [`kit::dialog_body_span`](popups/kit-dialog-body-span.md) | The widths a dialog&#x27;s body may take, in pixels: <code>least</code> that of a dialog at its least width, <code>most</code> that of a dialog <code>DIALOG_MAX_SHARE</code> of the work area wide, never below <code>least</code>. |
| [`kit::dialog_buttons`](popups/kit-dialog-buttons.md) | The buttons of a dialog&#x27;s row, right-aligned in this order: the default (<code>PRIMARY</code>), an extra one, an alternative, and the cancel button (<code>FRAMED</code>). An empty label leaves its button out. |
| [`kit::dialog_props`](popups/kit-dialog-props.md) | A dialog&#x27;s title and least width. |
| [`kit::list_row`](popups/kit-list-row.md) | One row of a popup list: an optional leading icon, its text (<code>BODY</code>, text) and a detail after it (a value in <code>MONO</code>, muted, by default; a note in <code>BODY</code>, faint, for a row whose target is gone). A row not enabled is drawn disabled and can never be chosen. |
| [`kit::list_row_parts`](popups/kit-list-row-parts.md) | Where the parts of a popup list row land: each an empty rectangle when the row has no such part. |
| [`kit::menu_columns`](popups/kit-menu-columns.md) | The optional columns every row of a menu shares: a leading icon column when any row has an icon, and a trailing mark column when any row shows a check or opens a submenu. |
| [`kit::menu_item_props`](popups/kit-menu-item-props.md) | A menu item: an optional leading icon, the label, a shortcut hint or a detail, and a check mark. |
| [`kit::menu_props`](popups/kit-menu-props.md) | A menu: its title in a menu bar, or its row in a menu or popup (a submenu). |
| [`kit::menu_row_parts`](popups/kit-menu-row-parts.md) | Where the parts of a menu row land: each an empty rectangle when the row has no such part. |
| [`kit::popup_list_props`](popups/kit-popup-list-props.md) | Where a popup list goes, what it shows without rows, and the row of the opener&#x27;s current value. |
| [`kit::popup_list_search`](popups/kit-popup-list-search.md) | Keep one per searchable popup. Its rows stay fixed for one opening. The list clears the text on opening, measures once, and keeps the original row indices for the life of each query. |
| [`kit::popup_menu_props`](popups/kit-popup-menu-props.md) | Where a popup opened by a widget goes: below <code>anchor</code> (above it when there is no room below), at least as wide. |

## Classes

| File | Description |
|---|---|
| [`kit::context_menu`](popups/kit-context-menu.md) | A context menu: opened by the right mouse button released over its target, at the pointer, in the menu look with menu items inside; it closes on a press of one of its items, Escape or a click outside. Its key names its popup; an empty key takes the id of the item submitted last (<code>ITEM</code>) or &quot;<code>window_context</code>&quot; (<code>WINDOW</code>), as ImGui does. Without a target (<code>NONE</code>) it looks for no click: whoever saw one opens it with <code>open_popup(key)</code>. Cannot be copied or moved. |
| [`kit::menu`](popups/kit-menu.md) | A menu, ImGui&#x27;s BeginMenu drawn by the kit. In a menu bar its title is a ghost button that opens the menu below it on a click (or Enter, or Down while the keyboard is on the title), and, once one menu of the bar is open, whenever the pointer moves onto it. In a menu its row opens the submenu beside it when the pointer rests on it (ImGui&#x27;s aim triangle keeps the submenu open while the pointer moves towards it), on a click, Enter or Right; Left closes it again. Its key hashes as a label in the current id stack and is the id of both the title and the popup (as ImGui&#x27;s BeginMenu gives a label). A menu submitted twice in a frame with one key appends to the first. The title or row is recorded as a <code>MENU</code> with its key and label. Cannot be copied or moved. |
| [`kit::menu_bar`](popups/kit-menu-bar.md) | The main menu bar: ImGui&#x27;s main menu bar window (&quot;##MainMenuBar&quot;) across the top of the main viewport, its menus on ImGui&#x27;s menu layer, so Left and Right in an open menu close it and move the keyboard to the title beside (Down opens that one), as ImGui&#x27;s own menu bar does. It is <code>menu_bar_height()</code> tall, the title chrome fill (<code>fill_token::TITLE</code>) over <code>MENU_BAR</code> with a line2 edge below, and records itself as a <code>CONTAINER</code> keyed &quot;<code><a href="popups/kit-menu-bar.html">menu_bar</a></code>&quot;. Submit it before the bars that go under it (<code><a href="containers/kit-viewport-bar.html">viewport_bar</a></code> <code>TOP</code>). Cannot be copied or moved. |
| [`kit::modal_dialog`](popups/kit-modal-dialog.md) | A modal dialog on ImGui&#x27;s popup stack: <code>open_popup(key)</code>, then this scope each frame. It dims what is behind it (ImGui&#x27;s modal dim, the <code>PRIMITIVE</code> ModalWindowDimBg, in <code>SHADE</code>), opens centred on the main viewport and sizes itself from its content, at least <code>props.minWidth</code> wide; it narrows again when its content does. One that grows stays where it is, and is lifted only as far as its foot would leave the work area. The kit draws all of it: the <code>panel</code> surface with a <code>POPUP_LINE</code> edge and the shadow, the title row (<code>HEADER</code> tall, <code>head</code>, the title in <code>HEADING</code> strong, a line2 below; it is ImGui&#x27;s title bar, in which ImGui draws nothing and has no button; recorded as a <code>DIALOG</code> under the dialog&#x27;s key with its title), <code>DIALOG_PADDING</code> around the body, which the caller submits at the cursor, and the button row (<code>buttons()</code>). A dialog taller than ImGui lets a popup grow (the main viewport&#x27;s work area) scrolls its body and button row under the title row, with the wheel, the keyboard or its scrollbar. Nothing but the dialog takes the pointer or the keyboard while it is open. The caller closes it (<code>close()</code>); the focus then goes back to the window that had it. Cannot be copied or moved. |
| [`kit::popup_menu`](popups/kit-popup-menu.md) | A popup of menu items opened by a widget (a dropdown&#x27;s menu): <code>open_popup(key)</code> in the frame the widget is pressed, then this scope each frame. It is the menu look, sized from its items, at least as wide as its anchor (unless <code>openerWidth</code> is <code>false</code>) and at most <code>MENU_MAX_WIDTH</code> (or the anchor&#x27;s width), and closes on a press of one of its items, Escape or a click outside. Cannot be copied or moved. |

## Enumerations

### `kit::context_target` {#symbol-kit-context-target}

```cpp
enum class context_target : u8 {
    ITEM = 0,           // the item submitted last (ImGui's BeginPopupContextItem)
    WINDOW,             // the current window (ImGui's BeginPopupContextWindow)
    NONE                // nothing: open_popup() with the menu's key opens it (a property row's menu_requested())
};
```

What a right click opens a context menu on.

### `kit::dialog_choice` {#symbol-kit-dialog-choice}

```cpp
enum class dialog_choice : u8 {
    NONE = 0,
    CONFIRM,
    ALTERNATIVE,
    CANCEL,
    EXTRA
};
```

What a dialog&#x27;s button row reported this frame.

## Forward Declarations

### `kit::kit_context` {#symbol-kit-kit-context}

```cpp
class kit_context;
```

### `kit::layout_host` {#symbol-kit-layout-host}

```cpp
class layout_host;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::DIALOG_MAX_SHARE"></a><code>kit::DIALOG_MAX_SHARE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.75</span>f</code> | The widest a dialog grows with its content, padding included, as a share of the main viewport&#x27;s work area (its body is that less <code>DIALOG_PADDING</code> at both sides, <code>dialog_body_span_of</code>): three quarters leaves the dimmed editor showing at both sides, so a wide dialog still reads as one over the editor rather than as a window of its own, and at 1280 px its body still holds a compiler message and its location (about 110 cells of the <code>LOG</code> font at 100 %). Content wider than the body is cut (a list&#x27;s lines end in an ellipsis and show whole in a tooltip). |
| <a id="variable-kit::DIALOG_MIN_WIDTH"></a><code>kit::DIALOG_MIN_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">360.0</span>f</code> | The least width of a dialog, in pixels at 100 %: it grows with its content from there. |
| <a id="variable-kit::DIALOG_PADDING"></a><code>kit::DIALOG_PADDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">12.0</span>f</code> | A dialog&#x27;s padding around its body and button row, in pixels at 100 %. |
| <a id="variable-kit::KEYBOARD_TOOLTIP_DELAY"></a><code>kit::KEYBOARD_TOOLTIP_DELAY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">1.0</span></code> | How long, in seconds, the keyboard&#x27;s focus rests on an item a navigation key moved it to before the item&#x27;s tooltip shows (the tooltip rule, <code>kit_context::tooltip_allowed</code>): a deliberate dwell, past ImGui&#x27;s own 0.4 s, so moving through items with the keys shows none of them. |
| <a id="variable-kit::MENU_BAR_GAP"></a><code>kit::MENU_BAR_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">2.0</span>f</code> | The gap between the menu bar&#x27;s titles, in pixels at 100 %. |
| <a id="variable-kit::MENU_BAR_PADDING"></a><code>kit::MENU_BAR_PADDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">6.0</span>f</code> | The menu bar&#x27;s padding before its first title, in pixels at 100 % (the mockup&#x27;s 0 6). |
| <a id="variable-kit::MENU_MAX_WIDTH"></a><code>kit::MENU_MAX_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">480.0</span>f</code> | The widest a menu grows (a bar&#x27;s menu, a submenu, a context menu, a popup menu unless its opener is wider), in pixels at 100 %, as a popup list: a longer row&#x27;s label ends in an ellipsis and its shortcut keeps its width. |
| <a id="variable-kit::MENU_SEPARATOR_SPACE"></a><code>kit::MENU_SEPARATOR_SPACE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | The space above and below a menu separator&#x27;s line, in pixels at 100 %. |
| <a id="variable-kit::MENU_SHORTCUT_GAP"></a><code>kit::MENU_SHORTCUT_GAP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">16.0</span>f</code> | The gap between a menu item&#x27;s label and its shortcut, in pixels at 100 %. |
| <a id="variable-kit::POPUP_LIST_MAX_WIDTH"></a><code>kit::POPUP_LIST_MAX_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">480.0</span>f</code> | The widest a popup list grows, in pixels at 100 %: longer rows end in an ellipsis. |
| <a id="variable-kit::POPUP_LIST_VISIBLE_ROWS"></a><code>kit::POPUP_LIST_VISIBLE_ROWS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">12</span></code> | How many rows a popup list shows before it scrolls. |
| <a id="variable-kit::POPUP_PADDING"></a><code>kit::POPUP_PADDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | The padding between a popup&#x27;s edge and its rows (menus, context menus, popup lists), in pixels at 100 %. |
| <a id="variable-kit::POPUP_SHADOW"></a><code>kit::POPUP_SHADOW</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">8.0</span>f</code> | How far a popup&#x27;s shadow reaches beyond its edge, in pixels at 100 %: <code>SHADE</code>, deepest at the edge. |
| <a id="variable-kit::PROMPT_TITLE_HEIGHT"></a><code>kit::PROMPT_TITLE_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">20.0</span>f</code> | The height of a prompt&#x27;s title of one line, at 100 %. |
| <a id="variable-kit::TOOLTIP_MAX_WIDTH"></a><code>kit::TOOLTIP_MAX_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">480.0</span>f</code> | The widest a tooltip&#x27;s text runs before it wraps, in pixels at 100 % (as a menu and a popup list grow at most), and never wider than the display less the tooltip&#x27;s padding. |
| <a id="variable-kit::TOOLTIP_PADDING_Y"></a><code>kit::TOOLTIP_PADDING_Y</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | The padding inside a tooltip, in pixels at 100 %: <code>PAD_SEARCH</code> (8) across, this much down. |

## Functions

### Public

#### `kit::any_modal_open` {#function-kit-any-modal-open}

<div class="function-declaration" id="function-kit-any-modal-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> any_modal_open() <span class="k">noexcept</span>;</code></pre></div>

<p>True while a modal dialog is open, whoever opened it: something waits for an answer. False without a current ImGui context.</p>

#### `kit::any_popup_open` {#function-kit-any-popup-open}

<div class="function-declaration" id="function-kit-any-popup-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> any_popup_open() <span class="k">noexcept</span>;</code></pre></div>

<p>True while any popup, menu or modal dialog is open, at any level. Opening another at the lowest level would close it. False without a current ImGui context.</p>

#### `kit::arrange_list_row` {#function-kit-arrange-list-row}

<div class="function-declaration" id="function-kit-arrange-list-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="popups/kit-list-row-parts.html">list_row_parts</a> arrange_list_row( <span class="k">const</span> <a href="popups/kit-list-row.html">list_row</a> &amp;row, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Places a popup list row&#x27;s parts in <code>area</code>: the detail keeps its measured width up to half the space the text and the detail share, the text takes the rest; both end in an ellipsis where they do not fit. Pure.</p>

#### `kit::arrange_menu_row` {#function-kit-arrange-menu-row}

<div class="function-declaration" id="function-kit-arrange-menu-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="popups/kit-menu-row-parts.html">menu_row_parts</a> arrange_menu_row( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;row, <a href="../../../engine/core/types.html#symbol-f32">f32</a> shortcutWidth, <span class="k">const</span> <a href="popups/kit-menu-columns.html">menu_columns</a> &amp;columns, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>Places a menu row&#x27;s parts in <code>row</code> (<code><a href="popups/kit-menu-row-parts.html">menu_row_parts</a></code>). A row narrower than its natural width gives the label what is left, which an ellipsis then ends. Pure.</p>

#### `kit::close_current_popup` {#function-kit-close-current-popup}

<div class="function-declaration" id="function-kit-close-current-popup-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> close_current_popup();</code></pre></div>

<p>Closes the popup being drawn (and the menus it opened from); nothing outside a popup.</p>

#### `kit::close_popup` {#function-kit-close-popup}

<div class="function-declaration" id="function-kit-close-popup-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> close_popup(std::string_view key);</code></pre></div>

<p>Closes the popup of this key when it is open at the current level of the popup stack (where its scope is drawn, as <code>open_popup</code>), with the popups opened from it; the focus goes back to the window under it. Nothing for an empty key or a popup that is not open there. For a popup whose opener can no longer act (an opener disabled while its popup is up).</p>

#### `kit::dialog_body_span_of` {#function-kit-dialog-body-span-of}

<div class="function-declaration" id="function-kit-dialog-body-span-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="popups/kit-dialog-body-span.html">dialog_body_span</a> dialog_body_span_of( <a href="../../../engine/core/types.html#symbol-f32">f32</a> minWidth, <a href="../../../engine/core/types.html#symbol-f32">f32</a> workWidth, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>The widths the body of a dialog may take in a work area <code>workWidth</code> wide: from that of the dialog at its least width <code>minWidth</code> (at 100 %, as <code>dialog_props::minWidth</code>) to that of the dialog at <code>DIALOG_MAX_SHARE</code> of the work area, each less <code>DIALOG_PADDING</code> at both sides at the tokens&#x27; scale. A body sized from its content within them (a list from its widest line) sizes the dialog, which grows and narrows with it. Pure.</p>

<div class="function-declaration" id="function-kit-dialog-body-span-of-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="popups/kit-dialog-body-span.html">dialog_body_span</a> dialog_body_span_of(<a href="../../../engine/core/types.html#symbol-f32">f32</a> minWidth);</code></pre></div>

<p><code>dialog_body_span_of</code> in the current kit context&#x27;s main viewport&#x27;s work area; zero without a current context.</p>

#### `kit::is_popup_open` {#function-kit-is-popup-open}

<div class="function-declaration" id="function-kit-is-popup-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_popup_open(std::string_view key);</code></pre></div>

<p>True while the popup of this key is open at the current level of the popup stack.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="popups/kit-menu-props.html">menu_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A menu bar title&#x27;s size: the label (<code>CONTROL</code>) with <code>PAD_CONTROL</code> on each side, by <code>CONTROL_TINY</code>. Pure.</p>

<div class="function-declaration" id="function-kit-measure-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="popups/kit-menu-item-props.html">menu_item_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A menu item&#x27;s natural size: <code>menu_row_width</code> with its own columns (an icon column when it has an icon and is not nested, a mark column when checked) and its shortcut, or its detail without one, by <code>CONTROL_TINY</code>. Pure.</p>

<div class="function-declaration" id="function-kit-measure-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="popups/kit-list-row.html">list_row</a> &amp;row, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A popup list row&#x27;s natural size: <code>PAD_CONTROL</code>, the icon (<code>ICON</code> and <code>GAP_ROW</code>) when it has one, the text, then <code>MENU_SHORTCUT_GAP</code> and the detail when it has one, and <code>PAD_CONTROL</code>, by <code>ROW</code>. Pure.</p>

<div class="function-declaration" id="function-kit-measure-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="popups/kit-dialog-buttons.html">dialog_buttons</a> &amp;buttons, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A dialog&#x27;s button row&#x27;s natural size: its buttons (<code>REGULAR</code>, as <code>kit::button</code> measures them) <code>GAP_ROW</code> apart, by <code>CONTROL_HEIGHT</code>; zero for a row without buttons. Pure.</p>

#### `kit::menu_bar_height` {#function-kit-menu-bar-height}

<div class="function-declaration" id="function-kit-menu-bar-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> menu_bar_height(<span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>The menu bar&#x27;s height: <code>MENU_BAR</code> plus its <code>LINE_WIDTH</code> edge below (27 at 100 %).</p>

#### `kit::menu_choice` {#function-kit-menu-choice}

<div class="function-declaration" id="function-kit-menu-choice-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> menu_choice(std::string_view key, std::string_view label, <span class="k">bool</span> selected);</code></pre></div>

<p>A dropdown choice in a grouped menu. Highlights the current value as in a popup list.</p>

#### `kit::menu_item` {#function-kit-menu-item}

<div class="function-declaration" id="function-kit-menu-item-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> menu_item(std::string_view key, <span class="k">const</span> <a href="popups/kit-menu-item-props.html">menu_item_props</a> &amp;props);</code></pre></div>

<p>A menu item, ImGui&#x27;s MenuItem drawn by the kit (<code>widget_kind::MENU_ITEM</code>, its label recorded). It presses when the mouse button is released over it, wherever it went down (a press on a title, dragged to an item, chooses it), and on Enter or Space while it has the keyboard focus; the pointer moves the keyboard focus to it. A press closes the popup unless <code>ImGuiItemFlags_AutoClosePopups</code> is off or the row is a group heading. On a heading Right also presses when collapsed and Left when expanded. The caller toggles the group on a press. A disabled item takes no hover and never presses, not even through <code>ImGui::ActivateItemByID</code>. In a menu bar it is a title without a shortcut, its check shown as the open look. A shortcut and a detail together assert (the shortcut shows in a build without asserts). Returns whether it was pressed this frame.</p>

#### `kit::menu_row_width` {#function-kit-menu-row-width}

<div class="function-declaration" id="function-kit-menu-row-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> menu_row_width( <a href="../../../engine/core/types.html#symbol-f32">f32</a> labelWidth, <a href="../../../engine/core/types.html#symbol-f32">f32</a> shortcutWidth, <span class="k">const</span> <a href="popups/kit-menu-columns.html">menu_columns</a> &amp;columns, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>A menu row&#x27;s natural width: <code>PAD_CONTROL</code>, the icon column (<code>ICON</code> and <code>GAP_ROW</code>) when <code>columns</code> has it, the label, <code>MENU_SHORTCUT_GAP</code> and the shortcut when there is one, the mark column (<code>GAP_ROW</code> and <code>ICON_SMALL</code>) when <code>columns</code> has it, and <code>PAD_CONTROL</code>. Pure.</p>

#### `kit::menu_search_index` {#function-kit-menu-search-index}

<div class="function-declaration" id="function-kit-menu-search-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a> menu_search_index(<a href="../../../engine/core/types.html#symbol-usize">usize</a> count);</code></pre></div>

<p>Call just before <code>count</code> consecutive results in a popup menu. Returns the index to highlight and accept from the search field: the visible row under the pointer, or zero for the best match when no row has the pointer.</p>

#### `kit::menu_separator` {#function-kit-menu-separator}

<div class="function-declaration" id="function-kit-menu-separator-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> menu_separator();</code></pre></div>

<p>A separator between groups of a menu&#x27;s items (<code>widget_kind::SEPARATOR</code>): a <code>POPUP_LINE</code> line across the rows&#x27; width with <code>MENU_SEPARATOR_SPACE</code> above and below. In a menu bar, the vertical .sep between titles.</p>

#### `kit::open_popup` {#function-kit-open-popup}

<div class="function-declaration" id="function-kit-open-popup-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> open_popup(std::string_view key);</code></pre></div>

<p>Opens the popup of this key (a <code><a href="popups/kit-popup-menu.html">popup_menu</a></code>, <code>popup_list</code> or <code><a href="popups/kit-modal-dialog.html">modal_dialog</a></code>) at the current level of the popup stack: call it where its scope is drawn (the same id stack and popup level), in the frame its opener was pressed. A popup open already stays as it is. Nothing for an empty key.</p>

#### `kit::popup_id` {#function-kit-popup-id}

<div class="function-declaration" id="function-kit-popup-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> popup_id(std::string_view key);</code></pre></div>

<p>The id a popup of this key gets in the current id stack (as <code>widget_id</code>); 0 for an empty key.</p>

#### `kit::popup_list` {#function-kit-popup-list}

<div class="function-declaration" id="function-kit-popup-list-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt; popup_list( std::string_view key, std::span&lt;<span class="k">const</span> <a href="popups/kit-list-row.html">list_row</a>&gt; rows, <span class="k">const</span> <a href="popups/kit-popup-list-props.html">popup_list_props</a> &amp;props = {} );</code></pre></div>

<p>A list of rows in a popup opened by a widget (the console&#x27;s level list, later the pickers): <code>open_popup(key)</code> in the frame the widget is pressed, then this each frame. It opens below its anchor (above when there is no room), takes the keyboard focus on its first row (or on <code>props.selected</code>&#x27;s, scrolled into view, a selected row: <code>ACCENT_SOFT</code>, its steps, everything on it in <code>ACCENT_TEXT</code>), moves it with Up and Down (scrolling to it), and scrolls with the wheel past <code>props.visibleRows</code>. A row is chosen by a click, or by Enter on the row that has the focus (also when the focus was set by the pointer, without the keyboard cursor showing); choosing one closes the list. A row not enabled (<code>list_row::enabled</code>) is drawn disabled, takes no hover or focus and is never chosen: without <code>props.selected</code> the keyboard starts on the first enabled row. While <code>props.selected</code>&#x27;s row is disabled, the keyboard starts on the enabled row nearest it (the one before it when two are as near), scrolled into view, so Enter right after opening chooses that row. The disabled selected row, drawn without the selected look, is in view beside it while the two are less than half <code>props.visibleRows</code> apart; farther apart, only the keyboard&#x27;s row is sure to be in view. Escape or a click outside closes it without a choice, and the focus goes back to the window that had it, on the opener. Rows are ghost <code>LIST_ROW</code> items keyed &quot;row&quot; under their index; only the visible ones are submitted (ImGui&#x27;s list clipper). Search takes initial focus above the scrollable rows. Enter with a query chooses the first enabled match after any pinned row. Returns the original, unfiltered index.</p>

#### `kit::popup_list_size` {#function-kit-popup-list-size}

<div class="function-declaration" id="function-kit-popup-list-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> popup_list_size( std::span&lt;<span class="k">const</span> <a href="popups/kit-list-row.html">list_row</a>&gt; rows, <span class="k">const</span> <a href="popups/kit-popup-list-props.html">popup_list_props</a> &amp;props, <a href="../../../engine/core/types.html#symbol-f32">f32</a> anchorWidth, <a href="../../../engine/core/types.html#symbol-f32">f32</a> scrollbarWidth, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A popup list&#x27;s window size: the widest row (or the empty line) and <code>POPUP_PADDING</code> on each side, plus <code>scrollbarWidth</code> when the rows scroll, rounded up to a whole pixel, at least <code>anchorWidth</code> (rounded up) and at most <code>maxWidth</code> at the tokens&#x27; scale (when that is less than the anchor, the anchor&#x27;s width); by the visible rows (at least one row&#x27;s height for the empty line) and <code>POPUP_PADDING</code> above and below. Pure.</p>

#### `kit::popup_px` {#function-kit-popup-px}

<div class="function-declaration" id="function-kit-popup-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> popup_px(<a href="../../../engine/core/types.html#symbol-f32">f32</a> base, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A popup constant (the values above, given at 100 %) in pixels at the tokens&#x27; scale, rounded to whole pixels.</p>

#### `kit::prompt_close_room` {#function-kit-prompt-close-room}

<div class="function-declaration" id="function-kit-prompt-close-room-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> prompt_close_room(<span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens);</code></pre></div>

<p>The room at the right end of a prompt&#x27;s title that the button which closes the prompt takes, with the gap before it, at the tokens&#x27; scale. What a prompt draws beside its title ends before it. Pure.</p>

#### `kit::prompt_form_row` {#function-kit-prompt-form-row}

<div class="function-declaration" id="function-kit-prompt-form-row-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> prompt_form_row(std::string_view name, <span class="k">bool</span> first);</code></pre></div>

<p>Starts a labelled prompt row. Only the first row keeps the normal gap above it.</p>

#### `kit::prompt_heading` {#function-kit-prompt-heading}

<div class="function-declaration" id="function-kit-prompt-heading-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> prompt_heading(std::string_view key, std::string_view text, <span class="k">bool</span> closable);</code></pre></div>

<p>A heading inside a prompt-style panel, drawn the same way as a prompt&#x27;s title. <code>closable</code> puts the button that closes a prompt at its right end. Returns whether that was pressed.</p>

#### `kit::prompt_size` {#function-kit-prompt-size}

<div class="function-declaration" id="function-kit-prompt-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string prompt_size(<a href="../../../engine/core/types.html#symbol-u64">u64</a> bytes);</code></pre></div>

<p>A compact size for a prompt. Counts in 1024s, with labels such as 100 MB and 5.2 GB.</p>

#### `kit::show_tooltip` {#function-kit-show-tooltip}

<div class="function-declaration" id="function-kit-show-tooltip-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> show_tooltip(std::string_view text);</code></pre></div>

<p>Shows <code>text</code> in a tooltip at the pointer now, whatever is hovered (a widget that knows its own hover): a <code>CAPTION</code> label on the <code>POPUP</code> surface inside a <code>POPUP_LINE</code> edge. A text wider than <code>TOOLTIP_MAX_WIDTH</code> (at most the display less the padding), or of several lines, shows whole: its lines break at its line breaks and wrap at that width between words (a word wider than the width breaks between characters), one <code>LABEL</code> recording the whole text. In a drag and drop source or target (the chip a carried row, tile or colour shows) it is opaque as well, where ImGui alone draws a drag&#x27;s tooltip at 60 % of its fill&#x27;s opacity. Nothing for an empty text or without a current kit context.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="popups.html#symbol-kit-context-target">context_target</a> target) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;item&quot;, &quot;window&quot;, &quot;none&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="popups.html#symbol-kit-dialog-choice">dialog_choice</a> choice) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;none&quot;, &quot;confirm&quot;, &quot;alternative&quot;, &quot;cancel&quot;, &quot;extra&quot;; &quot;&quot; outside the enumeration.</p>

#### `kit::tooltip` {#function-kit-tooltip}

<div class="function-declaration" id="function-kit-tooltip-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> tooltip(std::string_view text);</code></pre></div>

<p>Shows <code>text</code> in a tooltip while the pointer rests on the widget submitted last (ImGui&#x27;s last item), also when it is disabled: a <code>CAPTION</code> label on the <code>POPUP</code> surface inside a <code>POPUP_LINE</code> edge (<code>show_tooltip</code>). Nothing for an empty text, without a current kit context, or while the widget is not hovered. Nothing either for the very text the widget shows, unless that is cut: a tooltip adds something. Returns whether the tooltip was shown this frame.</p>

#### `kit::tooltip_due` {#function-kit-tooltip-due}

<div class="function-declaration" id="function-kit-tooltip-due-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> tooltip_due();</code></pre></div>

<p>True when the widget submitted last shows its tooltip now by the kit&#x27;s tooltip rule: the pointer has rested on it past ImGui&#x27;s delay, or a navigation key moved the keyboard&#x27;s focus to it and the focus rested <code>KEYBOARD_TOOLTIP_DELAY</code>; never while the widget is held down (ImGui&#x27;s active item) or a mouse button is down, never while the pointer has not moved since a popup closed or a press, nor on an item a closing popup gave the focus back to. A widget that decides itself what its tooltip explains (a part of it under the pointer, a text it works out) asks this, then calls <code>show_tooltip</code>: <code>kit::tooltip</code> asks it too. False without a current kit context.</p>

#### `kit::tooltip_size` {#function-kit-tooltip-size}

<div class="function-declaration" id="function-kit-tooltip-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> tooltip_size(<span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;textSize, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A tooltip&#x27;s size around a text of <code>textSize</code> (pure): the text plus the padding on each side, at the tokens&#x27; scale.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-kit-prompt-facts"></a>
<a id="function-kit-prompt-facts-1"></a>
<a id="symbol-kit-prompt-sign"></a>
<!-- doc-legacy-anchors:end -->
