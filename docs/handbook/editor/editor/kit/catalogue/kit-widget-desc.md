---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [catalogue.h](../catalogue.md)

# kit::widget_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/catalogue.h` |
| Source File Path | `engine/src/editor/kit/catalogue.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct widget_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">children</code></td><td><code class="signature"><a href="../catalogue.html#symbol-kit-children-kind">children_kind</a></code></td><td><code class="signature">children_<wbr>kind::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">events</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="kit-event-desc.html">event_<wbr>desc</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">example</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">header</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">items</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="kit-item-desc.html">item_<wbr>desc</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../record.html#symbol-kit-widget-kind">widget_kind</a></code></td><td><code class="signature">widget_<wbr>kind::<wbr>CUSTOM</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">parts</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../record.html#symbol-kit-widget-kind">widget_<wbr>kind</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">props</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="kit-prop-desc.html">prop_<wbr>desc</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">propsType</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">summary</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">version</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
