---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [components.h](../components.md)

# sprite_playback
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/components.h` |
| Source File Path | `engine/src/renderer/components.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct CONJURE_API sprite_playback
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">authored</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">cursor</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entered<wbr>This<wbr>Sync</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entries</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">first</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fps</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">index</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">last</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">lastSync</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">playing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">requested</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">restart<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">runStart</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">selected</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">shownName</code></td><td><code class="signature"><a href="../../core/string-id/string-id.html">core::string_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stopped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">textureKey</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">usingClip</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">version</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advance` {#function-advance}

<div class="function-declaration" id="function-advance-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view advance(
    <span class="k">const</span> <a href="sprite-animation-component.html">sprite_animation_component</a> &amp;data,
    <span class="k">const</span> <a href="sprite-component.html">sprite_component</a> *sprite,
    <a href="../../core/types.html#symbol-f32">f32</a> delta,
    <a href="../../core/types.html#symbol-u64">u64</a> syncNumber = <span class="mi">0</span>) <span class="k">noexcept</span>;</code></pre></div>

<p>Resolves changes and advances by simulated seconds. A diagnostic is returned once per invalid choice. Pass the world&#x27;s sync number, or zero for an independent clock that counts its own syncs.</p>

#### `is_playing` {#function-is-playing}

<div class="function-declaration" id="function-is-playing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_playing(
    <span class="k">const</span> <a href="sprite-animation-component.html">sprite_animation_component</a> &amp;data) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Includes clips awaiting their first sync or texture.</p>

#### `play` {#function-play}

<div class="function-declaration" id="function-play-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view play(
    <span class="k">const</span> <a href="sprite-animation-component.html">sprite_animation_component</a> &amp;data,
    <span class="k">const</span> <a href="sprite-component.html">sprite_component</a> &amp;sprite,
    <a href="../../core/string-id/string-id.html">core::string_id</a> name,
    <span class="k">bool</span> restart) <span class="k">noexcept</span>;</code></pre></div>

<p>Empty on success. An invalid request leaves the previous choice alone.</p>

#### `position` {#function-position}

<div class="function-declaration" id="function-position-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f64">f64</a> position() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Seconds into the shown clip, including a fractional pose. A finished clip holds its full duration.</p>

#### `stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code><span class="k">void</span> stop(
    <span class="k">const</span> <a href="sprite-animation-component.html">sprite_animation_component</a> &amp;data) <span class="k">noexcept</span>;</code></pre></div>

<p>Returns to the authored frame at the next sync.</p>

#### `uv` {#function-uv}

<div class="function-declaration" id="function-uv-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> uv(
    <span class="k">const</span> <a href="sprite-component.html">sprite_component</a> &amp;sprite) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Gets the current pose for drawing, or the Sprite&#x27;s original UVs when the sheet is unavailable.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
