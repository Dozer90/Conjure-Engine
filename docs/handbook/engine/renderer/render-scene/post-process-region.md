---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [render_scene.h](../render-scene.md)

# post_process_region
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/render_scene.h` |
| Source File Path | `engine/src/renderer/render_scene.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct post_process_region : post_process_shape
```

## Inheritance Hierarchy


[`post_process_shape`](post-process-shape.md) → `post_process_region`





## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">adaptation<wbr>Speed<wbr>Down</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">adaptation<wbr>Speed<wbr>Up</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">agxLook</code></td><td><code class="signature">std::optional&lt;<a href="../render-settings.html#symbol-agx-look">agx_look</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">bloomEnabled</code></td><td><code class="signature">std::optional&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">bloom<wbr>Intensity</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">exposure</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../render-settings.html#symbol-exposure-mode">exposure_<wbr>mode</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">exposure<wbr>Compensation</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">manualEv100</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maxEv100</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minEv100</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">priority</code></td><td><code class="signature"><a href="../../core/types.html#symbol-i32">i32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reinhard<wbr>White<wbr>Point</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssaoEnabled</code></td><td><code class="signature">std::optional&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssao<wbr>Intensity</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssaoRadius</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssao<wbr>Thickness</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">tonemap</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../render-settings.html#symbol-tonemap-operator">tonemap_<wbr>operator</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `visit_settings` {#function-visit-settings}

<div class="function-declaration" id="function-visit-settings-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span> Visitor&gt; <span class="k">void</span> visit_settings(
    <a href="../../core/types.html#symbol-f32">f32</a> weight,
    Visitor visit) <span class="k">const</span>;</code></pre></div>

<p>Visit exactly the fields sampled by the renderer at a positive region weight. Each callback gets the volume field name, destination member, target value and effective strength (one for a switch).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
