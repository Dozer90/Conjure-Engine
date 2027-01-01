---
kind: struct
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [component.h](../component.md)

# keyed_list_hook
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/component.h` |
| Source File Path | N/A |
| C++ guides | [Entities and components](../guides/entities-and-components.md) |

## Syntax

```cpp
struct keyed_list_hook
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">enabled<wbr>Member</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entity<wbr>Fields<wbr>Member</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fieldsMember</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fillDefaults</code></td><td><code class="signature"><span class="k">bool</span> (*)(<span class="k">const</span> <a href="../../core/json/value/json-value.html">core::<wbr>json::<wbr>value</a> &amp;entry,<wbr> <a href="../../core/json/document/json-document.html">core::<wbr>json::<wbr>document</a> &amp;out)</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keyMember</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">listMember</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">uniqueKey</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a> (*)(<span class="k">const</span> <a href="../../core/json/value/json-value.html">core::<wbr>json::<wbr>value</a> &amp;entry)</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
