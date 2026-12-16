---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [register.h](../register.md)

# registry_instance
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/register.h` |
| Source File Path | `engine/src/ui/register.cpp` |
| C++ guides | [Documents and registries](../guides/documents-and-registries.md), [UI](../guides/index.md) |

## Syntax

```cpp
struct registry_instance
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">create</code></td><td><code class="signature"><a href="../ui-registry.html#symbol-registry-create">registry_create</a></code></td><td><code class="signature">registry_<wbr>create::<wbr>STARTUP</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">document</code></td><td><code class="signature"><a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="registry-instance.html">registry_instance</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
