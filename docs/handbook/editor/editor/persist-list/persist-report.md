---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [persist_list.h](../persist-list.md)

# persist_report
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/persist_list.h` |
| Source File Path | `engine/src/editor/core/persist_list.cpp` |
| API ↗ | [Headless mode and the command model](../../../../api/editor/headless-and-commands.md), [The editor](../../../../api/editor/index.md) |

## Syntax

```cpp
struct CONJURE_API persist_report
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">applied</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">skipped</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-skip.html">persist_<wbr>skip</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">undoLabel</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `to_json` {#function-to-json}

<div class="function-declaration" id="function-to-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> to_json() <span class="k">const</span>;</code></pre></div>

<p>{applied, skipped:[{entity, component, path, reason, message}], <code>undoLabel</code>}: the <code>persist.applied</code> event and the matching members of the <code>play.stop</code> result.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
