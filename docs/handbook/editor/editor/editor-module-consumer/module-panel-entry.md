---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [editor_module_consumer.h](../editor-module-consumer.md)

# module_panel_entry
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_module_consumer.h` |
| Source File Path | `engine/src/editor/core/editor_module_consumer.cpp` |
| API ↗ | [Headless mode and the command model](../../../../api/editor/headless-and-commands.md), [The editor](../../../../api/editor/index.md) |

## Syntax

```cpp
struct module_panel_entry
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">icon</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kit</code></td><td><code class="signature"><a href="../kit-panel-desc/kit-panel-desc.html">kit_panel_desc</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">legacy</code></td><td><code class="signature"><a href="../panel-desc/panel-desc.html">panel_desc</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">module</code></td><td><code class="signature"><a href="../../../engine/modules/module-types/module-id.html">modules::module_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">owner</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">record</code></td><td><code class="signature"><a href="../editor-module-consumer.html#symbol-module-panel-record">module_panel_record</a></code></td><td><code class="signature">module_<wbr>panel_<wbr>record::<wbr>KIT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stockItems</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">title</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `open_by_default` {#function-open-by-default}

<div class="function-declaration" id="function-open-by-default-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open_by_default() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the panel opens when it is first registered and the layout file does not say.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<!-- doc-legacy-anchors:end -->
