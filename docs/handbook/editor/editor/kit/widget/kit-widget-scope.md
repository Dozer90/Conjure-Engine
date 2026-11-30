---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [widget.h](../widget.md)

# kit::widget_scope
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/widget.h` |
| Source File Path | `engine/src/editor/kit/widget.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md) |

## Syntax

```cpp
class CONJURE_API widget_scope final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">widget_scope(
    std::string_view key,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size,
    <span class="k">const</span> <a href="kit-widget-options.html">widget_options</a> &amp;options = {});</code></td><td><code>A</code> widget of <code>size</code> at the current layout position, or where the current <code><a href="kit-layout-host.html">layout_host</a></code> places it; the layout advances past it.</td></tr>
<tr><td>public</td><td><code class="signature">widget_scope(
    std::string_view key,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds,
    <span class="k">const</span> <a href="kit-widget-options.html">widget_options</a> &amp;options = {});</code></td><td><code>A</code> widget at an explicit rectangle (from a <code><a href="../layout/kit-row-layout.html">row_layout</a></code> arrangement); the layout cursor ends below it.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~widget_scope();</code></td><td>Writes the widget&#x27;s final state and drawing tokens to its record.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBounds</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFill</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKind</code></td><td><code class="signature"><a href="../record.html#symbol-kit-widget-kind">widget_kind</a></code></td><td><code class="signature">widget_<wbr>kind::<wbr>CUSTOM</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLine</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLook</code></td><td><code class="signature"><a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a></code></td><td><code class="signature">item_<wbr>state_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecordItem</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">NO_RECORD_ITEM</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRole</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-type-role">type_role</a></code></td><td><code class="signature">type_role::BODY</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature"><a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a></code></td><td><code class="signature">item_<wbr>state_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mText</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle the widget occupies, in screen pixels.</p>

#### `describe` {#function-describe}

<div class="function-declaration" id="function-describe-1"><pre><code><span class="k">void</span> describe(
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> fill,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> line,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> text,
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role) <span class="k">noexcept</span>;</code></pre></div>

<p>Records the tokens and role the widget was drawn with (the conformance tests compare them).</p>

#### `disabled` {#function-disabled}

<div class="function-declaration" id="function-disabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> disabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True inside an enabled <code><a href="kit-disabled-scope.html">disabled_scope</a></code>. <code>A</code> disabled widget is never hovered, held or pressed, neither by the mouse nor by keyboard navigation (Space, Enter) or <code>ImGui::ActivateItemByID</code>.</p>

#### `focused` {#function-focused}

<div class="function-declaration" id="function-focused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> focused() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the navigation focus is on the widget.</p>

#### `held` {#function-held}

<div class="function-declaration" id="function-held-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> held() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the widget is held: the mouse button went down on it and is still down, or a key activation (Space) holds it.</p>

#### `hovered` {#function-hovered}

<div class="function-declaration" id="function-hovered-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> hovered() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the mouse is over the widget and ImGui lets it take the hover; never while disabled.</p>

#### `id` {#function-id}

<div class="function-declaration" id="function-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The widget&#x27;s ImGui id, its key hashed in the current id stack; 0 for an empty key.</p>

#### `kind` {#function-kind}

<div class="function-declaration" id="function-kind-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../record.html#symbol-kit-widget-kind">widget_kind</a> kind() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the widget is (<code>widget_options::kind</code>), as the frame record keeps it.</p>

#### `kit` {#function-kit}

<div class="function-declaration" id="function-kit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context/kit-kit-context.html">kit_context</a> &amp;kit() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The kit context the widget belongs to (the current one when it opened).</p>

#### `look` {#function-look}

<div class="function-declaration" id="function-look-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> look() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The state the widget is drawn in: its real state plus the states a <code><a href="kit-state-preview-scope.html">state_preview_scope</a></code> shows. Widgets choose their colours from it and act on the real state (<code><a href="#function-hovered-1">hovered</a>()</code>, <code><a href="#function-held-1">held</a>()</code>, <code><a href="#function-pressed-1">pressed</a>()</code>).</p>

#### `paint` {#function-paint}

<div class="function-declaration" id="function-paint-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../paint/kit-painter.html">painter</a> paint() <span class="k">const</span>;</code></pre></div>

<p><code>A</code> painter over the current window&#x27;s draw list whose texts are recorded to this widget.</p>

#### `pressed` {#function-pressed}

<div class="function-declaration" id="function-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the widget was pressed: a click (released on it, or pressed with <code>pressOnClick</code>), Space or Enter while it has the navigation focus, or <code>ImGui::ActivateItemByID</code>.</p>

#### `record_index` {#function-record-index}

<div class="function-declaration" id="function-record-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> record_index() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The index of the widget&#x27;s frame record item (<code>NO_RECORD_ITEM</code> while recording is off).</p>

#### `shows` {#function-shows}

<div class="function-declaration" id="function-shows-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows(
    <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> flag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code><a href="#function-look-1">look</a>()</code> holds the flag.</p>

#### `tokens` {#function-tokens}

<div class="function-declaration" id="function-tokens-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../tokens/kit-token-set.html">token_set</a> &amp;tokens() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tokens of the kit context the widget belongs to.</p>

#### `visible` {#function-visible}

<div class="function-declaration" id="function-visible-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> visible() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>False when ImGui clipped the widget: <code>draw()</code> may skip painting then.</p>

### Private

#### `has` {#function-has}

<div class="function-declaration" id="function-has-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has(
    <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> flag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code><span class="k">void</span> open(
    std::string_view key,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds,
    <span class="k">const</span> <a href="kit-widget-options.html">widget_options</a> &amp;options);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
