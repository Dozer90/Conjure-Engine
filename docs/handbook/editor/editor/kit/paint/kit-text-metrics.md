---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [paint.h](../paint.md)

# kit::text_metrics
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/paint.h` |
| Source File Path | `engine/src/editor/kit/paint.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API text_metrics
```





## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~text_metrics();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `measure` {#function-measure}

<div class="function-declaration" id="function-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure(
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role,
    std::string_view text) <span class="k">const</span> = <span class="mi">0</span>;</code></pre></div>

<p>The text&#x27;s advance width and the role&#x27;s line height, in pixels.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
