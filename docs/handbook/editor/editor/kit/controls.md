---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# controls.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/controls.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md), [The workspace UI](../guides/workspace-ui.md) |

<p>The kit&#x27;s controls: buttons, icon buttons, toggles, the segmented control, the checkbox, the pin toggle, badges, dots, labels, separators and the dropdown, at the mockup&#x27;s sizes and in its tokens.</p>

## Structs

| File | Description |
|---|---|
| [`kit::badge_props`](controls/kit-badge-props.md) | A badge (a tab&#x27;s count): <code>BADGE</code> text with <code>PAD_FIELD</code> on each side, 15 tall, radius <code>RADIUS_BADGE</code>, in the tone&#x27;s soft fill and text colour (<code>NONE</code>: control and muted). |
| [`kit::button_props`](controls/kit-button-props.md) | A button: an optional leading icon, the label (<code>CONTROL</code>), a muted detail (&quot;Local&quot;, &quot;Default&quot;; <code>MONO</code> when it is a number, as Snap&#x27;s &quot;0.5&quot;), a shortcut hint (&quot;F&quot;) and a trailing chevron, in that order with <code>GAP_ROW</code> between them. The hint is faint at rest; hovered or held, and on a tone, it takes the detail&#x27;s colour, which those fills keep readable. A tone recolours a <code>FRAMED</code> or <code>GHOST</code> button (<code>PERSIST</code>: the inspector&#x27;s entity pin while it keeps the entity). A button without a label (an icon-only one, such as the toolbar&#x27;s Snap) records <code>name</code> as its accessible name: never drawn, it is the widget&#x27;s text in the frame record, as an icon button&#x27;s label is. |
| [`kit::checkbox_props`](controls/kit-checkbox-props.md) | A checkbox (.chk): a 14 px box (radius <code>RADIUS_CHECKBOX</code>, controlLine edge, sunken fill), ticked when checked: the accent fill (<code>ACCENT_FILL</code>) as fill and edge with a <code>check.tick</code> in its ink, <code>ACCENT_FILL_TEXT</code> (the tick, so High contrast does not rest on the fill alone). An optional label follows at <code>GAP_CHECK</code> (<code>BODY</code>, text) and the whole row (22 tall) takes the click. It takes a field&#x27;s marks (a bool row of the inspector): <code>PERSISTED</code> a persist edge and a persistSoft ring outside, <code>INVALID</code> an error edge, <code>READ_ONLY</code> no fill and a muted tick (it never presses), <code>MIXED</code> a faint dash in a clear box instead of the tick (pressing it reports the press: the caller sets every value). <code>partly</code> is for a box that stands for a group of which some is chosen: filled as a ticked one, with a dash in the tick&#x27;s ink. |
| [`kit::choice_card_props`](controls/kit-choice-card-props.md) | A choice shown as a card: its name in <code>CONTROL</code>, centred over a sunken picture area, on a control fill with <code>RADIUS_GROUP</code> corners. The one chosen has an accent edge two lines wide and a strong name; any other a controlLine edge. |
| [`kit::dot_props`](controls/kit-dot-props.md) | A dot: the 6 px change dot (<code>DOT</code>, play) or the 7 px connected dot (<code>STATUS_DOT</code>, online). |
| [`kit::dropdown_props`](controls/kit-dropdown-props.md) | A dropdown: the label (<code>BUTTON</code>: <code>CONTROL</code> text; <code>FIELD</code>: unused), the current value (<code>BUTTON</code>: the muted detail; <code>FIELD</code>: <code>BODY</code> in strong) and a <code>chevron.down</code>. While <code>open</code> it has a look of its own: the hovered fill (<code>BUTTON</code>: <code>CONTROL_HOVERED</code>; <code>FIELD</code>: <code>GHOST_HOVERED</code>, the hover a borderless control takes, where the closed field keeps sunken) inside an edge in <code>FOCUS_RING</code>, the accent, its chevron turned to point up, so it differs from a closed one at rest, under the pointer and with the keyboard&#x27;s focus ring. Pressed, open or not, it takes the held fill (<code>BUTTON</code>: <code>CONTROL_HELD</code>; <code>FIELD</code>: <code>SUNKEN_HELD</code>, as a clear checkbox&#x27;s box). The menu it opens is the caller&#x27;s. |
| [`kit::icon_button_props`](controls/kit-icon-button-props.md) | A borderless icon button (.ib): transparent at rest, the icon centred. <code>label</code> is its accessible name (&quot;Undo (Ctrl+Z)&quot;): never drawn, it is recorded as the widget&#x27;s text in the frame record, where tests find it (no protocol command reads the frame record yet). |
| [`kit::label_props`](controls/kit-label-props.md) | A text in a type role and a colour token (<code>widget_kind::LABEL</code>, passive): the kit&#x27;s replacement for ImGui&#x27;s text widgets. In a rectangle narrower than the text it ends in an ellipsis; the whole text is recorded and logged. |
| [`kit::nav_row_props`](controls/kit-nav-row-props.md) | One page in the list at a settings window&#x27;s left: <code>CONTROL_HEIGHT</code> tall, <code>PAD_CONTROL</code> inside, <code>RADIUS_FIELD</code>, the label in <code>BODY</code>. The page shown is <code>selected</code>: accentSoft with its label in accentText. Any other is clear at rest and takes a ghost button&#x27;s fills under the pointer. |
| [`kit::pin_toggle_props`](controls/kit-pin-toggle-props.md) | The pin toggle (.pin): 20 x 20, radius <code>RADIUS_FIELD</code>, a 13 px <code>persist.pin.outline</code> in faint when off, a filled <code>persist.pin</code> in persist on persistSoft when on. <code>icon</code> replaces both (the Persist table&#x27;s <code>action.remove</code>). Two more looks show what wider or narrower pins keep (the inspector&#x27;s): <code>partial</code> (pins inside keep part of the target) is the outline pin in persist with no fill, pressed and stepped as when off; <code>covered</code> (a wider pin keeps the target) is the outline pin in persist on persistSoft, never stepped and never pressed, as only the wider pin&#x27;s toggle changes it. covered wins over on, and on over partial. <code>highlighted</code> is a pin drawn over a highlight band (a revealed row&#x27;s persistSoft): its faint outline, a hint that does not read on the band (2.4:1 in Synthwave), takes muted, as under the pointer. |
| [`kit::progress_parts`](controls/kit-progress-parts.md) | Where a progress bar&#x27;s parts land: the track (the bounds less the label and its gap), the part done (from the track&#x27;s left by the fraction, in whole pixels; indeterminate, the segment where the clock puts it, a triangle wave of period twice <code>PROGRESS_SWEEP_SECONDS</code>) and the label (its measured width at the end; empty without one). |
| [`kit::progress_props`](controls/kit-progress-props.md) | A progress bar (the Export dialog&#x27;s): a sunken track with a controlLine edge, <code>ROW</code> tall and radius <code>RADIUS_FIELD</code>, filled in the accent from its left by the fraction done, and an optional label after it, <code>GAP_ROW</code> apart (<code>BODY</code> muted: &quot;42 %&quot;, &quot;3 of 8 files&quot;). Without a fraction the progress is indeterminate: an accent segment <code>PROGRESS_SEGMENT_SHARE</code> of the track long sweeps it to and fro. Passive: it takes no pointer and no keyboard. Disabled, the track is the control fill inside <code>DISABLED_LINE</code>, and the part done and the label <code>DISABLED_TEXT</code>. |
| [`kit::segment_item`](controls/kit-segment-item.md) | One choice of a segmented control: an icon, a label, or both (the label is drawn when there is no icon, and is the accessible name otherwise). |
| [`kit::segmented_props`](controls/kit-segmented-props.md) | A row of exclusive choices on a sunken track (radius <code>RADIUS_GROUP</code>, padding <code>PAD_SEGMENT</code>, gap <code>GAP_SEGMENT</code>, 30 tall): each item a toggle, the selected one on. Icon items are <code><a href="controls.html#symbol-kit-icon-button-size">icon_button_size</a></code> wide; labelled items fit their label. |
| [`kit::separator_props`](controls/kit-separator-props.md) | A separator: which way it runs. |
| [`kit::sparkline_props`](controls/kit-sparkline-props.md) | A sparkline (replacing ImGui&#x27;s PlotLines): a line through <code>values</code> (oldest first, left to right) in <code>colour</code> on a sunken box with a controlLine edge and radius <code>RADIUS_FIELD</code>, the values between <code>minimum</code> (the bottom) and <code>maximum</code> (the top) inside <code>PAD_FIELD</code>; a value past the range is held to its edge. <code>label</code> (<code>CAPTION</code> muted) names the line at the box&#x27;s top left. While the pointer rests on it, the sample under the pointer is marked with a dot and its value shows in a tooltip (&quot;16.67 ms&quot;). Disabled, the line and the label take <code>DISABLED_TEXT</code> and the edge <code>DISABLED_LINE</code>. |
| [`kit::toggle_props`](controls/kit-toggle-props.md) | An icon button with an on state (.ib-on): on, it takes the tone&#x27;s soft fill and its text colour (<code>ACCENT</code>: accentSoft and accentText; <code>PLAY</code>: playSoft and playText, the toolbar&#x27;s Play toggle while paused; <code>PERSIST</code>: persistSoft and persist). A label is drawn after the icon only when <code>showLabel</code> is set; otherwise it is the accessible name. |

## Enumerations

### `kit::button_look` {#symbol-kit-button-look}

```cpp
enum class button_look : u8 {
    FRAMED = 0,
    GHOST,
    DASHED,
    PRIMARY
};
```

How a button is drawn: <code>FRAMED</code> is the value button (.tb: control fill, controlLine edge), <code>GHOST</code> the menu bar&#x27;s borderless one, <code>DASHED</code> Add component&#x27;s unfilled dashed controlLine outline (a ghost inside it: clear at rest, the ghost&#x27;s steps under the pointer and pressed), <code>PRIMARY</code> the accent-filled call to action: <code>ACCENT_FILL</code>, accent with the lightness its ink reads on, and its content in that ink, <code>ACCENT_FILL_TEXT</code> (the theme&#x27;s accentText; white or black only where no fill of the accent&#x27;s hue lets it read).

### `kit::control_height` {#symbol-kit-control-height}

```cpp
enum class control_height : u8 {
    REGULAR = 0,
    SMALL,
    TINY,
    LARGE
};
```

The height of a value button or a dropdown: <code>REGULAR</code> 26 (the toolbar&#x27;s), <code>SMALL</code> 24 (the view-options strip, the prefab buttons), <code>TINY</code> 22 (menu items, tool rows), <code>LARGE</code> 28 (Add component).

### `kit::dropdown_look` {#symbol-kit-dropdown-look}

```cpp
enum class dropdown_look : u8 {
    BUTTON = 0,
    FIELD
};
```

How a dropdown is drawn: <code>BUTTON</code> is a <code>FRAMED</code> button with a chevron (&quot;Layout Default&quot;, &quot;All levels&quot;); <code>FIELD</code> is a value field with a chevron at its end (an enum property).

### `kit::icon_button_size` {#symbol-kit-icon-button-size}

```cpp
enum class icon_button_size : u8 {
    REGULAR = 0,
    PLAY,
    HEADER,
    SMALL
};
```

The size of an icon button or toggle: <code>REGULAR</code> 28 x 26 (tools, history), <code>PLAY</code> 34 x 26 (the play group), <code>HEADER</code> 22 x 22 (a header&#x27;s action), <code>SMALL</code> 24 x 24 (the Scene view&#x27;s options strip).

### `kit::separator_direction` {#symbol-kit-separator-direction}

```cpp
enum class separator_direction : u8 {
    VERTICAL = 0,           // .sep: 1 x 20 in controlLine, between toolbar items
    HORIZONTAL              // a structural 1 px line in line2 across the width left on the line
};
```

Which way a separator runs.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::CHOICE_CARD_PICTURE"></a><code>kit::CHOICE_CARD_PICTURE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a></code> | <code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">136.0</span>f,<wbr> <span class="mi">86.0</span>f)</code> |  |
| <a id="variable-kit::CHOICE_CARD_WIDTH"></a><code>kit::CHOICE_CARD_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">138.0</span>f</code> | The picture area of a choice card and the card&#x27;s width, in pixels at 100 %. |
| <a id="variable-kit::MAX_SPARKLINE_POINTS"></a><code>kit::MAX_SPARKLINE_POINTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span></code> | The most points a sparkline draws: past it (or past one point per pixel column), each column draws the largest value of the samples it covers, so a spike is never lost. |
| <a id="variable-kit::PROGRESS_SEGMENT_SHARE"></a><code>kit::PROGRESS_SEGMENT_SHARE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.3</span>f</code> | The share of an indeterminate progress bar&#x27;s track its moving segment covers. |
| <a id="variable-kit::PROGRESS_SWEEP_SECONDS"></a><code>kit::PROGRESS_SWEEP_SECONDS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1.2</span>f</code> | How long an indeterminate progress bar&#x27;s segment takes to sweep its track one way, in seconds of ImGui&#x27;s clock (it comes back over the next sweep). |
| <a id="variable-kit::SPARKLINE_HEIGHT"></a><code>kit::SPARKLINE_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">80.0</span>f</code> | A sparkline&#x27;s height when its props give none, in pixels at 100 % (the Profiler&#x27;s frame-time history). |

## Functions

### Public

#### `kit::arrange` {#function-kit-arrange}

<div class="function-declaration" id="function-kit-arrange-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-row-arrangement.html">row_arrangement</a> arrange( <span class="k">const</span> <a href="controls/kit-segmented-props.html">segmented_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bounds, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The track&#x27;s rectangle of each item of a segmented control placed at <code>bounds</code> (pure; the free function&#x27;s layout). Items past <code>MAX_ROW_SLOTS</code> are left out.</p>

#### `kit::arrange_progress` {#function-kit-arrange-progress}

<div class="function-declaration" id="function-kit-arrange-progress-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="controls/kit-progress-parts.html">progress_parts</a> arrange_progress( <span class="k">const</span> <a href="controls/kit-progress-props.html">progress_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bounds, <a href="../../../engine/core/types.html#symbol-f64">f64</a> seconds, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>Places a progress bar&#x27;s parts in <code>bounds</code> at <code>seconds</code> of ImGui&#x27;s clock (<code><a href="controls/kit-progress-parts.html">progress_parts</a></code>). Pure.</p>

#### `kit::badge` {#function-kit-badge}

<div class="function-declaration" id="function-kit-badge-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> badge(<span class="k">const</span> <a href="controls/kit-badge-props.html">badge_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt);</code></pre></div>

<p>A badge (<code>widget_kind::BADGE</code>, passive).</p>

#### `kit::button` {#function-kit-button}

<div class="function-declaration" id="function-kit-button-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> <a href="../ui/prompt/ui-prompt-button.html">button</a>( std::string_view key, <span class="k">const</span> <a href="controls/kit-button-props.html">button_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A button (<code>widget_kind::BUTTON</code>); <code>true</code> in the frame it is pressed (by the mouse, or by keyboard or gamepad activation while it has the navigation focus).</p>

#### `kit::checkbox` {#function-kit-checkbox}

<div class="function-declaration" id="function-kit-checkbox-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> checkbox( std::string_view key, <span class="k">const</span> <a href="controls/kit-checkbox-props.html">checkbox_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A checkbox (<code>widget_kind::CHECKBOX</code>); <code>true</code> in the frame it is pressed (the caller turns <code>checked</code> over).</p>

#### `kit::choice_card` {#function-kit-choice-card}

<div class="function-declaration" id="function-kit-choice-card-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> choice_card( std::string_view key, <span class="k">const</span> <a href="controls/kit-choice-card-props.html">choice_card_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A choice card (<code>widget_kind::CHOICE_CARD</code>); <code>true</code> in the frame it is pressed (the caller takes the choice). Paint the picture after it, in <code>choice_card_picture()</code>.</p>

#### `kit::choice_card_picture` {#function-kit-choice-card-picture}

<div class="function-declaration" id="function-kit-choice-card-picture-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> choice_card_picture(<span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;card, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>Where a card at <code>card</code> shows its picture. Pure.</p>

#### `kit::dot` {#function-kit-dot}

<div class="function-declaration" id="function-kit-dot-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> dot(<span class="k">const</span> <a href="controls/kit-dot-props.html">dot_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt);</code></pre></div>

<p>A dot (<code>widget_kind::DOT</code>, passive), centred in its rectangle.</p>

#### `kit::draw` {#function-kit-draw}

<div class="function-declaration" id="function-kit-draw-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-button-props.html">button_props</a> &amp;props);</code></pre></div>

<p>Paints a button in its scope, records its name as its accessible name when it has no label, and returns whether it was pressed.</p>

<div class="function-declaration" id="function-kit-draw-2"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-icon-button-props.html">icon_button_props</a> &amp;props);</code></pre></div>

<p>Paints an icon button in its scope, records its label as its accessible name, and returns whether it was pressed.</p>

<div class="function-declaration" id="function-kit-draw-3"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-toggle-props.html">toggle_props</a> &amp;props);</code></pre></div>

<p>Paints a toggle in its scope (its label as the accessible name unless it is drawn) and returns whether it was pressed.</p>

<div class="function-declaration" id="function-kit-draw-4"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-checkbox-props.html">checkbox_props</a> &amp;props);</code></pre></div>

<p>Paints a checkbox in its scope, records its label (or, without one, its name), and returns whether it was pressed (never while <code>READ_ONLY</code>).</p>

<div class="function-declaration" id="function-kit-draw-5"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-pin-toggle-props.html">pin_toggle_props</a> &amp;props);</code></pre></div>

<p>Paints a pin toggle in its scope, records its label as its accessible name, and returns whether it was pressed (never while covered).</p>

<div class="function-declaration" id="function-kit-draw-6"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-badge-props.html">badge_props</a> &amp;props);</code></pre></div>

<p>Paints a badge in its scope.</p>

<div class="function-declaration" id="function-kit-draw-7"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-dot-props.html">dot_props</a> &amp;props);</code></pre></div>

<p>Paints a dot centred in its scope.</p>

<div class="function-declaration" id="function-kit-draw-8"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-label-props.html">label_props</a> &amp;props);</code></pre></div>

<p>Paints a label in its scope (in <code>DISABLED_TEXT</code> inside a <code><a href="widget/kit-disabled-scope.html">disabled_scope</a></code>), with an ellipsis when it does not fit.</p>

<div class="function-declaration" id="function-kit-draw-9"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-separator-props.html">separator_props</a> &amp;props);</code></pre></div>

<p>Paints a separator across its scope.</p>

<div class="function-declaration" id="function-kit-draw-10"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-dropdown-props.html">dropdown_props</a> &amp;props);</code></pre></div>

<p>Paints a dropdown in its scope (in the open look while <code>open</code>) and returns whether it was pressed.</p>

<div class="function-declaration" id="function-kit-draw-11"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-nav-row-props.html">nav_row_props</a> &amp;props);</code></pre></div>

<p>Paints a navigation row in its scope and returns whether it was pressed.</p>

<div class="function-declaration" id="function-kit-draw-12"><pre><code><span class="na">CONJURE_API</span> <span class="k">bool</span> draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;scope, <span class="k">const</span> <a href="controls/kit-choice-card-props.html">choice_card_props</a> &amp;props);</code></pre></div>

<p>Paints a choice card in its scope, its picture area empty, and returns whether it was pressed.</p>

#### `kit::dropdown` {#function-kit-dropdown}

<div class="function-declaration" id="function-kit-dropdown-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> dropdown( std::string_view key, <span class="k">const</span> <a href="controls/kit-dropdown-props.html">dropdown_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A dropdown (<code>widget_kind::DROPDOWN</code>); <code>true</code> in the frame it is pressed (the caller opens or closes its menu).</p>

#### `kit::dropdown_text` {#function-kit-dropdown-text}

<div class="function-declaration" id="function-kit-dropdown-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> dropdown_text(<span class="k">const</span> <a href="controls/kit-dropdown-props.html">dropdown_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area);</code></pre></div>

<p>Visible text of a <code>FIELD</code> dropdown, excluding its icon, empty space, and chevron.</p>

#### `kit::height_of` {#function-kit-height-of}

<div class="function-declaration" id="function-kit-height-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> height_of(<a href="controls.html#symbol-kit-control-height">control_height</a> height, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A control height in pixels at the tokens&#x27; scale.</p>

#### `kit::icon_button` {#function-kit-icon-button}

<div class="function-declaration" id="function-kit-icon-button-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> icon_button( std::string_view key, <span class="k">const</span> <a href="controls/kit-icon-button-props.html">icon_button_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>An icon button (<code>widget_kind::ICON_BUTTON</code>); <code>true</code> in the frame it is pressed.</p>

#### `kit::label` {#function-kit-label}

<div class="function-declaration" id="function-kit-label-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> label(<span class="k">const</span> <a href="controls/kit-label-props.html">label_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt);</code></pre></div>

<p>A label (<code>widget_kind::LABEL</code>, passive). Inside a <code><a href="widget/kit-disabled-scope.html">disabled_scope</a></code> it is drawn in <code>DISABLED_TEXT</code>.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-button-props.html">button_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The button&#x27;s natural size: padding, its parts and their gaps, and its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-icon-button-props.html">icon_button_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The icon button&#x27;s size: its <code><a href="controls.html#symbol-kit-icon-button-size">icon_button_size</a></code> (the text metrics are not read). Pure.</p>

<div class="function-declaration" id="function-kit-measure-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-toggle-props.html">toggle_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A toggle&#x27;s size: its <code><a href="controls.html#symbol-kit-icon-button-size">icon_button_size</a></code> or, with <code>showLabel</code> and a label, the label (<code>CONTROL</code>) with <code>PAD_CONTROL</code> on each side, plus the icon and <code>GAP_ROW</code> when it has one, by that size&#x27;s height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-segmented-props.html">segmented_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The segmented control&#x27;s size: the track&#x27;s padding on each side, its items&#x27; widths and <code>GAP_SEGMENT</code> between them, by an item&#x27;s height plus the padding above and below. Items past <code>MAX_ROW_SLOTS</code> are left out. Pure.</p>

<div class="function-declaration" id="function-kit-measure-5"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-checkbox-props.html">checkbox_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The checkbox&#x27;s size: the <code>CHECKBOX</code> square or, with a label, the box, <code>GAP_CHECK</code> and the label, by the taller of <code>ROW</code> and the label. Pure.</p>

<div class="function-declaration" id="function-kit-measure-6"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-pin-toggle-props.html">pin_toggle_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The pin toggle&#x27;s size: the <code>PIN</code> square (the text metrics are not read). Pure.</p>

<div class="function-declaration" id="function-kit-measure-7"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-badge-props.html">badge_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The badge&#x27;s size: its text in <code>BADGE</code> with <code>PAD_FIELD</code> on each side, by <code>BADGE_HEIGHT</code>. Pure.</p>

<div class="function-declaration" id="function-kit-measure-8"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-dot-props.html">dot_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The dot&#x27;s size: the square of its diameter (the text metrics are not read). Pure.</p>

<div class="function-declaration" id="function-kit-measure-9"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-label-props.html">label_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The label&#x27;s size: its text measured in its role. Pure.</p>

<div class="function-declaration" id="function-kit-measure-10"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-separator-props.html">separator_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The separator&#x27;s size: <code>LINE_WIDTH</code> by <code>SEPARATOR_HEIGHT</code> when vertical; 0 by <code>LINE_WIDTH</code> when horizontal, which takes the width it is given. Pure.</p>

<div class="function-declaration" id="function-kit-measure-11"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-dropdown-props.html">dropdown_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The dropdown&#x27;s size: a <code>BUTTON</code> look&#x27;s as the button of its label, value and chevron; a <code>FIELD</code> look&#x27;s <code>PAD_FIELD</code> on each side of the value (<code>BODY</code>), <code>GAP_ROW</code> and the chevron, by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-12"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-nav-row-props.html">nav_row_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A navigation row&#x27;s size: its label and the padding; at the cursor it takes the width left on the line. Pure.</p>

<div class="function-declaration" id="function-kit-measure-13"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-choice-card-props.html">choice_card_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A choice card&#x27;s size: <code>CHOICE_CARD_WIDTH</code> by its name, its picture area (<code>CHOICE_CARD_PICTURE</code>&#x27;s shape in the width inside its padding) and the padding. Pure.</p>

<div class="function-declaration" id="function-kit-measure-14"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-progress-props.html">progress_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A progress bar&#x27;s size: <code>width</code> (0 when it fills) by <code>ROW</code>. Pure.</p>

<div class="function-declaration" id="function-kit-measure-15"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="controls/kit-sparkline-props.html">sparkline_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A sparkline&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

#### `kit::nav_row` {#function-kit-nav-row}

<div class="function-declaration" id="function-kit-nav-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> nav_row( std::string_view key, <span class="k">const</span> <a href="controls/kit-nav-row-props.html">nav_row_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A navigation row (<code>widget_kind::NAV_ROW</code>); <code>true</code> in the frame it is pressed (the caller shows its page).</p>

#### `kit::pin_toggle` {#function-kit-pin-toggle}

<div class="function-declaration" id="function-kit-pin-toggle-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> pin_toggle( std::string_view key, <span class="k">const</span> <a href="controls/kit-pin-toggle-props.html">pin_toggle_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A pin toggle (<code>widget_kind::PIN_TOGGLE</code>); <code>true</code> in the frame it is pressed.</p>

#### `kit::progress` {#function-kit-progress}

<div class="function-declaration" id="function-kit-progress-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> progress(<span class="k">const</span> <a href="controls/kit-progress-props.html">progress_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt);</code></pre></div>

<p>A progress bar (<code>widget_kind::PROGRESS</code>, passive, recorded with its label) in <code>bounds</code>, or at the layout cursor across the width left on the line (or where the layout host puts it).</p>

#### `kit::segmented` {#function-kit-segmented}

<div class="function-declaration" id="function-kit-segmented-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt; segmented( std::string_view key, <span class="k">const</span> <a href="controls/kit-segmented-props.html">segmented_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A segmented control (<code>widget_kind::SEGMENTED</code>; its items are <code>TOGGLE</code> widgets keyed by their index under the control&#x27;s key); the index of the item pressed this frame, if any.</p>

#### `kit::separator` {#function-kit-separator}

<div class="function-declaration" id="function-kit-separator-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> separator(<span class="k">const</span> <a href="controls/kit-separator-props.html">separator_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt);</code></pre></div>

<p>A separator (<code>widget_kind::SEPARATOR</code>, passive). A horizontal one at the cursor spans the width left on the line.</p>

#### `kit::size_of` {#function-kit-size-of}

<div class="function-declaration" id="function-kit-size-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> size_of(<a href="controls.html#symbol-kit-icon-button-size">icon_button_size</a> size, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>An icon button size in pixels at the tokens&#x27; scale.</p>

#### `kit::sparkline` {#function-kit-sparkline}

<div class="function-declaration" id="function-kit-sparkline-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> sparkline( std::string_view key, <span class="k">const</span> <a href="controls/kit-sparkline-props.html">sparkline_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A sparkline (<code>widget_kind::SPARKLINE</code>, passive and hoverable, recorded with its label) in <code>bounds</code>, or at the layout cursor across the width left on the line. <code>key</code> identifies it for its hover and tooltip.</p>

#### `kit::sparkline_points` {#function-kit-sparkline-points}

<div class="function-declaration" id="function-kit-sparkline-points-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a> sparkline_points( <span class="k">const</span> <a href="controls/kit-sparkline-props.html">sparkline_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, std::span&lt;<a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; points ) <span class="k">noexcept</span>;</code></pre></div>

<p>The points of a sparkline in <code>area</code> (its box less <code>PAD_FIELD</code>) written into <code>points</code>: one per value, or, when the values outnumber the area&#x27;s whole pixel columns or the room in <code>points</code>, one per column taking the largest value of the samples it covers; left to right, the first at the area&#x27;s left and the last at its right (a single point in the middle). Returns how many were written. Pure.</p>

#### `kit::sparkline_range` {#function-kit-sparkline-range}

<div class="function-declaration" id="function-kit-sparkline-range-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> sparkline_range(<span class="k">const</span> <a href="controls/kit-sparkline-props.html">sparkline_props</a> &amp;props) <span class="k">noexcept</span>;</code></pre></div>

<p>The range a sparkline draws its values in, (bottom, top): <code>props.minimum</code> and <code>props.maximum</code>, or, where those give none, the smallest and largest finite value; a range without height (one value, a flat line, no finite value) spans one unit centred on it. Pure.</p>

#### `kit::sparkline_sample_at` {#function-kit-sparkline-sample-at}

<div class="function-declaration" id="function-kit-sparkline-sample-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt; sparkline_sample_at( <span class="k">const</span> <a href="controls/kit-sparkline-props.html">sparkline_props</a> &amp;props, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <a href="../../../engine/core/types.html#symbol-f32">f32</a> x ) <span class="k">noexcept</span>;</code></pre></div>

<p>The index of the value a sparkline drawn in <code>area</code> shows nearest <code>&#x27;x&#x27;</code>, as <code>sparkline_points()</code> places its points (for a column, the largest of the column&#x27;s samples); nullopt without values or for an x outside the area. Pure.</p>

#### `kit::toggle` {#function-kit-toggle}

<div class="function-declaration" id="function-kit-toggle-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> toggle( std::string_view key, <span class="k">const</span> <a href="controls/kit-toggle-props.html">toggle_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A toggle (<code>widget_kind::TOGGLE</code>); <code>true</code> in the frame it is pressed (the caller turns its state over).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
