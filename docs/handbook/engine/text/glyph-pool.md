---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# glyph_pool.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/glyph_pool.h` |
| C++ guides | [The glyph pool](guides/glyph-pool.md), [Text](guides/index.md) |

<p>The <code>DYNAMIC</code> glyph pool. Main thread only, except the work <code>rasterise()</code> and <code>start_prewarm()</code> hand their job system. A warm frame (every glyph cached, nothing to prewarm) allocates nothing. The pool keeps the rasteriser it picked up, with its contexts and faces, until its next <code>begin_frame()</code> or its destruction, so shutdown destroys the pool, or starts a frame of it, before the rasteriser&#x27;s library unloads. Both wait for the prewarm jobs, so the job system outlives the pool or is stopped before the pool goes.</p>

## Structs

| File | Description |
|---|---|
| [`glyph_key`](glyph-pool/glyph-key.md) | One rasterised glyph: the family payload&#x27;s identity, face (the <code><a href="font-document.html#symbol-font-face-style">font_face_style</a></code> <code>font_family::face_of</code> gives), size in quarter pixels, glyph, subpixel phase and outline width in quarter pixels (0 until outlines are drawn). At or above the family&#x27;s <code>subpixel_below_px()</code> the pool rasterises one phase, whatever the key asks. |
| [`glyph_lookup`](glyph-pool/glyph-lookup.md) | A lookup&#x27;s answer. The placement is valid for <code>CACHED</code> and <code>FALLBACK</code> only, until the next <code>begin_frame()</code>. <code>TOFU</code> holds no pool region: paint draws the tofu family&#x27;s code-built box itself, as solid quads (the outline of the em box at the run&#x27;s metrics, the tofu family&#x27;s glyph), so a full pool never needs a page for it. <code>REQUESTED</code> carries its request number, or <code>NO_GLYPH_REQUEST</code> when nothing was queued (the pool has no rasteriser, or the frame&#x27;s request list is full and the glyph is asked again next frame). |
| [`glyph_placement`](glyph-pool/glyph-placement.md) | Where a glyph lies in the pool: its page, its rectangle in pixels and its bearing from the pen position (x to the right, y up to the rectangle&#x27;s top edge). |
| [`glyph_pool_desc`](glyph-pool/glyph-pool-desc.md) | The pool&#x27;s settings (project settings <code>ui.text.dynamic_pool_pages</code> and <code>ui.text.rasterise_per_frame</code>). Zero counts are raised to one; pages are clamped to <code>GLYPH_POOL_MAX_PAGES</code>. A pool whose owner does not hold the rasteriser&#x27;s library (an application that does not hold the <code>conjure_freetype</code> component) sets <code>installedRasteriser</code> <code>false</code>: it never picks up the process&#x27;s rasteriser, so it never calls into a library another holder may unload, and its glyphs draw nothing. |
| [`glyph_pool_stats`](glyph-pool/glyph-pool-stats.md) | The pool&#x27;s counters since it was made (<code>pagesUsed</code> and <code>glyphsCached</code>: now). |

## Classes

| File | Description |
|---|---|
| [`glyph_pool`](glyph-pool/glyph-pool.md) | The <code>DYNAMIC</code> glyph pool. Main thread only, except the work <code>rasterise()</code> and <code>start_prewarm()</code> hand their job system. A warm frame (every glyph cached, nothing to prewarm) allocates nothing. The pool keeps the rasteriser it picked up, with its contexts and faces, until its next <code>begin_frame()</code> or its destruction, so shutdown destroys the pool, or starts a frame of it, before the rasteriser&#x27;s library unloads. Both wait for the prewarm jobs, so the job system outlives the pool or is stopped before the pool goes. |

## Enumerations

### `glyph_lookup_status` {#symbol-glyph-lookup-status}

```cpp
enum class glyph_lookup_status : u8 {
    CACHED = 0,     // the placement is valid this frame
    REQUESTED,      // queued: after rasterise(), result(request) gives the answer; nothing drawn until then
    EMPTY,          // the glyph has no ink (a space): advance only
    FALLBACK,       // the per-frame budget is spent: the placement is the nearest cached size, draw it scaled
    TOFU            // the pool is full, the glyph failed or the family is tofu: draw the tofu box
};
```

What a lookup found.

## Forward Declarations

### `glyph_pool::state` {#symbol-glyph-pool-state}

```cpp
struct state;
```

### `jobs::job_system` {#symbol-jobs-job-system}

```cpp
class job_system;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-DEFAULT_GLYPH_POOL_PAGES"></a><code>DEFAULT_GLYPH_POOL_PAGES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> |  |
| <a id="variable-DEFAULT_RASTERISE_PER_FRAME"></a><code>DEFAULT_RASTERISE_PER_FRAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">256</span></code> |  |
| <a id="variable-GLYPH_POOL_IDLE_FRAMES"></a><code>GLYPH_POOL_IDLE_FRAMES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">60</span></code> |  |
| <a id="variable-GLYPH_POOL_MAX_GROWTH"></a><code>GLYPH_POOL_MAX_GROWTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4</span></code> | How far a pool grows past its desc&#x27;s page count while the text of one frame needs more, as a multiple of that count, and how many frames a page past the count stays unused before it is given back. |
| <a id="variable-GLYPH_POOL_MAX_PAGES"></a><code>GLYPH_POOL_MAX_PAGES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>x<wbr>FFFFu / GLYPH_<wbr>POOL_<wbr>MAX_<wbr>GROWTH</code> | The largest page count a pool takes; a larger desc count is clamped to it. Grown to its limit, a pool of this many pages still numbers them below the 16-bit no-page value. |
| <a id="variable-GLYPH_POOL_PAGE_SIZE"></a><code>GLYPH_POOL_PAGE_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">512</span></code> | Pool geometry and budgets: square one-channel 8-bit pages, the default page count, the default rasterisations per frame (past it a glyph draws from the nearest cached size, scaled), and the horizontal subpixel phases below a family&#x27;s <code>subpixel_below_px()</code>. |
| <a id="variable-GLYPH_POOL_PREWARM_QUEUE"></a><code>GLYPH_POOL_PREWARM_QUEUE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">65536</span></code> | The most glyphs that wait for prewarming; <code>prewarm()</code> ignores more, and <code>prewarm_closure()</code> reads no more listed characters than this in one call. Far more than the default pool holds. |
| <a id="variable-GLYPH_SUBPIXEL_PHASES"></a><code>GLYPH_SUBPIXEL_PHASES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4</span></code> |  |
| <a id="variable-NO_GLYPH_REQUEST"></a><code>NO_GLYPH_REQUEST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>xFFFFFFFFu</code> | The request number of a lookup that queued nothing. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
