[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# The glyph pool
<!-- doc-template:guide -->

|---|---|
| Name | The glyph pool |
| Module | Text |
| `#include` | `conjure/text/glyph_pool.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
DYNAMIC text is rasterised at the size it is drawn, so the engine needs a cache of glyph images that a frame can fill
and draw from in that same frame. `conjure/text/glyph_pool.h` is that cache: pages of one-channel 8-bit coverage
filled on demand by the process's glyph rasteriser ([The FreeType rasteriser](freetype-rasteriser.md)), with
page eviction, a per-frame budget and subpixel positioning. The UI runtime owns one pool for every context, and the
renderer uploads the pages it changed. Everything is in `namespace conjure::text`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/text/glyph_pool.h"

#include <span>
#include <vector>

using namespace conjure;
using namespace conjure::text;

void upload_glyph_page(u16 page, std::span<const u8> pixels);      // the renderer's side

// One frame of one run, as the UI's paint does it: every lookup, one rasterise(), then the answers.
void draw_run(glyph_pool &pool, const font_family &family, std::span<const positioned_glyph> glyphs, f32 sizePx,
              std::vector<glyph_lookup> &answers, core::jobs::job_system *jobs) {
    pool.begin_frame();
    answers.clear();
    for (const positioned_glyph &glyph : glyphs) {
        const glyph_key key = {.family = family.identity(), .sizeQuarterPx = static_cast<u16>(sizePx * 4.0f),
                               .glyph = glyph.glyph};
        answers.push_back(pool.lookup(family, key));
    }
    pool.rasterise(jobs);                                   // null: on this thread
    for (glyph_lookup &answer : answers) {
        if (answer.status == glyph_lookup_status::REQUESTED) {
            answer = pool.result(answer.request);           // drawn this frame, not the next
        }
    }
    for (const u16 page : pool.dirty_pages()) {
        upload_glyph_page(page, pool.page_pixels(page));
    }
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Start a frame | `begin_frame()`, on the main thread |
| Find a glyph, or ask for it | `lookup(family, key)` |
| Rasterise what was asked for, on the job system | `rasterise(&jobs)`; `rasterise(nullptr)` on this thread |
| Get the answer to a request | `result(lookup.request)` after `rasterise()` |
| Upload what changed | `dirty_pages()` and `page_pixels(page)` |
| Size the pool and its budget | `glyph_pool_desc` (project settings `ui.text.dynamic_pool_pages` and `ui.text.rasterise_per_frame`) |
| See whether the pool is too small | `stats().fullPoolTofu`, `stats().pageEvictions` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
A `glyph_key` names one image: `family` (the family's `identity()`), `sizeQuarterPx` (the em in quarter pixels),
`glyph`, `phase` (0 to 3) and two fields that must be 0 in this build, `face` and `outlineQuarterPx`.

A `glyph_lookup` is the answer: `status`, `placement` (valid for `CACHED` and `FALLBACK` only, until the next
`begin_frame()`), `scale` (for `FALLBACK`) and `request` (for `REQUESTED`). A `glyph_placement` gives the `page`, the
rectangle `x`, `y`, `width`, `height` in pixels, and the bearing `bearingX`, `bearingY` from the pen position (x to
the right, y up to the rectangle's top edge).

| Status | Means | Draw |
|---|---|---|
| `CACHED` | the glyph is in a page | the placement |
| `REQUESTED` | queued; `result(request)` answers after `rasterise()` | nothing yet |
| `EMPTY` | the glyph has no ink (a space) | nothing; advance only |
| `FALLBACK` | the frame's budget is spent; the placement is the nearest cached size | the placement, scaled by `scale` |
| `TOFU` | the pool is full, the rasteriser refused the glyph, or the family is the tofu family | the tofu box, which holds no page region |

| `glyph_pool_desc` | Default | Clamp |
|---|---|---|
| `pages` | `DEFAULT_GLYPH_POOL_PAGES` (16) | 1 to `GLYPH_POOL_MAX_PAGES` (16383) |
| `rasterisePerFrame` | `DEFAULT_RASTERISE_PER_FRAME` (256) | at least 1 |
| `requestCapacity` | 4096 | at least 1 |
| `installedRasteriser` | `true`: the pool picks up the process's installed rasteriser | none; `false` for a pool whose owner does not hold the rasteriser's library |

| `glyph_pool_stats` | Counts |
|---|---|
| `pagesUsed`, `glyphsCached` | pages opened and glyphs in them, now |
| `glyphsRasterised` | glyphs the rasteriser drew, ink or none |
| `pageEvictions` | pages cleared to make room |
| `fullPoolTofu` | glyphs drawn as tofu because every page held a glyph drawn this frame |
| `budgetFallbacks` | `FALLBACK` answers: a glyph drawn five times in a frame counts five |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## One frame

A frame has three steps, in this order, and a glyph asked for in a frame is drawn in that frame.

1. **`begin_frame()`**, on the main thread. It clears the dirty list and the requests (a request made after the
   frame's last `rasterise()` is dropped and asked again next frame), picks up the installed rasteriser (unless the
   desc's `installedRasteriser` is false), and destroys the faces of font payloads that only the pool still holds.
2. **`lookup(family, key)`** for every glyph the frame draws. A cached glyph answers at once and marks its page drawn
   this frame. A glyph that is not cached is queued and answers `REQUESTED` with a request number; a second lookup of
   it in the frame gets the same number. The UI's paint looks up every label of the frame before it rasterises, and
   never looks up a glyph outside the clip, so a long scrolled text asks only for the glyphs that show.
3. **`rasterise(jobs)`** rasterises the queued requests across the job system, then packs them into the pages on the
   calling thread. `result(request)` then answers `CACHED`, `EMPTY` or `TOFU`. A context that looks up after another
   context's `rasterise()` calls it again: each call answers only the lookups made since the last.

`dirty_pages()` lists, in ascending order, the pages this frame's `rasterise()` calls changed, and `page_pixels(page)`
gives a page's `GLYPH_POOL_PAGE_SIZE` x `GLYPH_POOL_PAGE_SIZE` coverage bytes, rows top first. The engine's UI
subsystem uploads exactly those pages to the renderer.

> [!IMPORTANT]
> `key.family` must be `family.identity()` (asserted), and the pool keeps the family's payload alive while it holds a
> face or a request of it. Look glyphs up with the family you laid the run out with.

`lookup()` answers `REQUESTED` with `NO_GLYPH_REQUEST`, queuing nothing, when the pool has no rasteriser (DYNAMIC text
then draws nothing) or when the frame already holds `requestCapacity` distinct requests (the glyph is asked again
next frame). `result(NO_GLYPH_REQUEST)` is `REQUESTED`.

## Pages and eviction

A page is `GLYPH_POOL_PAGE_SIZE` (512) pixels square, one byte a pixel: 256 KiB. Pages open on demand, up to the
desc's page count. Glyphs are packed in shelves, rows of glyphs of about one height (a shelf takes cells up to a
quarter, plus two pixels, shorter than itself), with an empty one-pixel border around each glyph so a linear sampler
at a glyph's edge never reads its neighbour. A glyph larger than a page holds is refused and draws as tofu.

A new glyph goes into the first open page with room, then into a new page, then into the page drawn least recently.
That page is evicted whole: its pixels are cleared, its glyphs forgotten, and it counts in `pageEvictions`. A page
holding a glyph drawn this frame is never evicted, so nothing drawn this frame disappears under it.

## A full pool

When every page holds a glyph drawn this frame, a glyph that finds no room is answered `TOFU`, counted in
`fullPoolTofu`, and the pool logs one WARN for its life, naming the setting to raise:

```
every one of the glyph pool's 16 pages holds a glyph drawn this frame: glyphs that find no room draw as
missing-glyph boxes; raise ui.text.dynamic_pool_pages
```

On screen, the glyphs that did not fit are missing-glyph boxes: `TOFU` holds no page region, and the UI draws the box
itself as solid quads, the outline of the em box at the run's metrics. Nothing is cached for such a glyph, so a later
frame that draws fewer glyphs evicts as usual and packs it.

## The budget and subpixel phases

**The budget.** A frame rasterises at most `rasterisePerFrame` glyphs before it falls back. Past the budget, a glyph
with a cached size answers `FALLBACK`: the nearest cached size of the same glyph (the larger of two equally near),
with `scale` the requested size over the cached one, and `budgetFallbacks` counts it. A glyph with no cached size is
rasterised anyway. The next frame has budget again and asks for the real size.

**Subpixel phases.** Below a family's `subpixel_below_px()` (24 pixels unless its document says otherwise), a glyph
can be rasterised at `GLYPH_SUBPIXEL_PHASES` (4) horizontal positions, shifted right by `phase / 4` of a pixel, so
small text keeps its spacing. At or above that size the pool rasterises one phase, whatever the key asks. The UI's
labels place a small glyph at the pixel below its pen position and take the phase from the remainder in quarters.

## Settings

The engine makes the UI's pool from two project settings, which a project's `project.json` holds under `ui.text`:

| Setting | Field | Range |
|---|---|---|
| `ui.text.dynamic_pool_pages` | `glyph_pool_desc::pages` | 1 to `GLYPH_POOL_MAX_PAGES` (16383); 16 pages are 4 MiB |
| `ui.text.rasterise_per_frame` | `glyph_pool_desc::rasterisePerFrame` | at least 1 |

A `glyph_pool_desc` made in code is not refused: the pool raises a zero count to one and clamps pages to
`GLYPH_POOL_MAX_PAGES`. It never opens more pages than its count.

## A font reloaded while it draws

A hot reload swaps a family's payload, possibly in the middle of a frame whose requests still name the old one. The
pool keeps a strong reference to each payload it holds a face or a request of, so the old bytes outlive the frame's
`rasterise()`. Once nothing but the pool holds the old payload, the next `begin_frame()`, which runs after the
previous frame's jobs have joined, destroys its faces and drops the reference: no face ever reads freed bytes. Glyphs
already packed from the old payload stay in their pages, keyed by its identity, until they age out. The new payload
has a new identity, so the next frame draws it as a cold pool would.

## The rasteriser the pool uses

The pool draws through the process's installed rasteriser, which the engine installs at startup from the
`conjure_freetype` component ([The FreeType rasteriser](freetype-rasteriser.md)), when its application holds
`conjure_freetype`. The library unloads when the last application holding it stops, so the UI subsystem of an
application that does not hold it sets `installedRasteriser` to false: its pool never picks up the rasteriser, never
calls into a library another application may unload, and its DYNAMIC text draws nothing. `begin_frame()` picks up a
change:
a newly installed rasteriser drops the old one's contexts and faces, and glyphs the old one refused are asked again.

> [!WARNING]
> A pool keeps the rasteriser it picked up, with its contexts and faces, until its next `begin_frame()` or its
> destruction. Shutdown therefore destroys the pool, or starts a frame of it, before `uninstall_glyph_rasteriser()`
> and before the component's library unloads: no rasteriser code may outlive its library.

The rasteriser interface is private to the module (`engine/src/text/glyph_rasteriser.h`): a factory of contexts, one per
slot of the pool, each making faces from font programs, each face measuring and rendering one glyph at a time. The
pool's tests install a deterministic fake behind it ([Testing](../../text.md#testing)).

## Threads and determinism

The pool is main-thread only, except the work `rasterise()` hands its job system. It dispatches the requests with
`job_system::parallel_for_slots` and keeps a rasteriser context, its faces and a scratch buffer per slot. The calling
thread has slot 0, and every other thread that rasterises, a worker or a thread helping while it waits, has its own, so
no two threads share a context or a buffer during a batch. The pool sizes and clears only the slots the batch can use
(`parallel_slot_count`). A slot may be used by a different thread in the next batch. The scratch stays valid until the
calling thread has packed the results after the join, in the order the requests were made. The pages, placements and
statistics are therefore byte-identical whatever the worker count, and a warm frame, every glyph cached, allocates
nothing.

A face the rasteriser refuses makes that glyph `TOFU`, cached as such, and the pool logs one WARN per font naming the
glyph, the size and the reason. A slot that cannot make a context leaves its requests unanswered (they are asked
again, and the next batch may give them to another slot), and the pool logs one WARN for its whole life, however
many slots fail.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `glyph_pool()`, `explicit glyph_pool(const glyph_pool_desc &)` | a pool of the default or the given size; movable, not copyable |
| `void begin_frame()` | start a frame |
| `glyph_lookup lookup(const font_family &, const glyph_key &)` | find a glyph, queuing it when it is not cached |
| `void rasterise(core::jobs::job_system *jobs)` | rasterise and pack the requests since the last call |
| `glyph_lookup result(u32 request) const` | the answer to a `REQUESTED` lookup |
| `u32 page_count() const` | the pages opened so far |
| `span<const u8> page_pixels(u16 page) const` | a page's coverage, rows top first; empty past `page_count()` |
| `span<const u16> dirty_pages() const` | the pages changed this frame, ascending |
| `const glyph_pool_stats &stats() const` | the counters since the pool was made |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Laying out text](laying-out-text.md), [The FreeType rasteriser](freetype-rasteriser.md), [Jobs](../../core/guides/jobs.md)
- 🛠 Handbook: [Text module](../../text.md), [UI module](../../ui.md)
<!-- doc-content:related:end -->
