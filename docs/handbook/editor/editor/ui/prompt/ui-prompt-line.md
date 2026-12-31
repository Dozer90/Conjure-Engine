---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [prompt.h](../prompt.md)

# ui::prompt::line
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/prompt.h` |
| Source File Path | `engine/src/editor/ui/prompt.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct line
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">actions</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-prompt-log-action.html">prompt_<wbr>log_<wbr>action</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">box</code></td><td><code class="signature"><a href="ui-content-box.html">content_box</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">cell</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(<span class="k">const</span> <a href="../../kit/layout/kit-rect.html">kit::<wbr>rect</a> &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">checked</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">chosen</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(usize)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">content</code></td><td><code class="signature">std::shared_ptr&lt;<a href="ui-prompt.html">prompt</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">count</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">done</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">edited</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(std::<wbr>string_<wbr>view)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">hint</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../prompt.html#symbol-ui-prompt-line-kind">line_kind</a></code></td><td><code class="signature">line_kind::WORDS</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">label</code></td><td><code class="signature"><a href="ui-string-builder.html">string_builder</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">labelled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">log</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="ui-string-builder.html">string_<wbr>builder</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">logHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">number</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">numbers</code></td><td><code class="signature">std::span&lt;<span class="k">const</span> <a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">options</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-prompt-option.html">prompt_<wbr>option</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">placed</code></td><td><code class="signature"><a href="ui-prompt-placement.html">placement</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">selected</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">state</code></td><td><code class="signature"><a href="../prompt.html#symbol-ui-step-state">step_state</a></code></td><td><code class="signature">step_<wbr>state::<wbr>WAITING</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">text</code></td><td><code class="signature"><a href="ui-string-builder.html">string_builder</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">toggled</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(<span class="k">bool</span>)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">total</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">value</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">widgets</code></td><td><code class="signature">std::function&lt;<span class="k">void</span>()&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
