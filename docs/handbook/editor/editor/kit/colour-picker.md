---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# colour_picker.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/colour_picker.h` |
| API ↗ | [The editor](../../../../api/editor/index.md) |

<p>The kit&#x27;s colour editors (phase 4): the colour picker a colour swatch opens (<code>fields.h</code>), and the gradient stop editor of the Theme editor&#x27;s chrome fills.</p>

## Structs

| File | Description |
|---|---|
| [`kit::colour_picker_parts`](colour-picker/kit-colour-picker-parts.md) | Where a colour picker&#x27;s parts land, from its top: the area, the hue strip, the alpha strip (empty without alpha), a row of the before and now chips (the before chip empty without a before) and the hex field, or for an HDR colour, which no hex spells, its intensity in that place (the chips show the colour at its hue, so the intensity is what tells a brighter one apart), then the channels; <code>GAP_ROW</code> apart, as wide as four channels (<code>COLOUR_CHANNEL_WIDTH</code>, <code>GAP_VECTOR</code> apart: 267 px at 100 %). <code>size</code> is the whole picker&#x27;s. |
| [`kit::colour_picker_props`](colour-picker/kit-colour-picker-props.md) | What a colour picker edits and shows. |
| [`kit::gradient_stops_parts`](colour-picker/kit-gradient-stops-parts.md) | Where a gradient stop editor&#x27;s parts land in <code>bounds</code>, from its top: the bar (<code>CONTROL_TINY</code> tall, across), the handles&#x27; row under it (a line&#x27;s width of gap, <code>GRADIENT_HANDLE_HEIGHT</code>), then, <code>GAP_ROW</code> below, the selected stop&#x27;s row: its colour swatch (the rest), its position field (<code>COLOUR_CHANNEL_WIDTH</code>) and its remove button (<code>HEADER_ACTION</code> square), <code>GAP_ROW</code> apart. <code>size</code> is the editor&#x27;s height by the bounds&#x27; width. |
| [`kit::gradient_stops_props`](colour-picker/kit-gradient-stops-props.md) | <code>A</code> gradient stop editor&#x27;s limits and look. |
| [`kit::hsv_colour`](colour-picker/kit-hsv-colour.md) | <code>A</code> colour as hue, saturation and value, each 0 to 1 (a hue of 1 is red again). |

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::CHECKER_DARK"></a><code>kit::CHECKER_DARK</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x99, <span class="mi">0</span>x99, <span class="mi">0</span>x99, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::CHECKER_LIGHT"></a><code>kit::CHECKER_LIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>xcc, <span class="mi">0</span>xcc, <span class="mi">0</span>xcc, <span class="mi">0</span>xff}</code> | The fixed greys of the checkerboard drawn under a translucent colour (the alpha strip, a chip, a gradient&#x27;s bar): conventions, the same in every theme, as the axis colours are (3.16.2, 3.16.12). |
| <a id="variable-kit::CHECKER_SIZE"></a><code>kit::CHECKER_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | The side of a checkerboard square, in pixels at 100 %. |
| <a id="variable-kit::GRADIENT_HANDLE_HEIGHT"></a><code>kit::GRADIENT_HANDLE_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">10.0</span>f</code> | The height of a stop&#x27;s handle under the gradient&#x27;s bar, and its width, in pixels at 100 %. |
| <a id="variable-kit::GRADIENT_HANDLE_WIDTH"></a><code>kit::GRADIENT_HANDLE_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">10.0</span>f</code> |  |
| <a id="variable-kit::GRADIENT_NUDGE"></a><code>kit::GRADIENT_NUDGE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.01</span>f</code> | How far one Left or Right moves a handle that has the keyboard, as a share of the bar (Shift: ten times). |
| <a id="variable-kit::PICKER_AREA_HEIGHT"></a><code>kit::PICKER_AREA_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">150.0</span>f</code> | The saturation and value area&#x27;s height in pixels at 100 % (it is as wide as the picker). |
| <a id="variable-kit::PICKER_CHIP_WIDTH"></a><code>kit::PICKER_CHIP_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">28.0</span>f</code> | The width of each of the before and now chips in pixels at 100 % (<code>CONTROL_TINY</code> tall). |
| <a id="variable-kit::PICKER_HANDLE"></a><code>kit::PICKER_HANDLE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">12.0</span>f</code> | The diameter of the area&#x27;s handle and the width of a strip&#x27;s in pixels at 100 %. |
| <a id="variable-kit::PICKER_STRIP_HEIGHT"></a><code>kit::PICKER_STRIP_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">12.0</span>f</code> | The hue and alpha strips&#x27; height in pixels at 100 %. |

## Functions

### Public

#### `kit::arrange_colour_picker` {#function-kit-arrange-colour-picker}

<div class="function-declaration" id="function-kit-arrange-colour-picker-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="colour-picker/kit-colour-picker-parts.html">colour_picker_parts</a> arrange_colour_picker( <span class="k">const</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;origin, <span class="k">bool</span> alpha, <span class="k">bool</span> before, <span class="k">bool</span> hex, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>Places a colour picker&#x27;s parts from <code>origin</code> (<code><a href="colour-picker/kit-colour-picker-parts.html">colour_picker_parts</a></code>): with the alpha strip and the before chip each only when asked for, and the hex field when asked for, the intensity otherwise. Pure.</p>

#### `kit::arrange_gradient_stops` {#function-kit-arrange-gradient-stops}

<div class="function-declaration" id="function-kit-arrange-gradient-stops-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="colour-picker/kit-gradient-stops-parts.html">gradient_stops_parts</a> arrange_gradient_stops( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bounds, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>Places a gradient stop editor&#x27;s parts in <code>bounds</code> (<code><a href="colour-picker/kit-gradient-stops-parts.html">gradient_stops_parts</a></code>). Pure.</p>

#### `kit::colour_picker` {#function-kit-colour-picker}

<div class="function-declaration" id="function-kit-colour-picker-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> colour_picker( std::string_view key, <a href="../theme/theme-colour.html">theme_colour</a> &amp;value, <span class="k">const</span> <a href="colour-picker/kit-colour-picker-props.html">colour_picker_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p><code>A</code> colour picker (<code>widget_kind::COLOUR_PICKER</code>, its frame passive) over an 8-bit colour at the layout cursor (or in <code>bounds</code>, of which it takes its size from the top left): the area and the strips (<code>COLOUR_SLIDER</code> widgets keyed &quot;area&quot;, &quot;hue&quot; and &quot;alpha&quot; under the picker&#x27;s key, not focusable: the fields take the keyboard), the chips (&quot;before&quot;, a button, and &quot;now&quot;, passive), the hex field (&quot;hex&quot;, <code>MONO</code>: &quot;#rrggbb&quot;, &quot;#rrggbbaa&quot; while translucent; a commit that parses writes it, without alpha its alpha kept; text that is no colour is cancelled) and the channels (&quot;channels&quot;, a vector field with channel tags, whole numbers 0 to 255, written live while dragged). The parts&#x27; results joined; any change writes <code>value</code> at once.</p>

<div class="function-declaration" id="function-kit-colour-picker-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> colour_picker( std::string_view key, std::span&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels, <span class="k">const</span> <a href="colour-picker/kit-colour-picker-props.html">colour_picker_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p><code>A</code> colour picker over 3 (RGB) or 4 (RGBA) float channels, as the 8-bit one (its hex the colour as 8-bit sRGB, none for an HDR colour; its channels <code>COLOUR_CHANNEL_SPEED</code> per pixel, unclamped with <code>props.hdr</code>, else 0 to 1). Three channels have no alpha. Asserts on another channel count; in a build without asserts it draws nothing.</p>

#### `kit::gradient_colour` {#function-kit-gradient-colour}

<div class="function-declaration" id="function-kit-gradient-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../theme/theme-colour.html">theme_colour</a> gradient_colour( std::span&lt;<span class="k">const</span> <a href="../theme/theme-gradient-stop.html">theme_gradient_stop</a>&gt; stops, <a href="../../../engine/core/types.html#symbol-f32">f32</a> position ) <span class="k">noexcept</span>;</code></pre></div>

<p>The colour of a gradient at <code>position</code> (0 to 1): its stops&#x27; colours mixed in sRGB between the two around it, as the theme&#x27;s fills draw it (the end colours hold before the first and after the last stop); a transparent black without stops. <code>stops</code> must be ascending, as a valid theme&#x27;s are. Pure.</p>

#### `kit::gradient_handle` {#function-kit-gradient-handle}

<div class="function-declaration" id="function-kit-gradient-handle-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> gradient_handle( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bar, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;handles, <a href="../../../engine/core/types.html#symbol-f32">f32</a> position, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle of the handle of a stop at <code>position</code> (0 to 1) in a handles&#x27; row under <code>bar</code>: centred on the stop&#x27;s place along the bar, as wide as <code>GRADIENT_HANDLE_WIDTH</code>. Pure.</p>

#### `kit::gradient_stops` {#function-kit-gradient-stops}

<div class="function-declaration" id="function-kit-gradient-stops-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> gradient_stops( std::string_view key, std::vector&lt;<a href="../theme/theme-gradient-stop.html">theme_gradient_stop</a>&gt; &amp;stops, <span class="k">const</span> <a href="colour-picker/kit-gradient-stops-props.html">gradient_stops_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p><code>A</code> gradient stop editor (<code>widget_kind::GRADIENT</code>, its frame passive) over <code>stops</code> (ascending positions, as a valid theme&#x27;s): the bar (a <code>COLOUR_SLIDER</code> keyed &quot;bar&quot;), a handle per stop (<code>GRADIENT_STOP</code> widgets keyed by the stop&#x27;s index under the editor&#x27;s key, focusable), the selected stop&#x27;s swatch (&quot;colour&quot;, which opens the picker), its position (&quot;position&quot;, a number field 0 to 1, two decimals, held between its neighbours) and its remove button (&quot;remove&quot;, disabled at <code>props.minStops</code>). The selected stop is kept per editor in the window&#x27;s state. <code>A</code> handle pressed (or activated from the keyboard) selects its stop and moves nothing; dragged by the mouse past ImGui&#x27;s drag threshold, its stop moves between its neighbours by as far as the pointer went (one edit, as a number field&#x27;s drag: Escape puts it back). Stops at one place share one handle: a drag right moves the last of them, a drag left the first. The selected handle is drawn over its neighbours. While a handle has the keyboard, Left and Right nudge it <code>GRADIENT_NUDGE</code> (Shift ten times), Delete removes its stop, and Insert adds a stop halfway to its next neighbour (the last stop: its previous one) in the gradient&#x27;s colour there, selected, the keyboard moving to its handle in the next frame (below <code>props.maxStops</code>). <code>A</code> press on the bar off the handles adds a stop there in the gradient&#x27;s colour at that place and selects it (below <code>props.maxStops</code>). An add, a remove and a nudge are each one edit, started and committed in the frame they happen; the parts&#x27; results are joined. <code>props.marks</code> <code>INVALID</code> (a problem of the stops: a theme rule) draws the bar&#x27;s edge in the error colour.</p>

#### `kit::hdr_intensity` {#function-kit-hdr-intensity}

<div class="function-declaration" id="function-kit-hdr-intensity-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> hdr_intensity(std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels) <span class="k">noexcept</span>;</code></pre></div>

<p>The intensity an HDR colour&#x27;s channels show (red, green and blue, <code>channels</code> holding 3 or 4): the largest finite one past 1, else 1. Pure.</p>

#### `kit::intensity_text` {#function-kit-intensity-text}

<div class="function-declaration" id="function-kit-intensity-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view intensity_text( <a href="../../../engine/core/types.html#symbol-f32">f32</a> now, std::optional&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; before, std::span&lt;<span class="k">char</span>&gt; buffer ) <span class="k">noexcept</span>;</code></pre></div>

<p>The text an HDR picker shows of its colour&#x27;s intensity (its largest channel past 1, 1 otherwise): &quot;Intensity 2.4&quot;, or, while it reads differently from the intensity before the edit, both with an arrow (<code>U</code>+2192) between them (&quot;Intensity 1&quot;, the arrow, &quot;2.4&quot;), each to at most two decimals with the trailing zeros left out, written into <code>buffer</code> in whole parts: the parts from the first that does not fit on are left out (the arrow goes with the number after it). Pure.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="colour-picker/kit-colour-picker-props.html">colour_picker_props</a> &amp;props, <span class="k">bool</span> floats, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p><code>A</code> colour picker&#x27;s size for its props over an 8-bit colour (hex) or float channels (hex unless HDR). Pure.</p>

<div class="function-declaration" id="function-kit-measure-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="colour-picker/kit-gradient-stops-props.html">gradient_stops_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>The size of a gradient stop editor of <code>width</code> (0 when it fills). Pure.</p>

#### `kit::paint_checkerboard` {#function-kit-paint-checkerboard}

<div class="function-declaration" id="function-kit-paint-checkerboard-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> paint_checkerboard( <span class="k">const</span> <a href="paint/kit-painter.html">painter</a> &amp;paint, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <a href="../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f, <a href="paint.html#symbol-kit-corner-flags">corner_flags</a> corners = corner_flags::ALL );</code></pre></div>

<p>Paints the checkerboard under a translucent colour in <code>area</code> (snapped, clipped to it), for widgets a module draws itself that show a colour&#x27;s alpha as the kit&#x27;s do. <code>A</code> colour filled rounded (<code>radius</code> on <code>corners</code>) has its checkerboard rounded the same, so no grey shows past its corners.</p>

#### `kit::to_hsv` {#function-kit-to-hsv}

<div class="function-declaration" id="function-kit-to-hsv-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="colour-picker/kit-hsv-colour.html">hsv_colour</a> to_hsv(<a href="../../../engine/core/types.html#symbol-f32">f32</a> r, <a href="../../../engine/core/types.html#symbol-f32">f32</a> g, <a href="../../../engine/core/types.html#symbol-f32">f32</a> b) <span class="k">noexcept</span>;</code></pre></div>

<p>The hue, saturation and value of red, green and blue (each held to 0 to 1; one that is no number counts as 0). <code>A</code> grey has hue and saturation 0, black saturation 0. Pure.</p>

#### `kit::to_rgb` {#function-kit-to-rgb}

<div class="function-declaration" id="function-kit-to-rgb-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a> to_rgb(<span class="k">const</span> <a href="colour-picker/kit-hsv-colour.html">hsv_colour</a> &amp;hsv) <span class="k">noexcept</span>;</code></pre></div>

<p>The red, green and blue (0 to 1) of a hue, saturation and value (each held to 0 to 1; a hue of 1 is red). Pure.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
