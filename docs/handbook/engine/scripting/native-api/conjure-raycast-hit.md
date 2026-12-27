---
kind: struct
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [native_api.h](../native-api.md)

# conjure_raycast_hit
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/native_api.h` |
| Source File Path | `engine/src/scripting/native_api.cpp` |
| C++ guides | [Hosting, the native API and hot reload](../guides/hosting-and-hot-reload.md), [Scripting](../guides/index.md) |

## Syntax

```cpp
struct conjure_raycast_hit
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">distance</code></td><td><code class="signature"><span class="k">float</span></code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">entity</code></td><td><code class="signature">uint64_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">is_trigger</code></td><td><code class="signature">uint8_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">layer</code></td><td><code class="signature">int32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">normal</code></td><td><code class="signature"><a href="conjure-vec3.html">conjure_vec3</a></code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">pad</code></td><td><code class="signature">uint8_t[<span class="na">7</span>]</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">part</code></td><td><code class="signature">uint64_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">point</code></td><td><code class="signature"><a href="conjure-vec3.html">conjure_vec3</a></code></td><td>—</td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
