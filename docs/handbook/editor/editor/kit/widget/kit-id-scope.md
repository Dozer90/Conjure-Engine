---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [widget.h](../widget.md)

# kit::id_scope
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/widget.h` |
| Source File Path | `engine/src/editor/kit/widget.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API id_scope final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> id_scope(
    std::string_view key);</code></td><td>Pushes <code>key</code>, hashed as an ImGui label is; an empty key asserts.</td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> id_scope(
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> index);</code></td><td>Pushes <code>index</code>, hashed as its eight bytes of data.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~id_scope();</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
