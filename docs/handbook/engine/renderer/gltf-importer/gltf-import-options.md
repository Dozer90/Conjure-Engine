---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [gltf_importer.h](../gltf-importer.md)

# gltf_import_options
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/gltf_importer.h` |
| Source File Path | `engine/src/renderer/import/gltf_importer.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Renderer assets](../guides/renderer-assets.md) |

## Syntax

```cpp
struct gltf_import_options
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">collision</code></td><td><code class="signature"><a href="../gltf-importer.html#symbol-model-collision">model_collision</a></code></td><td><code class="signature">model_<wbr>collision::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">generate<wbr>Tangents</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">import<wbr>Cameras</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">importLights</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scale</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="gltf-import-options.html">gltf_import_options</a> &amp;other) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
