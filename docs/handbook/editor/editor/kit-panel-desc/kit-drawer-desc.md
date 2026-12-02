---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [kit_panel_desc.h](../kit-panel-desc.md)

# kit_drawer_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::core::json` |
| Include File Path | `engine/include/conjure/editor/kit_panel_desc.h` |
| Source File Path | N/A |
| API ↗ | [Headless mode and the command model](../../../../api/editor/headless-and-commands.md), [The editor](../../../../api/editor/index.md), [The widget kit](../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct kit_drawer_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">draw</code></td><td><code class="signature"><a href="../kit-panel-desc.html#symbol-kit-drawer-draw-fn">kit_drawer_draw_fn</a></code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EXTENSION_<wbr>POINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/string-id/string-id.html">core::<wbr>string_<wbr>id</a></code></td><td><code class="signature">{<span class="s">"editor.kit_<wbr>drawer"</span>}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">typeName</code></td><td><code class="signature"><span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">userData</code></td><td><code class="signature"><span class="k">void</span> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
