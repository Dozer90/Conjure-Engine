---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::toolbar_group
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API toolbar_group final : public layout_host
```

## Inheritance Hierarchy


[`kit::layout_host`](../widget/kit-layout-host.md) → `kit::toolbar_group`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> toolbar_group(
    <a href="kit-toolbar-strip.html">toolbar_strip</a> &amp;strip,
    <a href="../containers.html#symbol-kit-group-look">group_look</a> look = group_look::SEGMENTED);</code></td><td>Opens a group at the strip&#x27;s next position and makes it the layout host. A strip holds one group at a time (asserts otherwise).</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~toolbar_group() <span class="k">override</span>;</code></td><td>Closes the group: the strip takes its width as one item and, for <code>SEGMENTED</code>, paints its track behind it.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGap</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mItems</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLook</code></td><td><code class="signature"><a href="../containers.html#symbol-kit-group-look">group_look</a></code></td><td><code class="signature">group_<wbr>look::<wbr>SEGMENTED</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPadding</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Host</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStrip</code></td><td><code class="signature"><a href="kit-toolbar-strip.html">toolbar_strip</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The group&#x27;s extent so far (its padding included).</p>

#### `place` {#function-place}

<div class="function-declaration" id="function-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> place(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">override</span>;</code></pre></div>

<p>The next widget&#x27;s rectangle inside the group, centred vertically on the group&#x27;s track.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
