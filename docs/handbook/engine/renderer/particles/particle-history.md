---
kind: class
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [particles.h](../particles.md)

# particle_history
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/particles.h` |
| Source File Path | `engine/src/renderer/particles.cpp` |
| C++ guides | [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
class CONJURE_API particle_history
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mExtras</code></td><td><code class="signature">std::vector&lt;<a href="particle-history-extra.html">extra</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFirstUnseen</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLatest</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNext</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPresented</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPresenting</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStepped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin_picture` {#function-begin-picture}

<div class="function-declaration" id="function-begin-picture-1"><pre><code><span class="k">void</span> begin_picture(
    <a href="../../core/types.html#symbol-f32">f32</a> lag) <span class="k">noexcept</span>;</code></pre></div>

<p>Begin extraction at the chosen interpolation lag, before appending any sprays.</p>

#### `begin_step` {#function-begin-step}

<div class="function-declaration" id="function-begin-step-1"><pre><code><span class="k">void</span> begin_step(
    <span class="k">bool</span> presenting) <span class="k">noexcept</span>;</code></pre></div>

<p>Start a fixed tick. Only running games taking pictures keep missed flashes.</p>

#### `finish_picture` {#function-finish-picture}

<div class="function-declaration" id="function-finish-picture-1"><pre><code><span class="k">void</span> finish_picture(
    <a href="../render-scene/render-scene.html">render_scene</a> &amp;scene);</code></pre></div>

<p>Append the extras that fit, silently discarding the rest.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
