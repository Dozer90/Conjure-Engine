---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [components.h](../components.md)

# post_process_volume_component
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/components.h` |
| Source File Path | `engine/src/renderer/components.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct post_process_volume_component
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">adaptation<wbr>Speed<wbr>Down</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.adaptation<wbr>Speed<wbr>Down</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">adaptation<wbr>Speed<wbr>Up</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.adaptation<wbr>Speed<wbr>Up</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">agxLook</code></td><td><code class="signature"><a href="../render-settings.html#symbol-agx-look">agx_look</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.agx<wbr>Look</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">bloomEnabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.bloom<wbr>Enabled</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">bloom<wbr>Intensity</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.bloom<wbr>Intensity</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">exposure</code></td><td><code class="signature"><a href="../render-settings.html#symbol-exposure-mode">exposure_mode</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.exposure</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">exposure<wbr>Compensation</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.exposure<wbr>Compensation</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fadeDistance</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">manualEv100</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.manual<wbr>Ev100</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maxEv100</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.max<wbr>Ev100</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minEv100</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.min<wbr>Ev100</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">offset</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Adaptation<wbr>Speed<wbr>Down</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Adaptation<wbr>Speed<wbr>Up</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Agx<wbr>Look</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Bloom<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Bloom<wbr>Intensity</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Exposure</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Exposure<wbr>Compensation</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Manual<wbr>Ev100</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Max<wbr>Ev100</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Min<wbr>Ev100</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Reinhard<wbr>White<wbr>Point</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Ssao<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Ssao<wbr>Intensity</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Ssao<wbr>Radius</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Ssao<wbr>Thickness</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">override<wbr>Tonemap</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">priority</code></td><td><code class="signature"><a href="../../core/types.html#symbol-i32">i32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">radius</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reinhard<wbr>White<wbr>Point</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.reinhard<wbr>White<wbr>Point</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">shape</code></td><td><code class="signature"><a href="../components.html#symbol-volume-shape">volume_shape</a></code></td><td><code class="signature">volume_<wbr>shape::<wbr>BOX</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">size</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">2.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssaoEnabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature"><a href="../render-settings/ssao-settings.html">ssao_<wbr>settings</a>{}.enabled</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssao<wbr>Intensity</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/ssao-settings.html">ssao_<wbr>settings</a>{}.intensity</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssaoRadius</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/ssao-settings.html">ssao_<wbr>settings</a>{}.radius</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ssao<wbr>Thickness</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><a href="../render-settings/ssao-settings.html">ssao_<wbr>settings</a>{}.thickness</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">tonemap</code></td><td><code class="signature"><a href="../render-settings.html#symbol-tonemap-operator">tonemap_operator</a></code></td><td><code class="signature"><a href="../render-settings/post-process-settings.html">post_<wbr>process_<wbr>settings</a>{}.tonemap</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="post-process-volume-component.html">post_process_volume_component</a> &amp;other) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
