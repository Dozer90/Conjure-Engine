#pragma once

#include "conjure/text/text_layout.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <memory>
#include <span>

// The DYNAMIC glyph pool (docs/design/19_ui_system.md 12.1.6, 12.1.7, 12.1.8): one-channel 8-bit coverage pages filled
// on demand by the process's glyph rasteriser (the conjure_freetype component, 12.1.15; with none installed a glyph
// draws nothing), shared by every context. One frame:
//
//   pool.begin_frame();                                         // main thread: release faces of replaced payloads
//   text::glyph_lookup found = pool.lookup(family, key);        // paint: CACHED gives the placement
//   pool.rasterise(&jobs);                                      // after paint: rasterise the requests in parallel
//   if (found.status == text::glyph_lookup_status::REQUESTED) { found = pool.result(found.request); }
//   for (u16 page : pool.dirty_pages()) { upload(pool.page_pixels(page)); }
//
// Requests are deduplicated and packed in first-request order on the main thread, so the pages are byte-identical
// whatever the thread count (21.1), and a glyph requested this frame is drawn this frame. A full pool evicts the least
// recently drawn page (never one drawn this frame). When every page holds a glyph drawn this frame, the pool grows past
// its budget, to GLYPH_POOL_MAX_GROWTH times it, with one WARN (TEXT_POOL_OVER_BUDGET) naming the setting
// ui.text.dynamic_pool_pages, and gives the extra pages back once no text needs them. Past that a glyph draws as the
// tofu box, counted in the stats, with one WARN. A glyph larger than a page is rasterised at the size at which it fills
// one and drawn scaled up, a little soft.
//
// Text that will show soon can be rasterised ahead, with what a frame leaves of its budget:
//
//   pool.prewarm(family, key);                                  // any time, for instance when a screen is made
//   pool.start_prewarm(&jobs);                                  // each frame, after its last rasterise()
//
// Those jobs run at low priority across the frame boundary; the next begin_frame() waits for them and packs what they
// drew in the order it was asked for. A glyph that is looked up before then is rasterised in its frame as always.
//
// Face lifetime across a reload (12.1.8): while the pool caches a rasteriser face or holds a request of a family, it
// keeps a strong reference to the family's payload. A reload swaps the family's payload; once nothing but the pool
// holds the old payload, the next begin_frame(), once the prewarm jobs have joined (the previous frame's rasterise()
// joined its own), destroys its faces and drops the reference, so no face reads freed bytes. Glyphs already packed from
// the old payload stay in the pages, keyed by its identity, until they age out.

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::text {

    /// <summary>
    /// Pool geometry and budgets (12.1.7, 12.1.8): square one-channel 8-bit pages, the default page count, the default
    /// rasterisations per frame (past it a glyph draws from the nearest cached size, scaled), and the horizontal
    /// subpixel phases below a family's subpixel_below_px().
    /// </summary>
    inline constexpr u32 GLYPH_POOL_PAGE_SIZE = 512;
    inline constexpr u32 DEFAULT_GLYPH_POOL_PAGES = 16;
    inline constexpr u32 DEFAULT_RASTERISE_PER_FRAME = 256;
    inline constexpr u32 GLYPH_SUBPIXEL_PHASES = 4;

    /// <summary>
    /// How far a pool grows past its desc's page count while the text of one frame needs more, as a multiple of that
    /// count (12.1.7), and how many frames a page past the count stays unused before it is given back.
    /// </summary>
    inline constexpr u32 GLYPH_POOL_MAX_GROWTH = 4;
    inline constexpr u32 GLYPH_POOL_IDLE_FRAMES = 60;

    /// <summary>
    /// The largest page count a pool takes; a larger desc count is clamped to it. Grown to its limit, a pool of this
    /// many pages still numbers them below the 16-bit no-page value.
    /// </summary>
    inline constexpr u32 GLYPH_POOL_MAX_PAGES = 0xFFFFu / GLYPH_POOL_MAX_GROWTH;

    /// <summary>
    /// The most glyphs that wait for prewarming; prewarm() ignores more, and prewarm_closure() reads no more listed
    /// characters than this in one call. Far more than the default pool holds.
    /// </summary>
    inline constexpr u32 GLYPH_POOL_PREWARM_QUEUE = 65536;

    /// <summary>
    /// The request number of a lookup that queued nothing.
    /// </summary>
    inline constexpr u32 NO_GLYPH_REQUEST = 0xFFFFFFFFu;

    /// <summary>
    /// One rasterised glyph: the family payload's identity, face (the font_face_style font_family::face_of gives), size
    /// in quarter pixels, glyph, subpixel phase and outline width in quarter pixels (0 until outlines are drawn). At or
    /// above the family's subpixel_below_px() the pool rasterises one phase, whatever the key asks.
    /// </summary>
    struct glyph_key {
        u64 family = 0;
        u16 sizeQuarterPx = 0;
        u16 glyph = 0;
        u16 outlineQuarterPx = 0;
        u8 face = 0;
        u8 phase = 0;

        [[nodiscard]] bool operator==(const glyph_key &) const noexcept = default;
    };

    /// <summary>
    /// Where a glyph lies in the pool: its page, its rectangle in pixels and its bearing from the pen position (x to
    /// the right, y up to the rectangle's top edge).
    /// </summary>
    struct glyph_placement {
        u16 page = 0;
        u16 x = 0;
        u16 y = 0;
        u16 width = 0;
        u16 height = 0;
        i16 bearingX = 0;
        i16 bearingY = 0;

        [[nodiscard]] bool operator==(const glyph_placement &) const noexcept = default;
    };

    /// <summary>
    /// What a lookup found.
    /// </summary>
    enum class glyph_lookup_status : u8 {
        CACHED = 0,     // the placement is valid this frame
        REQUESTED,      // queued: after rasterise(), result(request) gives the answer; nothing drawn until then
        EMPTY,          // the glyph has no ink (a space): advance only
        FALLBACK,       // the per-frame budget is spent: the placement is the nearest cached size, draw it scaled
        TOFU            // the pool is full, the glyph failed or the family is tofu: draw the tofu box
    };

    /// <summary>
    /// A lookup's answer. The placement is valid for CACHED and FALLBACK only, until the next begin_frame(). TOFU
    /// holds no pool region: paint draws the tofu family's code-built box itself, as solid quads (the outline of the
    /// em box at the run's metrics, the tofu family's glyph), so a full pool never needs a page for it. REQUESTED
    /// carries its request number, or NO_GLYPH_REQUEST when nothing was queued (the pool has no rasteriser, or the
    /// frame's request list is full and the glyph is asked again next frame).
    /// </summary>
    struct glyph_lookup {
        glyph_lookup_status status = glyph_lookup_status::REQUESTED;
        glyph_placement placement = {};
        // CACHED and FALLBACK: the requested size over the image's. 1 for a CACHED glyph, unless it is too large for a
        // page and so rasterised smaller.
        f32 scale = 1.0f;
        u32 request = NO_GLYPH_REQUEST;
    };

    /// <summary>
    /// The pool's settings (project settings ui.text.dynamic_pool_pages and ui.text.rasterise_per_frame). Zero counts
    /// are raised to one; pages are clamped to GLYPH_POOL_MAX_PAGES. A pool whose owner does not hold the rasteriser's
    /// library (an application that does not hold the conjure_freetype component) sets installedRasteriser false: it
    /// never picks up the process's rasteriser, so it never calls into a library another holder may unload, and its
    /// glyphs draw nothing.
    /// </summary>
    struct glyph_pool_desc {
        u32 pages = DEFAULT_GLYPH_POOL_PAGES;
        u32 rasterisePerFrame = DEFAULT_RASTERISE_PER_FRAME;
        u32 requestCapacity = 4096;     // the most distinct requests a frame queues; more draw as REQUESTED next frame
        bool installedRasteriser = true;
    };

    /// <summary>
    /// The pool's counters since it was made (pagesUsed and glyphsCached: now).
    /// </summary>
    struct glyph_pool_stats {
        u32 pagesUsed = 0;              // above the desc's page count while the pool is over its budget
        u32 glyphsCached = 0;
        u64 glyphsRasterised = 0;       // the prewarmed ones included
        u64 glyphsPrewarmed = 0;        // rasterised before a frame asked for them
        u64 pageEvictions = 0;          // pages cleared or given back
        u64 fullPoolTofu = 0;           // glyphs drawn as tofu because every page held a glyph drawn this frame
        u64 budgetFallbacks = 0;        // FALLBACK answers: a glyph drawn five times in a frame counts five
        u64 rasterScaleMisses = 0;      // runs of RASTER families drawn scaled and soft (glyph_atlas_size::miss)
        // Lookups that got no answer in their frame though the pool has a rasteriser: the request list was full, or no
        // context could be made. Such a glyph is not drawn, so a caller that keeps its picture looks it up again.
        u64 unansweredRequests = 0;

        [[nodiscard]] bool operator==(const glyph_pool_stats &) const noexcept = default;
    };

    /// <summary>
    /// The DYNAMIC glyph pool. Main thread only, except the work rasterise() and start_prewarm() hand their job system.
    /// A warm frame (every glyph cached, nothing to prewarm) allocates nothing. The pool keeps the rasteriser it picked
    /// up, with its contexts and faces, until its next begin_frame() or its destruction, so shutdown destroys the pool,
    /// or starts a frame of it, before the rasteriser's library unloads. Both wait for the prewarm jobs, so the job
    /// system outlives the pool or is stopped before the pool goes.
    /// </summary>
    class CONJURE_API glyph_pool {
        private:
            struct state;
            std::unique_ptr<state> mState{};

        public:
            glyph_pool();
            explicit glyph_pool(const glyph_pool_desc &desc);
            ~glyph_pool();

            glyph_pool(const glyph_pool &) = delete;
            glyph_pool &operator=(const glyph_pool &) = delete;

            glyph_pool(glyph_pool &&) noexcept;
            glyph_pool &operator=(glyph_pool &&) noexcept;

        public:
            /// <summary>
            /// Starts a frame: waits for the prewarm jobs, clears the dirty list and the requests, packs the prewarmed
            /// glyphs, gives back pages past the budget that no text has needed for GLYPH_POOL_IDLE_FRAMES, picks up
            /// the installed rasteriser (unless the desc's installedRasteriser is false), and destroys the faces of
            /// payloads that only the pool still holds (every job has joined, so none still reads them).
            /// </summary>
            void begin_frame();

            /// <summary>
            /// Counts a page as drawn this frame, so that no glyph of the frame takes it: what a caller draws again
            /// without a lookup stays. A page not open yet changes nothing.
            /// </summary>
            void keep_page(u16 page) noexcept;

            /// <summary>
            /// Finds a glyph of 'family', queuing it when it is not cached; the pool keeps the family's payload alive
            /// while it holds a face or a request of it. 'key.family' must be family.identity() (asserted).
            /// </summary>
            [[nodiscard]] glyph_lookup lookup(const font_family &family, const glyph_key &key);

            /// <summary>
            /// For a last layout change after rasterisation, reuse this frame's pages without queuing, evicting or
            /// keeping anything. A missing size can use the nearest cached one (FALLBACK). With no image available
            /// the answer is REQUESTED with NO_GLYPH_REQUEST. Paint normally next frame for the exact size.
            /// </summary>
            [[nodiscard]] glyph_lookup cached(const glyph_key &key) const;

            /// <summary>
            /// Rasterises the requests queued since the frame started or the last rasterise() across 'jobs' (null: on
            /// this thread), each worker through its own rasteriser context, then packs them in request order on this
            /// thread, so a context that looks up after another context's rasterise() calls it again. Glyphs the
            /// rasteriser refuses become TOFU.
            /// </summary>
            void rasterise(core::jobs::job_system *jobs);

            /// <summary>
            /// Queues a glyph that text will probably need soon, in every subpixel phase the family draws it with at
            /// that size ('key.phase' is not read). A glyph the pool holds or that waits already is not queued again,
            /// and one of the tofu family or of a baked one never. A queued glyph does not keep the family's payload
            /// alive: it is forgotten with it.
            /// </summary>
            void prewarm(const font_family &family, const glyph_key &key);

            /// <summary>
            /// Queues the glyphs of the family's prewarm list (font_family::prewarm_characters(), regular face, at each
            /// of prewarm_sizes() times 'scale'), and those of every family of its chain from that family's own list.
            /// A family's list is read once at a scale, until forget_prewarms(): asking again does nothing.
            /// </summary>
            void prewarm_closure(const font_family &family, f32 scale);

            /// <summary>
            /// Forgets the glyphs that wait for prewarming and which lists were read, for instance because the scale
            /// they were queued at is gone. Glyphs already on a job are still packed.
            /// </summary>
            void forget_prewarms() noexcept;

            /// <summary>
            /// Starts rasterising queued glyphs on low-priority jobs (null, or no worker: on this thread, before it
            /// returns), as many as this frame's requests leave of the desc's rasterisePerFrame; the others wait for a
            /// later frame. Call it once a frame, after the last rasterise(); the next begin_frame() packs the glyphs.
            /// They take free room within the budget, and pages unused for GLYPH_POOL_IDLE_FRAMES. When there is
            /// neither, the glyphs still waiting are forgotten and each is rasterised when it is drawn. So is one the
            /// rasteriser refuses, which is reported then.
            /// </summary>
            void start_prewarm(core::jobs::job_system *jobs);

            /// <summary>
            /// The answer to a lookup that returned REQUESTED, once a rasterise() after it has run this frame: CACHED,
            /// EMPTY or TOFU, or REQUESTED when it was not rasterised. REQUESTED for NO_GLYPH_REQUEST.
            /// </summary>
            [[nodiscard]] glyph_lookup result(u32 request) const noexcept;

            /// <summary>
            /// The pages open now, at most GLYPH_POOL_MAX_GROWTH times the desc's page count. Only begin_frame() makes
            /// the number smaller, and a page keeps its number while it is open.
            /// </summary>
            [[nodiscard]] u32 page_count() const noexcept;

            /// <summary>
            /// A page's 8-bit coverage values, GLYPH_POOL_PAGE_SIZE squared, rows top first; empty past page_count().
            /// </summary>
            [[nodiscard]] std::span<const u8> page_pixels(u16 page) const noexcept;

            /// <summary>
            /// The pages begin_frame() and rasterise() changed this frame, in ascending order.
            /// </summary>
            [[nodiscard]] std::span<const u16> dirty_pages() const noexcept;

            /// <summary>
            /// Counts a run of a RASTER family that draws scaled, since no bucket of the family is within a quarter
            /// pixel of its size (glyph_atlas_size::miss), and outside a Distribution build warns once per family, face
            /// and bucket (RASTER_SCALE_MISS). The pool draws nothing for such a run: it keeps the count beside its
            /// own because it is the one text state every context shares.
            /// </summary>
            void report_scale_miss(
              const font_family &family,
              u16 bucketQuarterPx,
              f32 sizePx,
              font_face_style style = font_face_style::REGULAR
            );

            /// <summary>
            /// The counters: lookup() adds the budget fallbacks and the requests past the capacity, report_scale_miss()
            /// the scale misses, and begin_frame() and rasterise() the rest.
            /// </summary>
            [[nodiscard]] const glyph_pool_stats &stats() const noexcept;
    };
}
