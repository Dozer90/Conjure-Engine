---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [play_edit_log.h](../play-edit-log.md)

# play_edit
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/play_edit_log.h` |
| Source File Path | `engine/src/editor/core/play_edit_log.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
struct play_edit
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">after</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../engine/core/json/document/json-document.html">core::<wbr>json::<wbr>document</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">component</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">enabled</code></td><td><code class="signature">std::optional&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entity</code></td><td><code class="signature"><a href="../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">order</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">origin</code></td><td><code class="signature"><a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a></code></td><td><code class="signature">edit_<wbr>origin::<wbr>EDITOR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">removed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">script<wbr>Identity</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scripts</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">switchedOff</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
