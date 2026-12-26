---
kind: struct
---

[Engine](../../../engine.md) → [Physics](../../physics.md) → [components.h](../components.md)

# joint
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::physics` |
| Include File Path | `engine/include/conjure/physics/components.h` |
| Source File Path | N/A |
| C++ guides | [Bodies, colliders and characters](../guides/bodies-and-colliders.md), [Physics](../guides/index.md) |

## Syntax

```cpp
struct CONJURE_API joint
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">anchor</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">angularSpeed</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">axis</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::<wbr>vec3</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">body</code></td><td><code class="signature"><a href="../components.html#symbol-joint-body">joint_body</a></code></td><td><code class="signature">joint_body::SELF</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">collide<wbr>Connected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">damping</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.8</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">drive</code></td><td><code class="signature"><a href="../components.html#symbol-joint-drive">joint_drive</a></code></td><td><code class="signature">joint_drive::OFF</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">frequency</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">2.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../components.html#symbol-joint-kind">joint_kind</a></code></td><td><code class="signature">joint_<wbr>kind::<wbr>HINGE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">limits</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maxForce</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maximumAngle</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.57079633</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maximum<wbr>Length</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maximum<wbr>Travel</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minimumAngle</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature">-<span class="mi">1.57079633</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minimum<wbr>Length</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minimum<wbr>Travel</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">other</code></td><td><code class="signature"><a href="../../ecs/entity/entity.html">ecs::entity</a></code></td><td><code class="signature">ecs::NULL_ENTITY</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">otherAnchor</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">speed</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">spring</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">toWorld</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">worldOffset</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec3">math::<wbr>vec3</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `local_normal` {#function-local-normal}

<div class="function-declaration" id="function-local-normal-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> local_normal() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Local unit vector perpendicular to a valid axis, shared by preview and simulation.</p>

#### `valid` {#function-valid}

<div class="function-declaration" id="function-valid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> valid() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the authored settings can safely be applied to the solver.</p>

#### `validation_error` {#function-validation-error}

<div class="function-declaration" id="function-validation-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <span class="k">char</span> *validation_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first rule the settings break, or <code>null</code> when the <code><a href="joint.html">joint</a></code> is valid.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="joint.html">joint</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
