---
kind: struct
---

[Engine](../../../engine.md) → [Physics](../../physics.md) → [components.h](../components.md)

# capsule_collider
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::physics` |
| Include File Path | `engine/include/conjure/physics/components.h` |
| Source File Path | N/A |
| C++ guides | [Bodies, colliders and characters](../guides/bodies-and-colliders.md), [Physics](../guides/index.md) |

## Syntax

```cpp
struct capsule_collider
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">halfHeight</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.5</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">isTrigger</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">offset</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">oneWay</code></td><td><code class="signature"><a href="../components.html#symbol-one-way-face">one_way_face</a></code></td><td><code class="signature">one_<wbr>way_<wbr>face::<wbr>OFF</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">radius</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.5</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rotation</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-quat">math::quat</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-quat">math::<wbr>quat</a>(<span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="capsule-collider.html">capsule_collider</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
