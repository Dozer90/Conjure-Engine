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

<p>Starts a frame: clears the dirty list and the requests, picks up the installed rasteriser (unless the desc&#x27;s <code>installedRasteriser</code> is <code>false</code>), and destroys the faces of payloads that only the pool still holds (the previous frame&#x27;s <code><a href="#function-rasterise-1">rasterise</a>()</code> has joined, so no job still reads them).</p>

#### `dirty_pages` {#function-dirty-pages}

<div class="function-declaration" id="function-dirty-pages-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u16">u16</a>&gt; dirty_pages() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pages <code><a href="#function-rasterise-1">rasterise</a>()</code> changed this frame, in ascending order.</p>

#### `lookup` {#function-lookup}

<div class="function-declaration" id="function-lookup-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-lookup.html">glyph_lookup</a> lookup(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family,
    <span class="k">const</span> <a href="glyph-key.html">glyph_key</a> &amp;key);</code></pre></div>

<p>Finds a glyph of <code>family</code>, queuing it when it is not cached; the pool keeps the family&#x27;s payload alive while it holds a face or a request of it. <code>key.family</code> must be <code>family.identity()</code> (asserted).</p>

#### `page_count` {#function-page-count}

<div class="function-declaration" id="function-page-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> page_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pages opened so far, at most the desc&#x27;s page count.</p>

#### `page_pixels` {#function-page-pixels}

<div class="function-declaration" id="function-page-pixels-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u8">u8</a>&gt; page_pixels(
    <a href="../../core/types.html#symbol-u16">u16</a> page) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A page&#x27;s 8-bit coverage values, <code>GLYPH_POOL_PAGE_SIZE</code> squared, rows top first; empty past <code><a href="#function-page-count-1">page_count</a>()</code>.</p>

#### `rasterise` {#function-rasterise}

<div class="function-declaration" id="function-rasterise-1"><pre><code><span class="k">void</span> rasterise(
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs);</code></pre></div>

<p>Rasterises the requests queued since the frame started or the last <code><a href="#function-rasterise-1">rasterise</a>()</code> across <code>jobs</code> (<code>null</code>: on this thread), each worker through its own rasteriser context, then packs them in request order on this thread, so a context that looks up after another context&#x27;s <code><a href="#function-rasterise-1">rasterise</a>()</code> calls it again. Glyphs the rasteriser refuses become <code>TOFU</code>.</p>

#### `result` {#function-result}

<div class="function-declaration" id="function-result-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-lookup.html">glyph_lookup</a> result(
    <a href="../../core/types.html#symbol-u32">u32</a> request) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The answer to a lookup that returned <code>REQUESTED</code>, once a <code><a href="#function-rasterise-1">rasterise</a>()</code> after it has run this frame: <code>CACHED</code>, <code>EMPTY</code> or <code>TOFU</code>, or <code>REQUESTED</code> when it was not rasterised. <code>REQUESTED</code> for <code>NO_GLYPH_REQUEST</code>.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="glyph-pool-stats.html">glyph_pool_stats</a> &amp;stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The counters: <code><a href="#function-lookup-1">lookup</a>()</code> adds the budget fallbacks, <code><a href="#function-rasterise-1">rasterise</a>()</code> the rest.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="glyph-pool.html">glyph_pool</a> &amp;<span class="k">operator</span>=(
    <a href="glyph-pool.html">glyph_pool</a> &amp;&amp;) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
