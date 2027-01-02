---
kind: class
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [particles.h](../particles.md)

# particle_simulation
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/particles.h` |
| Source File Path | `engine/src/renderer/particles.cpp` |
| C++ guides | [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
class CONJURE_API particle_simulation
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">particle_simulation();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> particle_simulation(
    <a href="particle-history.html">particle_history</a> &amp;history);</code></td><td>Use this world&#x27;s picture history for the lifetime of the emitter.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~particle_simulation();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAlive</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBurst</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBurstTime</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropped</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFraction</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFull</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHasPose</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHistory</code></td><td><code class="signature"><a href="particle-history.html">particle_history</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrevious</code></td><td><code class="signature"><a href="../../core/math/transform/transform.html">math::transform</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mQuiet</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRandom</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../core/random.html#symbol-random-engine">core::<wbr>random::<wbr>engine</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRate</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSamples</code></td><td><code class="signature">std::vector&lt;<a href="particle-simulation-mote.html">mote</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSettings</code></td><td><code class="signature"><a href="../components/particle-emitter-component.html">particle_<wbr>emitter_<wbr>component</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStarted</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStep</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advance` {#function-advance}

<div class="function-declaration" id="function-advance-1"><pre><code><span class="k">void</span> advance(
    <span class="k">const</span> <a href="../components/particle-emitter-component.html">particle_emitter_component</a> &amp;settings,
    <a href="../../core/types.html#symbol-f32">f32</a> seconds);</code></pre></div>

<p>Integrate one fixed tick and retire expired particles before any births.</p>

#### `append` {#function-append}

<div class="function-declaration" id="function-append-1"><pre><code><a href="../../core/math/aabb/aabb.html">math::aabb</a> append(
    std::vector&lt;<a href="../render-scene/particle.html">particle</a>&gt; &amp;output,
    <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> texture,
    <a href="../../core/types.html#symbol-u32">u32</a> textureKey,
    <span class="k">const</span> <a href="../components/particle-emitter-component.html">particle_emitter_component</a> *look = nullptr,
    <a href="../../core/types.html#symbol-f32">f32</a> lag = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>Append the current picture and return its bounds including each quad&#x27;s radius.</p>

#### `count` {#function-count}

<div class="function-declaration" id="function-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of particles still alive, including births on this tick.</p>

#### `dropped` {#function-dropped}

<div class="function-declaration" id="function-dropped-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> dropped() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Births discarded since this emitter started, saturated at the counter limit.</p>

#### `emit` {#function-emit}

<div class="function-declaration" id="function-emit-1"><pre><code><span class="k">void</span> emit(
    <span class="k">const</span> <a href="../../core/math/transform/transform.html">math::transform</a> &amp;origin,
    <a href="../../core/types.html#symbol-u32">u32</a> available,
    <a href="../../core/types.html#symbol-u32">u32</a> requested,
    <a href="../../core/types.html#symbol-u32">u32</a> owner,
    std::span&lt;<span class="k">const</span> <a href="particle-request.html">particle_request</a>&gt; calls = {},
    <a href="../../core/string-id/string-id.html">core::string_id</a> name = {},
    <span class="k">bool</span> repeatingPreview = false,
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;object = {});</code></pre></div>

<p>Save this tick&#x27;s pose. Admit requests first, then bursts, then births along the path. The warning about a full emitter names it with <code>name</code> and leads to <code>object</code>, its scene id.</p>

#### `rewind` {#function-rewind}

<div class="function-declaration" id="function-rewind-1"><pre><code><span class="k">void</span> rewind() <span class="k">noexcept</span>;</code></pre></div>

<p>Repeat a finished one-shot preview without repeating an overflow warning.</p>

#### `wanted` {#function-wanted}

<div class="function-declaration" id="function-wanted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> wanted(
    <a href="../../core/types.html#symbol-u32">u32</a> requested,
    <span class="k">bool</span> continuous) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Local demand for calls and bursts, then for continuous emission.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
