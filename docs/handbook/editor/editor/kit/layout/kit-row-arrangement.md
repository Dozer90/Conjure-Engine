---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [layout.h](../layout.md)

# kit::row_arrangement
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/layout.h` |
| Source File Path | `engine/src/editor/kit/layout.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct row_arrangement
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">boxes</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>slot_<wbr>box,<wbr> MAX_<wbr>ROW_<wbr>SLOTS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">count</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">overflow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `box` {#function-box}

<div class="function-declaration" id="function-box-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-slot-box.html">slot_box</a> box(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The box of slot <code>index</code>; an empty box at the row&#x27;s start for an index past the end.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
