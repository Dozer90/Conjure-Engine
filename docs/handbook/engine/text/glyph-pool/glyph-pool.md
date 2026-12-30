---
kind: class
---

[Engine](../../../engine.md) → [Text](../../text.md) → [glyph_pool.h](../glyph-pool.md)

# glyph_pool
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/glyph_pool.h` |
| Source File Path | `engine/src/text/glyph_pool.cpp` |
| C++ guides | [The glyph pool](../guides/glyph-pool.md), [Text](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API glyph_pool
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">glyph_pool();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> glyph_pool(
    <span class="k">const</span> <a href="glyph-pool-desc.html">glyph_pool_desc</a> &amp;desc);</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">glyph_pool(
    <a href="glyph-pool.html">glyph_pool</a> &amp;&amp;) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~glyph_pool();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin_frame` {#function-begin-frame}

<div class="function-declaration" id="function-begin-frame-1"><pre><code><span class="k">void</span> begin_frame();</code></pre></div>

<p>Starts a frame: waits for the prewarm jobs, clears the dirty list and the requests, packs the prewarmed glyphs, gives back pages past the budget that no text has needed for <code>GLYPH_POOL_IDLE_FRAMES</code>, picks up the installed rasteriser (unless the desc&#x27;s <code>installedRasteriser</code> is <code>false</code>), and destroys the faces of payloads that only the pool still holds (every job has joined, so none still reads them).</p>

#### `cached` {#function-cached}

<div class="function-declaration" id="function-cached-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-lookup.html">glyph_lookup</a> cached(
    <span class="k">const</span> <a href="glyph-key.html">glyph_key</a> &amp;key) <span class="k">const</span>;</code></pre></div>

<p>For a last layout change after rasterisation, reuse this frame&#x27;s pages without queuing, evicting or keeping anything. A missing size can use the nearest cached one (<code>FALLBACK</code>). With no image available the answer is <code>REQUESTED</code> with <code>NO_GLYPH_REQUEST</code>. Paint normally next frame for the exact size.</p>

#### `dirty_pages` {#function-dirty-pages}

<div class="function-declaration" id="function-dirty-pages-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u16">u16</a>&gt; dirty_pages() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pages <code><a href="#function-begin-frame-1">begin_frame</a>()</code> and <code><a href="#function-rasterise-1">rasterise</a>()</code> changed this frame, in ascending order.</p>

#### `forget_prewarms` {#function-forget-prewarms}

<div class="function-declaration" id="function-forget-prewarms-1"><pre><code><span class="k">void</span> forget_prewarms() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets the glyphs that wait for prewarming and which lists were read, for instance because the scale they were queued at is gone. Glyphs already on a job are still packed.</p>

#### `keep_page` {#function-keep-page}

<div class="function-declaration" id="function-keep-page-1"><pre><code><span class="k">void</span> keep_page(
    <a href="../../core/types.html#symbol-u16">u16</a> page) <span class="k">noexcept</span>;</code></pre></div>

<p>Counts a page as drawn this frame, so that no glyph of the frame takes it: what a caller draws again without a lookup stays. A page not open yet changes nothing.</p>

#### `lookup` {#function-lookup}

<div class="function-declaration" id="function-lookup-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-lookup.html">glyph_lookup</a> lookup(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family,
    <span class="k">const</span> <a href="glyph-key.html">glyph_key</a> &amp;key);</code></pre></div>

<p>Finds a glyph of <code>family</code>, queuing it when it is not cached; the pool keeps the family&#x27;s payload alive while it holds a face or a request of it. <code>key.family</code> must be <code>family.identity()</code> (asserted).</p>

#### `page_count` {#function-page-count}

<div class="function-declaration" id="function-page-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> page_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pages open now, at most <code>GLYPH_POOL_MAX_GROWTH</code> times the desc&#x27;s page count. Only <code><a href="#function-begin-frame-1">begin_frame</a>()</code> makes the number smaller, and a page keeps its number while it is open.</p>

#### `page_pixels` {#function-page-pixels}

<div class="function-declaration" id="function-page-pixels-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u8">u8</a>&gt; page_pixels(
    <a href="../../core/types.html#symbol-u16">u16</a> page) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A page&#x27;s 8-bit coverage values, <code>GLYPH_POOL_PAGE_SIZE</code> squared, rows top first; empty past <code><a href="#function-page-count-1">page_count</a>()</code>.</p>

#### `prewarm` {#function-prewarm}

<div class="function-declaration" id="function-prewarm-1"><pre><code><span class="k">void</span> prewarm(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family,
    <span class="k">const</span> <a href="glyph-key.html">glyph_key</a> &amp;key);</code></pre></div>

<p>Queues a glyph that text will probably need soon, in every subpixel phase the family draws it with at that size (<code>key.phase</code> is not read). A glyph the pool holds or that waits already is not queued again, and one of the tofu family or of a baked one never. A queued glyph does not keep the family&#x27;s payload alive: it is forgotten with it.</p>

#### `prewarm_closure` {#function-prewarm-closure}

<div class="function-declaration" id="function-prewarm-closure-1"><pre><code><span class="k">void</span> prewarm_closure(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family,
    <a href="../../core/types.html#symbol-f32">f32</a> scale);</code></pre></div>

<p>Queues the glyphs of the family&#x27;s prewarm list (<code>font_family::prewarm_characters()</code>, regular face, at each of <code>prewarm_sizes()</code> times <code>scale</code>), and those of every family of its chain from that family&#x27;s own list. A family&#x27;s list is read once at a scale, until <code><a href="#function-forget-prewarms-1">forget_prewarms</a>()</code>: asking again does nothing.</p>

#### `rasterise` {#function-rasterise}

<div class="function-declaration" id="function-rasterise-1"><pre><code><span class="k">void</span> rasterise(
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs);</code></pre></div>

<p>Rasterises the requests queued since the frame started or the last <code><a href="#function-rasterise-1">rasterise</a>()</code> across <code>jobs</code> (<code>null</code>: on this thread), each worker through its own rasteriser context, then packs them in request order on this thread, so a context that looks up after another context&#x27;s <code><a href="#function-rasterise-1">rasterise</a>()</code> calls it again. Glyphs the rasteriser refuses become <code>TOFU</code>.</p>

#### `report_scale_miss` {#function-report-scale-miss}

<div class="function-declaration" id="function-report-scale-miss-1"><pre><code><span class="k">void</span> report_scale_miss(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family,
    <a href="../../core/types.html#symbol-u16">u16</a> bucketQuarterPx,
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR);</code></pre></div>

<p>Counts a run of a <code>RASTER</code> family that draws scaled, since no bucket of the family is within a quarter pixel of its size (<code>glyph_atlas_size::miss</code>), and outside a Distribution build warns once per family, face and bucket (<code>RASTER_SCALE_MISS</code>). The pool draws nothing for such a run: it keeps the count beside its own because it is the one text state every context shares.</p>

#### `result` {#function-result}

<div class="function-declaration" id="function-result-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-lookup.html">glyph_lookup</a> result(
    <a href="../../core/types.html#symbol-u32">u32</a> request) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The answer to a lookup that returned <code>REQUESTED</code>, once a <code><a href="#function-rasterise-1">rasterise</a>()</code> after it has run this frame: <code>CACHED</code>, <code>EMPTY</code> or <code>TOFU</code>, or <code>REQUESTED</code> when it was not rasterised. <code>REQUESTED</code> for <code>NO_GLYPH_REQUEST</code>.</p>

#### `start_prewarm` {#function-start-prewarm}

<div class="function-declaration" id="function-start-prewarm-1"><pre><code><span class="k">void</span> start_prewarm(
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs);</code></pre></div>

<p>Starts rasterising queued glyphs on low-priority jobs (<code>null</code>, or no worker: on this thread, before it returns), as many as this frame&#x27;s requests leave of the desc&#x27;s <code>rasterisePerFrame</code>; the others wait for a later frame. Call it once a frame, after the last <code><a href="#function-rasterise-1">rasterise</a>()</code>; the next <code><a href="#function-begin-frame-1">begin_frame</a>()</code> packs the glyphs. They take free room within the budget, and pages unused for <code>GLYPH_POOL_IDLE_FRAMES</code>. When there is neither, the glyphs still waiting are forgotten and each is rasterised when it is drawn. So is one the rasteriser refuses, which is reported then.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="glyph-pool-stats.html">glyph_pool_stats</a> &amp;stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The counters: <code><a href="#function-lookup-1">lookup</a>()</code> adds the budget fallbacks and the requests past the capacity, <code><a href="#function-report-scale-miss-1">report_scale_miss</a>()</code> the scale misses, and <code><a href="#function-begin-frame-1">begin_frame</a>()</code> and <code><a href="#function-rasterise-1">rasterise</a>()</code> the rest.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="glyph-pool.html">glyph_pool</a> &amp;<span class="k">operator</span>=(
    <a href="glyph-pool.html">glyph_pool</a> &amp;&amp;) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
