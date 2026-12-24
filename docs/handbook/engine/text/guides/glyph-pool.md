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
and draw from in that same frame. `conjure/text/glyph_pool.h` is that cache: pages of one-channel 8-bit coverage filled
on demand by the process's glyph rasteriser ([The FreeType rasteriser](freetype-rasteriser.md)), with page eviction,
growth while one frame needs it, a per-frame budget, subpixel positioning and glyphs rasterised ahead. RASTER and SDF
families have pages of their own ([The baked pages](fonts-and-import.md#the-baked-pages)). The UI runtime owns one pool
for every context, and the renderer uploads the pages it changed. Everything is in `namespace conjure::text`.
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
                               .glyph = glyph.glyph, .face = static_cast<u8>(glyph.face)};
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
| Rasterise glyphs before they show | `prewarm(family, key)` or `prewarm_closure(family, scale)`, then `start_prewarm(&jobs)` each frame |
| Size the pool and its budget | `glyph_pool_desc` (project settings `ui.text.dynamic_pool_pages` and `ui.text.rasterise_per_frame`) |
| See whether the pool is too small | `stats().pagesUsed` above the count you gave, `stats().pageEvictions`, `stats().fullPoolTofu` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
A `glyph_key` names one image: `family` (the family's `identity()`), `sizeQuarterPx` (the em in quarter pixels),
`glyph`, `face` (the `font_face_style` that `font_family::face_of()` gives), `phase` (0 to 3) and `outlineQuarterPx`,
which must be 0 in this build.

A `glyph_lookup` is the answer: `status`, `placement` (valid for `CACHED` and `FALLBACK` only, until the next
`begin_frame()`), `scale` (the size asked for over the image's, for `CACHED` and `FALLBACK`) and `request` (for `REQUESTED`). A `glyph_placement` gives the `page`, the
rectangle `x`, `y`, `width`, `height` in pixels, and the bearing `bearingX`, `bearingY` from the pen position (x to
the right, y up to the rectangle's top edge).

| Status | Means | Draw |
|---|---|---|
| `CACHED` | the glyph is in a page | the placement, scaled by `scale`: 1, unless the glyph is [too large for a page](#pages-and-eviction) |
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
| `pagesUsed`, `glyphsCached` | pages open and glyphs in them, now; the pages are above the desc's count while the pool is over its budget |
| `glyphsRasterised` | glyphs the rasteriser drew, ink or none, the prewarmed ones included |
| `glyphsPrewarmed` | glyphs rasterised before a frame asked for them |
| `pageEvictions` | pages cleared to make room, or given back |
| `fullPoolTofu` | glyphs drawn as tofu because every page held a glyph drawn this frame |
| `budgetFallbacks` | `FALLBACK` answers: a glyph drawn five times in a frame counts five |
| `rasterScaleMisses` | runs of RASTER families drawn scaled and soft (`glyph_atlas_size::miss`), which `report_scale_miss()` counts |
| `unansweredRequests` | lookups that got no answer in their frame although the pool has a rasteriser: the request list was full, or no context could be made |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## One frame

A frame has three steps, in this order, and a glyph asked for in a frame is drawn in that frame.

1. **`begin_frame()`**, on the main thread. It waits for the prewarm jobs, clears the dirty list and the requests (a
   request made after the frame's last `rasterise()` is dropped and asked again next frame), packs the prewarmed glyphs,
   gives back pages past the budget that no text has needed for 60 frames, picks up the installed rasteriser (unless the
   desc's `installedRasteriser` is false), and destroys the faces of font payloads that only the pool still holds.
2. **`lookup(family, key)`** for every glyph the frame draws. A cached glyph answers at once and marks its page drawn
   this frame. A glyph that is not cached is queued and answers `REQUESTED` with a request number; a second lookup of
   it in the frame gets the same number. The UI's paint looks up every label of the frame before it rasterises, and
   never looks up a glyph outside the clip, so a long scrolled text asks only for the glyphs that show.
3. **`rasterise(jobs)`** rasterises the queued requests across the job system, then packs them into the pages on the
   calling thread. `result(request)` then answers `CACHED`, `EMPTY` or `TOFU`. A context that looks up after another
   context's `rasterise()` calls it again: each call answers only the lookups made since the last.

`dirty_pages()` lists, in ascending order, the pages this frame's `begin_frame()` and `rasterise()` calls changed, and
`page_pixels(page)` gives a page's `GLYPH_POOL_PAGE_SIZE` x `GLYPH_POOL_PAGE_SIZE` coverage bytes, rows top first. The
engine's UI subsystem uploads exactly those pages to the renderer.

> [!IMPORTANT]
> `key.family` must be `family.identity()` (asserted), and the pool keeps the family's payload alive while it holds a
> face or a request of it. Look glyphs up with the family you laid the run out with.

`lookup()` answers `REQUESTED` with `NO_GLYPH_REQUEST`, queuing nothing, when the pool has no rasteriser (the
glyph then draws nothing) or when the frame already holds `requestCapacity` distinct requests (the glyph is asked again
next frame). The second counts in `unansweredRequests`, so a caller that keeps its picture between frames knows to paint
again. `result(NO_GLYPH_REQUEST)` is `REQUESTED`.

## Pages and eviction

A page is `GLYPH_POOL_PAGE_SIZE` (512) pixels square, one byte a pixel: 256 KiB. Pages open on demand, up to the
desc's page count. Glyphs are packed in shelves, rows of glyphs of about one height (a shelf takes cells up to a
quarter, plus two pixels, shorter than itself), with an empty one-pixel border around each glyph so a linear sampler
at a glyph's edge never reads its neighbour.

A glyph whose image is larger than a page holds, 510 pixels with its border, is rasterised at the size at which it fills
one, and `scale` enlarges it: a little soft, but the right letter.

A new glyph goes into the first open page with room, then into a new page, then into the page drawn least recently.
That page is evicted whole: its pixels are cleared, its glyphs forgotten, and it counts in `pageEvictions`. A page
holding a glyph drawn this frame is never evicted, so nothing drawn this frame disappears under it. A screen that is not
painted again still counts as using the pages it shows.

## A full pool

When every page holds a glyph drawn this frame, the pool **grows**: it opens pages past the desc's count, up to
`GLYPH_POOL_MAX_GROWTH` (4) times it, and logs one WARN for its life, naming the setting to raise:

```text
TEXT_POOL_OVER_BUDGET: the text of one frame needs more than the glyph pool's 16 pages, so the pool grows, to 64 pages at most, until that text is gone; raise ui.text.dynamic_pool_pages
```

`begin_frame()` gives an extra page back, the last one first, once no text has needed it for `GLYPH_POOL_IDLE_FRAMES`
(60). A page keeps its number while it is open, and `page_count()` only shrinks in `begin_frame()`, so a renderer that
holds a texture for each page releases those past the count then, as the engine's UI subsystem does.

Past four times the count, a glyph that finds no room is answered `TOFU`, counted in `fullPoolTofu`, and the pool logs
one more WARN for its life:

```text
each of the 64 pages the glyph pool can grow to holds a glyph drawn this frame: glyphs that find no room draw as missing-glyph boxes; raise ui.text.dynamic_pool_pages
```

On screen, the glyphs that did not fit are missing-glyph boxes: `TOFU` holds no page region, and the UI draws the box
itself as solid quads, the outline of the em box at the run's metrics. Nothing is cached for such a glyph, so a later
frame that draws fewer glyphs evicts as usual and packs it.

## Rasterising ahead

A screen that opens for the first time asks for many glyphs in one frame. Text that will show soon can be **prewarmed**,
with what each frame leaves of its budget:

- `prewarm(family, key)` queues one glyph, in every subpixel phase its size draws with. A glyph the pool holds or that
  waits already is not queued again, and one of a baked family never is.
- `prewarm_closure(family, scale)` queues a family's prewarm list, at each of its sizes times `scale`, and those of the
  other families of its chain. A DYNAMIC document with `render.dynamic.prewarm` `"CLOSURE"` has such a list, from its
  glyph list ([Fonts and import](fonts-and-import.md#the-font-document)). Each list is read once at a scale.
- `start_prewarm(jobs)`, once a frame after the last `rasterise()`, starts as many of the waiting glyphs as the frame's
  requests left of `rasterisePerFrame`, on low-priority jobs. They run across the frame boundary, and the next
  `begin_frame()` waits for them and packs their glyphs in the order they were asked for.
- `forget_prewarms()` empties the queue, for instance because the scale it was made for is gone.

Prewarming never grows the pool. Its glyphs take free room and pages unused for 60 frames, and when there is neither,
the ones still waiting are forgotten and rasterised when they are drawn. The queue holds `GLYPH_POOL_PREWARM_QUEUE`
(65,536) glyphs. It does not keep a family's payload alive, so its glyphs go with it. A glyph the rasteriser refuses is
reported when it is drawn, not before.

The UI runtime prewarms its labels ([Layout and paint](../../ui/guides/layout-and-paint.md#text-rasterised-ahead)).

## The budget and subpixel phases

**The budget.** A frame rasterises at most `rasterisePerFrame` glyphs before it falls back. Past the budget, a glyph
with a cached size answers `FALLBACK`: the nearest cached size of the same glyph (the larger of two equally near),
with `scale` the requested size over that of the image, and `budgetFallbacks` counts it. A glyph with no cached size is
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
`GLYPH_POOL_MAX_PAGES`, so that a pool grown to four times its count still numbers its pages in 16 bits.

## A font reloaded while it draws

A hot reload swaps a family's payload, possibly in the middle of a frame whose requests still name the old one. The
pool keeps a strong reference to each payload it holds a face or a request of, so the old bytes outlive the frame's
`rasterise()`. Once nothing but the pool holds the old payload, the next `begin_frame()`, once the prewarm jobs have
joined, destroys its faces and drops the reference: no face ever reads freed bytes. Glyphs
already packed from the old payload stay in their pages, keyed by its identity, until they age out. The new payload
has a new identity, so the next frame draws it as a cold pool would.

## The rasteriser the pool uses

The pool draws through the process's installed rasteriser, which the engine installs at startup from the
`conjure_freetype` component ([The FreeType rasteriser](freetype-rasteriser.md)), when its application holds
`conjure_freetype`. The library unloads when the last application holding it stops, so the UI subsystem of an
application that does not hold it sets `installedRasteriser` to false: its pool never picks up the rasteriser, never
calls into a library another application may unload, and its glyphs draw nothing. `begin_frame()` picks up a change:
a newly installed rasteriser drops the old one's contexts and faces, and glyphs the old one refused are asked again.

> [!WARNING]
> A pool keeps the rasteriser it picked up, with its contexts and faces, until its next `begin_frame()` or its
> destruction. Shutdown therefore destroys the pool, or starts a frame of it, before `uninstall_glyph_rasteriser()`
> and before the component's library unloads: no rasteriser code may outlive its library. Both wait for the prewarm jobs,
> so the job system outlives the pool or is stopped first.

The rasteriser interface is private to the module (`engine/src/text/glyph_rasteriser.h`): a factory of contexts, one per
slot of the pool, each making faces from font programs, each face measuring and rendering one glyph at a time. The
pool's tests install a deterministic fake behind it ([Testing](../../text.md#testing)).

## Threads and determinism

The pool is main-thread only, except the work `rasterise()` and `start_prewarm()` hand their job system. `rasterise()`
dispatches the requests with
`job_system::parallel_for_slots` and keeps a rasteriser context, its faces and a scratch buffer per slot. The calling
thread has slot 0, and every other thread that rasterises, a worker or a thread helping while it waits, has its own, so
no two threads share a context or a buffer during a batch. The pool sizes and clears only the slots the batch can use
(`parallel_slot_count`). A slot may be used by a different thread in the next batch. The scratch stays valid until the
calling thread has packed the results after the join, in the order the requests were made. The prewarm jobs have
contexts, faces and scratch of their own. The pages, placements and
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
| `void prewarm(const font_family &, const glyph_key &)`, `void prewarm_closure(const font_family &, f32 scale)` | queue glyphs that text will need soon |
| `void start_prewarm(core::jobs::job_system *jobs)`, `void forget_prewarms()` | rasterise queued glyphs with the budget left; empty the queue |
| `void report_scale_miss(const font_family &, u16 bucketQuarterPx, f32 sizePx, font_face_style)` | count a RASTER run that draws scaled, and warn once for a family, face and baked size |
| `glyph_lookup result(u32 request) const` | the answer to a `REQUESTED` lookup |
| `u32 page_count() const` | the pages open now |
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
