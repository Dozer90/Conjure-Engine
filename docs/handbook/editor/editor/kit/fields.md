---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# fields.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/fields.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit&#x27;s fields: text, search, number, vector and angle fields, the enum and reference fields, the colour swatch, the asset slot and the path field, with the field marks (<code>widget.h</code>).</p>

## Structs

| File | Description |
|---|---|
| [`kit::angle_field_props`](fields/kit-angle-field-props.md) | An angle field: angles in degrees (a rotation&#x27;s Euler angles, a camera&#x27;s field of view), dragged <code>speed</code> degrees per pixel and shown with <code>ANGLE_UNIT</code> after each value where it fits. The caller converts to and from radians or a quaternion: the field keeps no state of its own. |
| [`kit::asset_slot_actions`](fields/kit-asset-slot-actions.md) | Interaction with a searchable slot. The caller supplies the current state, including whether there is a reference (even a broken one) and whether a name can be revealed. The slot reports pick or reveal on press. Clearing returns a whole edit and empties the string, including for an object represented by a numeric id. |
| [`kit::asset_slot_props`](fields/kit-asset-slot-props.md) | An asset slot with a square preview or icon and a name field. An object uses just a dropdown and Clear. The thumbnail shows <code>thumbnail</code> (a colour that stands for the asset) or, without one, a sunken square with <code>icon</code> in it, the kind of the asset, or, faint while the value is empty, the kind the slot takes; disabled, it dims as a disabled colour swatch does. In a slot narrower than that the thumbnail takes the slot&#x27;s width and the field none. The field shows <code>display</code> (the asset&#x27;s name where the value is its guid) at rest, or the value itself when <code>display</code> is empty, as a reference field does: an edit edits the value, never the display. A tile or a row dragged from a view (<code>dragged_tile</code>) drops anywhere on the slot. The caller looks at what is dragged and says whether the slot takes it: with <code>takesDrop</code> the <code>DROP_LINE</code> edge shows while it is over the slot; without, there is no edge and <code>refusal</code>, a short line that says why, shows under the dragged name. |
| [`kit::colour_field_props`](fields/kit-colour-field-props.md) | A colour field: a number field per channel, 0 to 1, joined to its R, G, B or A tag, then the colour&#x27;s swatch, a square that opens the colour picker (owner 2026-12-27). A colour without an alpha has no A. Each number shows rounded to what its field holds (<code>number_field_props::rounded</code>). <code>alpha</code> and <code>hdr</code> are the swatch&#x27;s: <code>hdr</code> lifts the channels&#x27; limits too. |
| [`kit::colour_swatch_props`](fields/kit-colour-swatch-props.md) | A colour swatch: 22 tall, radius <code>RADIUS_FIELD</code>, filled with the value (data, not a token) over a 1 px edge. Disabled, the value is drawn moved <code>DISABLED_SWATCH_MIX</code> towards panel, its alpha kept, inside a <code>DISABLED_LINE</code> edge. <code>MIXED</code>, it is a sunken box with the mixed dash instead of a value. <code>READ_ONLY</code>, the value is a chip <code>READ_ONLY_SWATCH_INSET</code> inside a clear frame. <code>alpha</code> and <code>hdr</code> are the colour picker&#x27;s (<code>colour_picker.h</code>): what the value may hold. A float colour is HDR only where its field says so: by default its channels lie in 0 to 1, and its picker has the hex field and holds the channels there. |
| [`kit::enum_field_props`](fields/kit-enum-field-props.md) | An enum field (an enum property,with a chevron): a dropdown in the <code>FIELD</code> look showing the selected name (<code>BODY</code> strong), which opens a popup list of <code>names</code> under it. A selection past the names shows <code>placeholder</code> in faint (a value no enumerator has). A name <code>enabled</code> marks <code>false</code> is greyed in the list and cannot be chosen there; selected, it still shows as the value, in the field&#x27;s normal look. Its marks are the fields&#x27;: the persisted edge and ring, the error edge, <code>READ_ONLY</code>&#x27;s clear fill and muted name (it then opens nothing) and <code>MIXED</code>&#x27;s dash. |
| [`kit::number_field_props`](fields/kit-number-field-props.md) | A number field: a field in <code>MONO</code> whose value drags (DragBehavior: <code>speed</code> per pixel, clamped to <code>minimum</code> and <code>maximum</code>) and edits as text. A click without a drag, a double click, Ctrl+click or keyboard activation (Enter) starts the text edit. <code>decimals</code> fixes the shown digits (-1: the shortest text that reads back exactly). A field joined after the control on its left (<code>joinedLeft</code>, with <code>corners</code> <code>RIGHT</code>, its rectangle overlapping the control&#x27;s by <code>LINE_WIDTH</code>: the toolbar&#x27;s Snap and its step) leaves the edge they share to that control, so the shared edge keeps the control&#x27;s colour in every state of the field and a disabled field never draws its dimmed edge over a live control&#x27;s; the field&#x27;s other three sides are its own, dimmed while it is disabled. Join a field only after a control that is enabled whenever the field is. A field with a <code>track</code> and two finite limits in order (for whole numbers: with two of them between the limits) is also a slider. Its value stands at the left, and a line with a knob right of it runs from one limit to the other (<code>arrange_number_track</code>): a filled part and a small knob in accent, a larger one in strong while hovered or held. A press on the track puts the knob there and drags it, one on the knob only takes hold of it, and Left and Right step the value while the keyboard is on the field. The value it writes has no more digits than a pixel tells apart, and lies within the limits. The pointer stays in sight, unlike in a scrub. The rest is the plain field&#x27;s: a click on the value types, a drag from it scrubs, and one drag is one edit that Escape undoes. A value beyond a limit is shown as it is, with the knob at that end. The track goes while the field is typed in, on a read-only field, and where it is too narrow for the value and a track, which leaves the plain field. |
| [`kit::path_field_props`](fields/kit-path-field-props.md) | A path field: a text field for a path (<code>MONO</code>, its placeholder a sentence in <code>BODY</code>) and a &quot;...&quot; button after it that asks the kit context&#x27;s picker (<code>kit_context::picker</code>) for one. A path chosen there fills the field as a whole edit in one frame (started, changed and committed); a cancel leaves it. Without a picker, or when the marks hold <code>READ_ONLY</code>, the button is disabled and its tooltip says why. |
| [`kit::reference_field_props`](fields/kit-reference-field-props.md) | A reference field (an entity reference): a text field with a leading <code>ICON</code> in muted (an entity type&#x27;s icon) that shows <code>display</code> (the referenced entity&#x27;s name, <code>BODY</code>) at rest, or the value itself when <code>display</code> is empty, or <code>placeholder</code> in faint when the value is empty too (&quot;None&quot;). An edit edits the value itself (the guid or path the caller resolves): what an edit starts from is the value, never the display. A value that resolves to nothing is the caller&#x27;s <code>INVALID</code> mark. |
| [`kit::search_field_props`](fields/kit-search-field-props.md) | A search field: a text field with a leading icon (12 px search in faint), <code>PAD_SEARCH</code> inside, <code>GAP_ROW</code> after the icon and radius <code>RADIUS_CONTROL</code>. Without an icon it is the console&#x27;s filter. |
| [`kit::text_field_props`](fields/kit-text-field-props.md) | A one-line text field (.fld): sunken fill, controlLine edge, radius <code>RADIUS_FIELD</code>, <code>PAD_FIELD</code> inside; its text in <code>role</code> and strong, the placeholder in faint while it is empty. |
| [`kit::vector_field_props`](fields/kit-vector-field-props.md) | A vector field: one number field per component, each joined to its axis tag (.ax: <code>AXIS_TAG_WIDTH</code> 15 wide, radius <code>RADIUS_FIELD</code> on its outer side, <code>AXIS</code> text in axisText on the axis colour;the tag and its field touch), the components <code>GAP_VECTOR</code> apart, a little air between them (owner 2026-12-27; they abutted before). X, Y and Z take the axis colours; a fourth, W, takes muted. |

## Enumerations

### `kit::field_height` {#symbol-kit-field-height}

```cpp
enum class field_height : u8 {
    SMALL = 0,
    REGULAR
};
```

A field&#x27;s outer height (26 and 22, without the mockup&#x27;s extra pixels): <code>REGULAR</code> 26 (the entity name, the search field), <code>SMALL</code> 22 (property values, the console filter).

### `kit::vector_tags` {#symbol-kit-vector-tags}

```cpp
enum class vector_tags : u8 {
    AXES = 0,
    CHANNELS,
    NONE,
    RECT
};
```

What a vector field&#x27;s components are tagged with: <code>AXES</code> &quot;X&quot;, &quot;Y&quot;, &quot;Z&quot;, &quot;W&quot; (a position, a size), on the axis colours with W in muted; <code>CHANNELS</code>, a thin line in red, green, blue and muted before each number and no letter (a colour&#x27;s channels always read in this order, owner 2026-12-27); <code>RECT</code> &quot;X&quot;, &quot;Y&quot;, &quot;W&quot;, &quot;H&quot; (a rectangle as its corner and size, the mockup&#x27;s UV rect:; a value stored as two corners is converted to that first), X and Y on their axis colours, the width and height in muted; <code>NONE</code>, no tags (a matrix row), its components plain fields <code>GAP_ROW</code> apart.

## Forward Declarations

### `kit::hsv_colour` {#symbol-kit-hsv-colour}

```cpp
struct hsv_colour;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::ANGLE_UNIT"></a><code>kit::ANGLE_UNIT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"\xC2\xB0"</span></code> | The unit an angle field shows after its values: the degree sign, U+00B0 (in the baked Latin-1 range). |
| <a id="variable-kit::ASSET_SLOT_ICON"></a><code>kit::ASSET_SLOT_ICON</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">16.0</span>f</code> | The size of an asset slot&#x27;s icon in pixels at 100 % (scaled and rounded as a metric): a third of the 48 the &quot;tile.*&quot; icons are drawn on, so their edges fall on whole pixels. |
| <a id="variable-kit::COLOUR_CHANNEL_SPEED"></a><code>kit::COLOUR_CHANNEL_SPEED</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">0.005</span></code> | How fast a float channel drags in a colour picker, per pixel. |
| <a id="variable-kit::COLOUR_CHANNEL_WIDTH"></a><code>kit::COLOUR_CHANNEL_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">63.0</span>f</code> | The width of one channel in a colour picker, its tag and its field, in pixels at 100 %: a component of a vector field of three at 197 px. A picker is as wide as four of them <code>GAP_VECTOR</code> apart (264). |
| <a id="variable-kit::COLOUR_DRAG_PAYLOAD"></a><code>kit::COLOUR_DRAG_PAYLOAD</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.kit.colour"</span></code> | The drag and drop payload a colour swatch carries to another: four <code><a href="../../../engine/core/types.html#symbol-f32">f32</a></code>, red, green, blue and alpha, 0 to 1 for an 8-bit colour, the channels themselves for float ones (an HDR colour&#x27;s past 1; alpha 1 for an RGB colour). |
| <a id="variable-kit::COLOUR_FIELD_SWATCH_KEY"></a><code>kit::COLOUR_FIELD_SWATCH_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"swatch"</span></code> | The key of a colour field&#x27;s swatch, under the field&#x27;s key. |
| <a id="variable-kit::COLOUR_LINE_WIDTH"></a><code>kit::COLOUR_LINE_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4.0</span>f</code> | The width of the coloured line before each number of a colour (<code>vector_tags::CHANNELS</code>), in pixels at 100 %. |
| <a id="variable-kit::COPY_HEX_ITEM"></a><code>kit::COPY_HEX_ITEM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"copy_hex"</span></code> | The keys of a colour swatch&#x27;s context menu items (under the swatch&#x27;s key). |
| <a id="variable-kit::DISABLED_SWATCH_MIX"></a><code>kit::DISABLED_SWATCH_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.5</span>f</code> | How far a disabled colour swatch, or a disabled asset slot&#x27;s thumbnail, moves its value towards panel: half way, as the disabled edge moves controlLine (<code>DISABLED_LINE_MIX</code>), so it recedes with the rest of a disabled column while its colour stays recognisable. Only the colour moves: the value&#x27;s alpha is kept, so a transparent value is drawn as nothing, enabled or not. |
| <a id="variable-kit::PASTE_HEX_ITEM"></a><code>kit::PASTE_HEX_ITEM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"paste_hex"</span></code> |  |
| <a id="variable-kit::READ_ONLY_SWATCH_INSET"></a><code>kit::READ_ONLY_SWATCH_INSET</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">3.0</span>f</code> | How far inside its frame a <code>READ_ONLY</code> colour swatch draws its value, in pixels at 100 % (scaled and rounded as the metrics are): a chip in a clear frame, as a read-only field shows its text without the sunken well, where an editable swatch is filled with its value to its edge. |

## Functions

### Public

#### `kit::angle_field` {#function-kit-angle-field}

<div class="function-declaration" id="function-kit-angle-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> angle_field( std::string_view key, std::span&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; degrees, <span class="k">const</span> <a href="fields/kit-angle-field-props.html">angle_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>An angle field over 1 to 4 angles in degrees: one angle is a <code>NUMBER_FIELD</code> keyed <code>key</code>; two to four are a vector field with axis tags (<code>VECTOR_FIELD</code>, its components keyed &quot;x&quot;, &quot;y&quot;, &quot;z&quot;, &quot;w&quot;). The components&#x27; results joined. Asserts on another count; in a build without asserts it draws nothing.</p>

#### `kit::arrange_number_track` {#function-kit-arrange-number-track}

<div class="function-declaration" id="function-kit-arrange-number-track-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> arrange_number_track( <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bounds, <a href="../../../engine/core/types.html#symbol-f32">f32</a> textWidth, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens ) <span class="k">noexcept</span>;</code></pre></div>

<p>Where the track of a number field placed at <code>bounds</code> runs (<code>number_field_props::track</code>, pure): from the middle of the knob at the minimum to its middle at the maximum, as high as its line. Fields of one width start their tracks 60 px in, whatever their value, and only a <code>textWidth</code> (the widest text of the limits and of the values between them) that needs more room moves the start. It ends <code>PAD_CONTROL</code> before the field&#x27;s edge: 120 px of a 190 px field. Empty where less than 40 px would be left. All at 100 %.</p>

#### `kit::arrange_vector` {#function-kit-arrange-vector}

<div class="function-declaration" id="function-kit-arrange-vector-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-row-arrangement.html">row_arrangement</a> arrange_vector( <a href="../../../engine/core/types.html#symbol-usize">usize</a> components, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;bounds, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <a href="fields.html#symbol-kit-vector-tags">vector_tags</a> tags = vector_tags::AXES );</code></pre></div>

<p>Where each component&#x27;s tag and field land in a vector field of <code>components</code> (2 to 4) placed at <code>bounds</code> (pure): boxes 2k and 2k + 1 of the row are component k&#x27;s tag and field, the components <code>GAP_VECTOR</code> apart and the fields taking what the tags leave. At 197 px a vector of three gives 15 px tags and 48 px fields, a colour picker&#x27;s channels; at 218 px, 55 px fields. With <code>vector_tags::CHANNELS</code> a tag box is <code>COLOUR_LINE_WIDTH</code> wide. With <code>vector_tags::NONE</code> every tag box is empty at its field&#x27;s start, the field takes the whole component and the components lie <code>GAP_ROW</code> apart.</p>

#### `kit::asset_slot` {#function-kit-asset-slot}

<div class="function-declaration" id="function-kit-asset-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> <a href="../../../engine/assets/asset-slot/asset-slot.html">asset_slot</a>( std::string_view key, std::string &amp;value, <span class="k">const</span> <a href="fields/kit-asset-slot-props.html">asset_slot_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>An asset slot (<code>widget_kind::ASSET_SLOT</code>; its text field is keyed &quot;name&quot; under the slot&#x27;s key) editing the asset&#x27;s name or path in <code>value</code>. A drop it takes writes the payload dragged (the asset&#x27;s uuid) into <code>value</code> as one edit, started, changed and committed in the frame of the release, none when the value is that already, and moves the keyboard to the slot&#x27;s window. Disabled or <code>READ_ONLY</code> it takes no drop and refuses none.</p>

#### `kit::colour_field` {#function-kit-colour-field}

<div class="function-declaration" id="function-kit-colour-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> colour_field( std::string_view key, std::span&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels, <span class="k">const</span> <a href="fields/kit-colour-field-props.html">colour_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A colour field over 3 (RGB) or 4 (RGBA) float channels: a <code>vector_field</code> keyed <code>key</code> with channel tags, and a <code>colour_swatch</code> (<code>COLOUR_FIELD_SWATCH_KEY</code>) <code>GAP_VECTOR</code> after it. The parts&#x27; results joined. A field too narrow for both gives the swatch its room first. Asserts on another channel count; in a build without asserts it draws nothing.</p>

#### `kit::colour_swatch` {#function-kit-colour-swatch}

<div class="function-declaration" id="function-kit-colour-swatch-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> colour_swatch( std::string_view key, <a href="../theme/theme-colour.html">theme_colour</a> &amp;value, <span class="k">const</span> <a href="fields/kit-colour-swatch-props.html">colour_swatch_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A colour swatch (<code>widget_kind::COLOUR_SWATCH</code>) over an 8-bit colour. Pressed (or Enter, Space), it opens its popup (&quot;picker&quot; under the swatch&#x27;s key), the colour picker (<code>colour_picker.h</code>, keyed &quot;colour&quot; in the popup) with the value it opened on as its before chip: every change is written live, one edit (and one undo step) per drag, typed field or chip press. Escape closes the popup and puts back the value it opened on (one more edit, reported started and committed in that frame, when the value had changed); a click outside closes it and keeps the value. The popup is laid out in ImGui&#x27;s popup window, never by a strip or group the swatch is in. Dragged, the swatch carries its colour (<code>COLOUR_DRAG_PAYLOAD</code>, its hex under the pointer) to another swatch, which writes it when it is dropped there (the alpha only with <code>props.alpha</code>), its accent edge showing while the colour hovers it; the right button opens its context menu (&quot;menu&quot; under its key): Copy hex puts &quot;#rrggbb&quot; (&quot;#rrggbbaa&quot; while translucent) on the clipboard, Paste hex writes a hex the clipboard holds. A drop and a paste are each one edit, started and committed in that frame. The parts&#x27; results joined. Disabled, <code>READ_ONLY</code> or <code>MIXED</code> it opens no picker; disabled or <code>READ_ONLY</code> it takes no drop and no paste; <code>MIXED</code> it carries and copies nothing (it has no one colour).</p>

<div class="function-declaration" id="function-kit-colour-swatch-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> colour_swatch( std::string_view key, std::span&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels, <span class="k">const</span> <a href="fields/kit-colour-swatch-props.html">colour_swatch_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A colour swatch over 3 (RGB) or 4 (RGBA) float channels (a vec3 or vec4 colour property): the swatch shows the channels clamped to 0 to 1 (a channel that is not finite as 0, an RGB colour opaque), an HDR one (<code>props.hdr</code>) its colour at its hue (<code>shown_hdr_colour</code>), and its picker edits them as the 8-bit swatch&#x27;s does, with the hex field and the channels held to 0 to 1, or unclamped and without hex with <code>props.hdr</code> (HDR values stay: the picker&#x27;s area keeps a colour&#x27;s intensity past 1), its channels <code>COLOUR_CHANNEL_SPEED</code> per pixel. <code>props.hdr</code> as the picker opens holds while it is up, so a caller that decides it from the value never changes the picker under a drag. Its hex (the drag&#x27;s chip, Copy hex) spells what it shows. A colour dropped on a swatch that is not HDR is divided by its intensity first, so it keeps its hue (<code>shown_hdr_colour</code>), never each channel clamped. Asserts on another channel count; in a build without asserts it draws nothing.</p>

#### `kit::enum_field` {#function-kit-enum-field}

<div class="function-declaration" id="function-kit-enum-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> enum_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-usize">usize</a> &amp;selected, <span class="k">const</span> <a href="fields/kit-enum-field-props.html">enum_field_props</a> &amp;props, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>An enum field (<code>widget_kind::DROPDOWN</code>; its list is a <code>popup_list</code> keyed &quot;list&quot; under the field&#x27;s key) choosing <code>selected</code>. A press (or Enter, Space) opens the list, which opens on the selected row, drawn selected, scrolled into view and with the keyboard on it; a row chosen writes its index and reports started and committed in that frame (one undo entry). Choosing the selected row again changes and reports nothing, but on a <code>MIXED</code> field, whose selection holds other values too, where it commits the value for all; Escape or a click outside changes and reports nothing. A name <code>props.enabled</code> marks <code>false</code> is a disabled row (<code>popup_list</code>): it never writes or reports anything, and when it is the selected one the list opens without the selected look, the keyboard (in view) on the enabled name nearest it, and the selected row in view too while that name is less than half the list&#x27;s visible rows away. Disabled or <code>READ_ONLY</code> the field never opens.</p>

#### `kit::format_number` {#function-kit-format-number}

<div class="function-declaration" id="function-kit-format-number-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view format_number( <a href="../../../engine/core/types.html#symbol-f64">f64</a> value, <a href="../../../engine/core/types.html#symbol-i32">i32</a> decimals, <span class="k">bool</span> single, std::span&lt;<span class="k">char</span>&gt; buffer ) <span class="k">noexcept</span>;</code></pre></div>

<p>The text a number field shows and starts its edit from: &quot;inf&quot;, &quot;-inf&quot; and &quot;nan&quot; for those values, otherwise the value with <code>decimals</code> digits after the point (at most 17), or with -1 the shortest text that reads back exactly (<code>single</code>: as a 32-bit float, rounded to the nearest one, so a value past its range shows as &quot;inf&quot; or &quot;-inf&quot;). A fixed-decimals text longer than <code>buffer</code> falls back to scientific notation with the same decimals (&quot;1.00e+300&quot;), so every value&#x27;s text fits 25 bytes. Writes into <code>buffer</code> and returns the part written (empty only in a smaller buffer the text does not fit).</p>

#### `kit::height_of` {#function-kit-height-of}

<div class="function-declaration" id="function-kit-height-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> height_of(<a href="fields.html#symbol-kit-field-height">field_height</a> height, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens) <span class="k">noexcept</span>;</code></pre></div>

<p>A field height in pixels at the tokens&#x27; scale.</p>

#### `kit::measure` {#function-kit-measure}

<div class="function-declaration" id="function-kit-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-text-field-props.html">text_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A text field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-search-field-props.html">search_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A search field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A number field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-vector-field-props.html">vector_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A vector field&#x27;s size: <code>width</code> (0 when it fills) by its components&#x27; height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-5"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-angle-field-props.html">angle_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>An angle field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-6"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-enum-field-props.html">enum_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>An enum field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-7"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-reference-field-props.html">reference_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A reference field&#x27;s size: <code>width</code> (0 when it fills) by its height. Pure.</p>

<div class="function-declaration" id="function-kit-measure-8"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-colour-swatch-props.html">colour_swatch_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A colour swatch&#x27;s size: <code>width</code> (0 when it fills) by <code>CONTROL_TINY</code> (22). Pure.</p>

<div class="function-declaration" id="function-kit-measure-9"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-colour-field-props.html">colour_field_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>A colour field&#x27;s size: <code>width</code> (0 when it fills) by <code>CONTROL_TINY</code> (22). Pure.</p>

<div class="function-declaration" id="function-kit-measure-10"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure( <span class="k">const</span> <a href="fields/kit-asset-slot-props.html">asset_slot_props</a> &amp;props, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens );</code></pre></div>

<p>An asset slot&#x27;s size is width (0 when it fills) by <code>CONTROL_TINY</code> (22), twice as tall with a preview. Pure.</p>

#### `kit::number_field` {#function-kit-number-field}

<div class="function-declaration" id="function-kit-number-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> number_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-f64">f64</a> &amp;value, <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A number field (<code>widget_kind::NUMBER_FIELD</code>) over a 64-bit float.</p>

<div class="function-declaration" id="function-kit-number-field-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> number_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-f32">f32</a> &amp;value, <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A number field over a 32-bit float: its text is the float&#x27;s shortest exact text (&quot;0.9&quot;, not 0.8999999761...).</p>

<div class="function-declaration" id="function-kit-number-field-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> number_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-i64">i64</a> &amp;value, <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A number field over a 64-bit integer: it drags in whole steps and accepts only integer text, held within the limits&#x27; whole numbers (the least at or above <code>minimum</code>, the greatest at or below <code>maximum</code>; an infinite or NaN limit is no limit). Digits are read exactly, so every value of the type is reached; a number written with a point or an exponent must be whole and below 2^53 in size, where a double still names one integer. So must every number of a sum be, the field&#x27;s own value and the result included, but for being whole.</p>

<div class="function-declaration" id="function-kit-number-field-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> number_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-i32">i32</a> &amp;value, <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A number field over a 32-bit integer (as the 64-bit one, within <code><a href="../../../engine/core/types.html#symbol-i32">i32</a></code>&#x27;s range: a value beyond it is refused).</p>

<div class="function-declaration" id="function-kit-number-field-5"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> number_field( std::string_view key, <a href="../../../engine/core/types.html#symbol-u64">u64</a> &amp;value, <span class="k">const</span> <a href="fields/kit-number-field-props.html">number_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A number field over a 64-bit unsigned integer (the <code><a href="../../../engine/core/types.html#symbol-u64">u64</a></code> fields the inspector draws): as the 64-bit signed one, over 0 to 2^64 - 1, kept in unsigned integers throughout. A number below zero is refused, and so is a value past the type.</p>

#### `kit::paint_mixed_mark` {#function-kit-paint-mixed-mark}

<div class="function-declaration" id="function-kit-paint-mixed-mark-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> paint_mixed_mark(<span class="k">const</span> <a href="paint/kit-painter.html">painter</a> &amp;paint, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;textArea, <a href="tokens.html#symbol-kit-colour-token">colour_token</a> colour);</code></pre></div>

<p>Paints the <code>MIXED</code> mark of a field whose selected values differ: a dash of <code>ICON_TINY</code> across, <code>LINE_WIDTH</code> thick, in <code>colour</code> at the start of <code>textArea</code>, centred on its height (the baked fonts have no em dash). Nothing for an empty area. For fields a module draws itself, so they show mixed values as the kit&#x27;s do.</p>

#### `kit::parse_number` {#function-kit-parse-number}

<div class="function-declaration" id="function-kit-parse-number-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/types.html#symbol-f64">f64</a>&gt; parse_number(std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>Parses a plain number as a number field reads it: surrounding spaces are ignored and one leading &#x27;+&#x27; accepted (never before a sign or a space); &quot;inf&quot;, &quot;-inf&quot;, &quot;infinity&quot; and &quot;nan&quot; (any case) are the special values. nullopt for anything else, a sum included.</p>

#### `kit::path_field` {#function-kit-path-field}

<div class="function-declaration" id="function-kit-path-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> path_field( std::string_view key, std::string &amp;value, <span class="k">const</span> <a href="fields/kit-path-field-props.html">path_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A path field editing <code>value</code>: its text field is keyed <code>key</code> itself (<code>kit::field_id(key)</code>), its button &quot;pick&quot; under the key. The picker waits for the person, so the frame stands still while its dialog is up.</p>

#### `kit::reference_field` {#function-kit-reference-field}

<div class="function-declaration" id="function-kit-reference-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> reference_field( std::string_view key, std::string &amp;value, <span class="k">const</span> <a href="fields/kit-reference-field-props.html">reference_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A reference field (<code>widget_kind::TEXT_FIELD</code> under its hidden label, as a text field) editing <code>value</code>.</p>

#### `kit::rounded_number` {#function-kit-rounded-number}

<div class="function-declaration" id="function-kit-rounded-number-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view rounded_number( <a href="../../../engine/core/types.html#symbol-f64">f64</a> value, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width, <span class="k">const</span> <a href="paint/kit-text-metrics.html">text_metrics</a> &amp;metrics, std::span&lt;<span class="k">char</span>&gt; buffer );</code></pre></div>

<p>The text a <code>rounded</code> number shows at rest in <code>width</code> pixels: at most three decimals without trailing zeros (&quot;0.722&quot;, &quot;0.5&quot;, &quot;1&quot;), or as few as fit, a number below 1 losing its leading zero last (&quot;.72&quot;). A value that is not finite, and one that fits no way, keeps <code>format_number</code>&#x27;s text. Writes into <code>buffer</code>, 32 bytes or more.</p>

#### `kit::search_field` {#function-kit-search-field}

<div class="function-declaration" id="function-kit-search-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> search_field( std::string_view key, std::string &amp;value, <span class="k">const</span> <a href="fields/kit-search-field-props.html">search_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A search field (<code>widget_kind::SEARCH_FIELD</code>) editing <code>value</code>.</p>

#### `kit::shown_colour` {#function-kit-shown-colour}

<div class="function-declaration" id="function-kit-shown-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../theme/theme-colour.html">theme_colour</a> shown_colour(std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels) <span class="k">noexcept</span>;</code></pre></div>

<p>The 8-bit colour a swatch of float channels shows: each channel clamped to 0 to 1 and rounded (one that is not finite counts as 0), alpha 255 for three channels. Pure.</p>

#### `kit::shown_hdr_colour` {#function-kit-shown-hdr-colour}

<div class="function-declaration" id="function-kit-shown-hdr-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../theme/theme-colour.html">theme_colour</a> shown_hdr_colour(std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; channels) <span class="k">noexcept</span>;</code></pre></div>

<p>The 8-bit colour an HDR colour of float channels shows (its swatch, its picker&#x27;s chips and alpha strip): the colour divided by its intensity, its largest finite red, green or blue past 1 (1 otherwise), then as <code>shown_colour</code>, so a colour brighter than white shows its hue and saturation, never a hue each channel&#x27;s clamp makes ((2.4, 1.2, 0.36) is orange, #ff8026, not the yellow #ffff5c). The alpha is not divided. Pure.</p>

#### `kit::text_field` {#function-kit-text-field}

<div class="function-declaration" id="function-kit-text-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> text_field( std::string_view key, std::string &amp;value, <span class="k">const</span> <a href="fields/kit-text-field-props.html">text_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A text field (<code>widget_kind::TEXT_FIELD</code>) editing <code>value</code>, which changes only on a commit. A value longer than the shared edit buffer holds (1 KiB with its terminating zero) is cut at a character boundary and edited read-only, with a warning in the log: it can be selected and copied, never changed, so a cut value is never written back; typing or pasting past it inserts nothing. With <code>props.unbounded</code> the edit takes a text of any length instead. <code>props.takeFocus</code> starts its edit in this frame with the whole text selected and the keyboard focus on the field, as keyboard navigation would, unless it is being edited already, disabled or without a text area: a dialog&#x27;s first field takes it in the frame the dialog appears (<code>modal_dialog::appearing</code>), also while ImGui still hides that new window.</p>

#### `kit::vector_field` {#function-kit-vector-field}

<div class="function-declaration" id="function-kit-vector-field-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-edit-result.html">edit_result</a> vector_field( std::string_view key, std::span&lt;<a href="../../../engine/core/types.html#symbol-f32">f32</a>&gt; values, <span class="k">const</span> <a href="fields/kit-vector-field-props.html">vector_field_props</a> &amp;props = {}, <span class="k">const</span> std::optional&lt;<a href="layout/kit-rect.html">rect</a>&gt; &amp;bounds = std::nullopt );</code></pre></div>

<p>A vector field (<code>widget_kind::VECTOR_FIELD</code>; its components are <code>NUMBER_FIELD</code> widgets keyed &quot;x&quot;, &quot;y&quot;, &quot;z&quot;, &quot;w&quot; under the field&#x27;s key) over 2 to 4 floats; the components&#x27; results joined (any started, changed, committed, cancelled). Asserts on another component count; in a build without asserts it draws nothing.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
