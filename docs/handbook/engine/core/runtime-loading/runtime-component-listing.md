---
kind: struct
---

[Engine](../../../engine.md) → [Core](../../core.md) → [runtime_loading.h](../runtime-loading.md)

# runtime_component_listing
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::core` |
| Include File Path | `engine/include/conjure/core/runtime_loading.h` |
| Source File Path | `engine/src/core/system/runtime_loading.cpp` |
| API ↗ | [Processes, libraries and images](../../../../api/core/system.md) |

## Syntax

```cpp
struct runtime_component_listing
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">component</code></td><td><code class="signature"><a href="../runtime-loading.html#symbol-runtime-component">runtime_component</a></code></td><td><code class="signature">runtime_<wbr>component::<wbr>COUNT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">file</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">identity</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="runtime-component-listing.html">runtime_component_listing</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
