---
kind: struct
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [export_dialog.h](../export-dialog.md)

# ui::export_dialog::step_row
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/export_dialog.h` |
| Source File Path | `engine/src/editor/ui/panels/export_dialog.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
struct step_row
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">errors</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">files</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>usize,<wbr> <a href="../../../../../engine/engine/export/export-file-hint.html">engine::<wbr>export_<wbr>file_<wbr>hint</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">log</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../prompt/ui-string-builder.html">string_<wbr>builder</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">numbers</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">open</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">problems</code></td><td><code class="signature">std::set&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">said</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">seconds</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">state</code></td><td><code class="signature"><a href="../../prompt.html#symbol-ui-step-state">step_state</a></code></td><td><code class="signature">step_<wbr>state::<wbr>WAITING</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">title</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">warnings</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `forget` {#function-forget}

<div class="function-declaration" id="function-forget-1"><pre><code><span class="k">void</span> forget(
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> entry);</code></pre></div>

#### `say` {#function-say}

<div class="function-declaration" id="function-say-1"><pre><code><span class="k">void</span> say(
    <a href="../../prompt/ui-string-builder.html">string_builder</a> entry);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
