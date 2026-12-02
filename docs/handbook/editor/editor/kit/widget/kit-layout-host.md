---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [widget.h](../widget.md)

# kit::layout_host
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/widget.h` |
| Source File Path | `engine/src/editor/kit/widget.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API layout_host
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">layout_host();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~layout_host();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `place` {#function-place}

<div class="function-declaration" id="function-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../layout/kit-rect.html">rect</a> place(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) = <span class="mi">0</span>;</code></pre></div>

<p>The rectangle of the next widget, measured at <code>size</code>; the host advances past it.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
