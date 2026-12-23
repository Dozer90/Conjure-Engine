---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::split_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API split_view final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> split_view(
    std::string_view key,
    <span class="k">const</span> <a href="kit-split-view-props.html">split_view_props</a> &amp;props = {});</code></td><td>Takes the space left, draws the divider and reads its drag. Asserts without a key.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~split_view();</code></td><td>Puts the layout cursor under both panes.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mFirst</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOffset</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSecond</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStart</code></td><td><code class="signature"><a href="../widget/kit-layout-state.html">layout_state</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `first_width` {#function-first-width}

<div class="function-declaration" id="function-first-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> first_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first pane&#x27;s width this frame, in screen pixels.</p>

#### `second` {#function-second}

<div class="function-declaration" id="function-second-1"><pre><code><span class="k">void</span> second();</code></pre></div>

<p>Moves the layout to the second pane&#x27;s top left; its lines start there until the view ends. Once.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
