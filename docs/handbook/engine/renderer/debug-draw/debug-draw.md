---
kind: class
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [debug_draw.h](../debug-draw.md)

# debug_draw
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/debug_draw.h` |
| Source File Path | `engine/src/renderer/debug_draw.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
class CONJURE_API debug_draw
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">debug_draw();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~debug_draw();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mImmediate</code></td><td><code class="signature"><a href="debug-draw-buffer.html">debug_draw_buffer</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Immediate<wbr>Text</code></td><td><code class="signature">std::vector&lt;<a href="debug-draw-text-record.html">text_record</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Immediate<wbr>Text<wbr>Bytes</code></td><td><code class="signature">std::vector&lt;<span class="k">char</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMutex</code></td><td><code class="signature"><span class="k">mutable</span> std::mutex</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStats</code></td><td><code class="signature"><a href="debug-draw-stats.html">debug_draw_stats</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTimed</code></td><td><code class="signature">std::vector&lt;<a href="debug-draw-timed-entry.html">timed_entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Timed<wbr>Depth<wbr>Vertices</code></td><td><code class="signature"><a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Timed<wbr>Dropped<wbr>This<wbr>Frame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Timed<wbr>Overflow<wbr>Warned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Timed<wbr>Overlay<wbr>Vertices</code></td><td><code class="signature"><a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTimedText</code></td><td><code class="signature">std::vector&lt;<a href="debug-draw-text-record.html">text_record</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Timed<wbr>Text<wbr>Bytes</code></td><td><code class="signature">std::vector&lt;<span class="k">char</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `append_to` {#function-append-to}

<div class="function-declaration" id="function-append-to-1"><pre><code><span class="k">void</span> append_to(
    <a href="debug-draw-buffer.html">debug_draw_buffer</a> &amp;target);</code></pre></div>

<p><code><a href="#function-append-to-1">append_to</a>(target, view)</code> without a view: the shapes are appended, this frame&#x27;s text is dropped and counted, and the timed text is kept but not drawn.</p>

<div class="function-declaration" id="function-append-to-2"><pre><code><span class="k">void</span> append_to(
    <a href="debug-draw-buffer.html">debug_draw_buffer</a> &amp;target,
    <span class="k">const</span> <a href="debug-text-view.html">debug_text_view</a> &amp;view);</code></pre></div>

<p>Appends the immediate shapes and every live timed shape to <code>target</code>, expands this frame&#x27;s text and every live timed text against <code>view</code> into lines there, and clears the immediate shapes and text. Without a view (see <code><a href="debug-text-view.html">debug_text_view</a></code>) this frame&#x27;s text is dropped and counted in <code>textDroppedWithoutView</code> and the timed text is not drawn this time. Text anchored at or behind a perspective camera&#x27;s eye draws nothing. Records the vertices it added in <code>lastAppendVertices</code>.</p>

#### `axes` {#function-axes}

<div class="function-declaration" id="function-axes-1"><pre><code><span class="k">void</span> axes(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-mat4">math::mat4</a> &amp;worldFromLocal,
    <a href="../../core/types.html#symbol-f32">f32</a> length = <span class="mi">1.0</span>f,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f,
    <a href="../debug-draw.html#symbol-debug-depth">debug_depth</a> depth = debug_depth::TESTED);</code></pre></div>

<p>Axis lines (<code>debug_draw_buffer::axes</code>) that live this frame (<code>durationSeconds</code> not positive, NaN included) or for <code>durationSeconds</code>.</p>

#### `box` {#function-box}

<div class="function-declaration" id="function-box-1"><pre><code><span class="k">void</span> box(
    <span class="k">const</span> <a href="../../core/math/aabb/aabb.html">math::aabb</a> &amp;box,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> &amp;colour,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f,
    <a href="../debug-draw.html#symbol-debug-depth">debug_depth</a> depth = debug_depth::TESTED);</code></pre></div>

<p>A box (<code>debug_draw_buffer::box</code>) that lives this frame (<code>durationSeconds</code> not positive, NaN included) or for <code>durationSeconds</code>.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear();</code></pre></div>

<p>Drops every immediate and timed shape and text; the counters are kept.</p>

#### `line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code><span class="k">void</span> line(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;a,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;b,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> &amp;colour,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f,
    <a href="../debug-draw.html#symbol-debug-depth">debug_depth</a> depth = debug_depth::TESTED);</code></pre></div>

<p>A line that lives this frame (<code>durationSeconds</code> not positive, NaN included) or for <code>durationSeconds</code>.</p>

#### `sphere` {#function-sphere}

<div class="function-declaration" id="function-sphere-1"><pre><code><span class="k">void</span> sphere(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;centre,
    <a href="../../core/types.html#symbol-f32">f32</a> radius,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> &amp;colour,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f,
    <a href="../debug-draw.html#symbol-debug-depth">debug_depth</a> depth = debug_depth::TESTED);</code></pre></div>

<p>A sphere (<code>debug_draw_buffer::sphere</code>) that lives this frame (<code>durationSeconds</code> not positive, NaN included) or for <code>durationSeconds</code>.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="debug-draw-stats.html">debug_draw_stats</a> stats() <span class="k">const</span>;</code></pre></div>

<p>The text and timed shape counters and the size of the last <code>append_to</code>.</p>

#### `submit` {#function-submit}

<div class="function-declaration" id="function-submit-1"><pre><code><span class="k">void</span> submit(
    <span class="k">const</span> <a href="debug-draw-buffer.html">debug_draw_buffer</a> &amp;shape,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f);</code></pre></div>

<p>Adds a prepared buffer as an immediate (<code>durationSeconds</code> not positive, NaN included) or timed entry.</p>

#### `text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code><span class="k">void</span> text(
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;anchor,
    std::string_view utf8,
    <span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> &amp;colour,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds = <span class="mi">0.0</span>f,
    <a href="../debug-draw.html#symbol-debug-depth">debug_depth</a> depth = debug_depth::OVERLAY);</code></pre></div>

<p>Debug text that lives this frame (<code>durationSeconds</code> not positive, NaN included) or for <code>durationSeconds</code>, drawn by <code>append_to</code> as lines of the built-in stroke font in the plane of the view&#x27;s camera: each line centred horizontally on <code>anchor</code>, the first baseline through it and each line feed starting a line below, <code>DEBUG_TEXT_PIXEL_HEIGHT</code> times the view&#x27;s UI scale pixels of its <code>viewportHeightPixels</code> high at any distance. <code>OVERLAY</code> by default, so a label stays visible inside what it names. Text longer than <code>MAX_DEBUG_TEXT_BYTES</code> is cut at a code point (<code>textTruncated</code>); a call that would take the queued text over <code>MAX_DEBUG_TEXT_ARENA_BYTES</code> is dropped (<code>textDroppedArenaFull</code>). Empty text queues and counts nothing. Each malformed UTF-8 <code><a href="../../core/types.html#symbol-byte">byte</a></code> draws &#x27;?&#x27;.</p>

#### `tick` {#function-tick}

<div class="function-declaration" id="function-tick-1"><pre><code><span class="k">void</span> tick(
    <a href="../../core/types.html#symbol-f32">f32</a> deltaSeconds);</code></pre></div>

<p>Ages the timed shapes and text and drops the expired ones; the bytes of expired text are reclaimed (the timed arena is compacted and keeps its capacity).</p>

#### `timed_entry_count` {#function-timed-entry-count}

<div class="function-declaration" id="function-timed-entry-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> timed_entry_count() <span class="k">const</span>;</code></pre></div>

<p>Number of timed shapes still alive (timed text is not counted).</p>

### Private

#### `add_timed` {#function-add-timed}

<div class="function-declaration" id="function-add-timed-1"><pre><code><span class="k">void</span> add_timed(
    <a href="debug-draw-buffer.html">debug_draw_buffer</a> &amp;&amp;shape,
    <a href="../../core/types.html#symbol-f32">f32</a> durationSeconds);</code></pre></div>

#### `expand_text` {#function-expand-text}

<div class="function-declaration" id="function-expand-text-1"><pre><code><span class="k">static</span> <span class="k">void</span> expand_text(
    <a href="debug-draw-buffer.html">debug_draw_buffer</a> &amp;target,
    <span class="k">const</span> <a href="debug-draw-text-record.html">text_record</a> &amp;record,
    std::string_view utf8,
    <span class="k">const</span> <a href="debug-text-view.html">debug_text_view</a> &amp;view);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
