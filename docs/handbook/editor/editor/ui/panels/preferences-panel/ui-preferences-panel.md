---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [preferences_panel.h](../preferences-panel.md)

# ui::preferences_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/preferences_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/preferences_panel.cpp` |
| C++ guides | [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API preferences_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::preferences_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">preferences_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~preferences_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CODE_<wbr>FONT_<wbr>PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"code_font"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EDIT_<wbr>THEMES_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"edit_themes"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GRAPHICS_<wbr>PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"graphics"</span></code></td><td>The pages&#x27; keys, in the order of the list.</td></tr>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"preferences"</span></code></td><td>The keys of the rows&#x27; grid, of a row&#x27;s field inside it, and of the button that opens the Themes panel. A row is keyed by its member of <code>editor.preferences.get</code> (&quot;undoSteps&quot;), a page&#x27;s section by its page.</td></tr>
<tr><td>public</td><td><code class="signature">INSPECTOR_<wbr>PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"inspector"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCardSeconds</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCardsStill</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mErrorRow</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeldNumber</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeldRow</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastError</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Needed<wbr>Size<wbr>Mib</code></td><td><code class="signature">std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Themes<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindow</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../preferences-panel.html">settings_<wbr>window</a>&gt;</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"preferences"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SCENE_<wbr>VIEW_<wbr>PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"scene_view"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">THEMES_PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"themes"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNDO_<wbr>HISTORY_<wbr>PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"undo_history"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">VALUE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"value"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `ask_for_undo_size` {#function-ask-for-undo-size}

<div class="function-declaration" id="function-ask-for-undo-size-1"><pre><code><span class="k">void</span> ask_for_undo_size(
    <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> sizeMib);</code></pre></div>

<p>Shows Undo History with a line under Size that says how much a change needs, until the size allows it. Nothing is changed.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `last_error` {#function-last-error}

<div class="function-declaration" id="function-last-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;last_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of the last refused edit, &quot;&quot; after a successful one.</p>

#### `show_page` {#function-show-page}

<div class="function-declaration" id="function-show-page-1"><pre><code><span class="k">void</span> show_page(
    std::string_view key);</code></pre></div>

<p>Shows the page with this key when the window is next drawn, without a search.</p>

#### `take_themes_request` {#function-take-themes-request}

<div class="function-declaration" id="function-take-themes-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> take_themes_request() <span class="k">noexcept</span>;</code></pre></div>

<p>Whether [Edit Themes...] was pressed since the last call: the workspace then opens the Themes panel.</p>

### Private

#### `draw_box_selection` {#function-draw-box-selection}

<div class="function-declaration" id="function-draw-box-selection-1"><pre><code><span class="k">void</span> draw_box_selection(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section);</code></pre></div>

#### `draw_choice` {#function-draw-choice}

<div class="function-declaration" id="function-draw-choice-1"><pre><code><span class="k">void</span> draw_choice(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view key,
    std::span&lt;<span class="k">const</span> std::string_view&gt; ids,
    std::span&lt;<span class="k">const</span> std::string_view&gt; names,
    std::string_view current);</code></pre></div>

#### `draw_flag` {#function-draw-flag}

<div class="function-declaration" id="function-draw-flag-1"><pre><code><span class="k">void</span> draw_flag(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view key,
    <span class="k">bool</span> checked);</code></pre></div>

#### `draw_number` {#function-draw-number}

<div class="function-declaration" id="function-draw-number-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-f64">f64</a>&gt; draw_number(
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    std::string_view key,
    <a href="../../../../../engine/core/types.html#symbol-f64">f64</a> stored,
    <a href="../../../../../engine/core/types.html#symbol-f64">f64</a> minimum,
    <a href="../../../../../engine/core/types.html#symbol-f64">f64</a> maximum,
    <a href="../../../../../engine/core/types.html#symbol-f64">f64</a> speed,
    <a href="../../../../../engine/core/types.html#symbol-i32">i32</a> decimals,
    std::string_view unit,
    std::string_view range);</code></pre></div>

<p>A number field that keeps what is dragged or typed until its edit ends. The number to send, or nullopt. <code>decimals</code> as in <code><a href="../../../kit/fields/kit-number-field-props.html">kit::number_field_props</a></code>; -1 shows at most three.</p>

#### `draw_page` {#function-draw-page}

<div class="function-declaration" id="function-draw-page-1"><pre><code><span class="k">void</span> draw_page(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view page);</code></pre></div>

#### `draw_problem` {#function-draw-problem}

<div class="function-declaration" id="function-draw-problem-1"><pre><code><span class="k">void</span> draw_problem(
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view key) <span class="k">const</span>;</code></pre></div>

#### `draw_themes` {#function-draw-themes}

<div class="function-declaration" id="function-draw-themes-1"><pre><code><span class="k">void</span> draw_themes(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section);</code></pre></div>

#### `draw_undo_history` {#function-draw-undo-history}

<div class="function-declaration" id="function-draw-undo-history-1"><pre><code><span class="k">void</span> draw_undo_history(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section);</code></pre></div>

#### `send` {#function-send}

<div class="function-declaration" id="function-send-1"><pre><code><span class="k">void</span> send(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view key,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

#### `shows` {#function-shows}

<div class="function-declaration" id="function-shows-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows(
    std::string_view key) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
