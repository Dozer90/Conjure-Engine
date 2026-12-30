#include "conjure/text/glyph_pool.h"

#include "font_family_data.h"
#include "glyph_rasteriser.h"

#include "conjure/text/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The DYNAMIC glyph pool (glyph_pool.h). Glyphs live in entries found through a hash index by their key; a glyph
// requested this frame has a PENDING entry, so a second lookup of it finds the same request. Pages are packed in
// shelves (rows of glyphs of about one height) and evicted whole, least recently drawn first, so the packing depends
// only on the sequence of frames. Every rasteriser call runs in rasterise() or a prewarm job: the jobs write each
// request's image into their slot's scratch buffer, and the main thread packs the images after the join in request
// order. Prewarm jobs run while the main thread goes on, so their requests and slots are their own, and the main thread
// leaves both alone, and the rasteriser and the payloads with them, from start_prewarm() to the join in begin_frame().

namespace conjure::text {

    namespace {

        constexpr u16 GLYPH_POOL_NO_PAGE = 0xFFFF;
        constexpr u32 GLYPH_POOL_NO_ENTRY = 0xFFFFFFFFu;
        static_assert(GLYPH_POOL_MAX_PAGES * GLYPH_POOL_MAX_GROWTH < GLYPH_POOL_NO_PAGE);

        // An empty border around every glyph, so a linear sampler at a glyph's edge never reads its neighbour.
        constexpr u32 GLYPH_POOL_PADDING = 1;

        // Requests per job: enough work per range that FreeType reuses its size between glyphs of one run.
        constexpr usize GLYPH_POOL_REQUEST_GRAIN = 8;

        // The least glyphs of a prewarm job and the most jobs: each job has a context with faces of its own, and
        // nothing waits for them before the next frame.
        constexpr usize GLYPH_POOL_PREWARM_GRAIN = 32;
        constexpr usize GLYPH_POOL_PREWARM_JOBS = 4;

        enum class glyph_pool_entry_state : u8 {
            FREE,
            PENDING,
            CACHED,
            EMPTY,
            TOFU
        };

        enum class glyph_pool_outcome : u8 {
            NOT_RASTERISED,
            INK,
            EMPTY,
            REFUSED
        };

        struct glyph_pool_key_hash {
            [[nodiscard]] usize operator()(const glyph_key &key) const noexcept {
                const u64 packed = static_cast<u64>(key.sizeQuarterPx) | (static_cast<u64>(key.glyph) << 16)
                                   | (static_cast<u64>(key.outlineQuarterPx) << 32) | (static_cast<u64>(key.face) << 48)
                                   | (static_cast<u64>(key.phase) << 56);
                // combine() leaves the glyph out of the low bits, and MSVC's containers choose the bucket by those
                // alone: every glyph of a font and size would share one. A multiplication carries bits upwards only,
                // so the high half is folded down on both sides of it.
                u64 mixed = core::hash::combine(key.family, packed);
                mixed = (mixed ^ (mixed >> 32)) * 0x9E3779B97F4A7C15ull;
                return static_cast<usize>(mixed ^ (mixed >> 32));
            }
        };

        // A glyph's key without its size and phase: the cached sizes of one glyph share it (the budget fallback).
        [[nodiscard]] glyph_key glyph_pool_any_size(glyph_key key) noexcept {
            key.sizeQuarterPx = 0;
            key.phase = 0;
            return key;
        }
    }

    struct glyph_pool::state {
        struct entry {
            glyph_key key = {};
            glyph_placement placement = {};
            f32 scale = 1.0f;                           // CACHED: the key's size over the image's
            glyph_pool_entry_state status = glyph_pool_entry_state::FREE;
            u32 request = NO_GLYPH_REQUEST;             // PENDING: this frame's request
            u32 nextSameGlyph = GLYPH_POOL_NO_ENTRY;    // the next cached size of this glyph
            u32 nextFree = GLYPH_POOL_NO_ENTRY;
        };

        struct shelf {
            u16 y = 0;
            u16 height = 0;
            u16 x = 0;
        };

        struct page {
            std::vector<u8> pixels = {};
            std::vector<shelf> shelves = {};
            u32 nextShelfY = 0;
            u64 lastDrawnFrame = 0;
            u64 lastPrewarmedFrame = 0;                 // prewarmed glyphs were packed in it
            bool dirty = false;

            [[nodiscard]] u64 last_used_frame() const noexcept {
                return std::max(lastDrawnFrame, lastPrewarmedFrame);
            }
        };

        struct retained_payload {
            u64 identity = 0;
            std::shared_ptr<const detail::font_family_data> data = {};
        };

        struct request {
            u32 entryIndex = GLYPH_POOL_NO_ENTRY;
            glyph_key key = {};
            const detail::font_family_data *data = nullptr;
            font_hinting hinting = font_hinting::LIGHT;

            // Written by the thread that rasterises the request, read after the join.
            glyph_pool_outcome outcome = glyph_pool_outcome::NOT_RASTERISED;
            detail::glyph_image_info image = {};
            f32 scale = 1.0f;                           // the size asked for over the image's
            u32 workerIndex = 0;
            usize scratchOffset = 0;
            std::string refusal = {};

            glyph_lookup result = {};
        };

        struct cached_face {
            u64 identity = 0;
            u8 style = 0;
            std::unique_ptr<detail::glyph_face> face = {};      // null: the face could not be made
            std::string refusal = {};
        };

        // A bucket of a RASTER family's face that text was scaled from, and the warning said so.
        struct scale_miss {
            u64 family = 0;
            u16 bucketQuarterPx = 0;
            font_face_style style = font_face_style::REGULAR;

            [[nodiscard]] bool operator==(const scale_miss &) const noexcept = default;
        };

        // A family's prewarm list that was read at a scale.
        struct read_list {
            u64 family = 0;
            f32 scale = 0.0f;

            [[nodiscard]] bool operator==(const read_list &) const noexcept = default;
        };

        // One slot's rasteriser state. Faces are declared after the context, so they are destroyed before it.
        struct worker {
            std::unique_ptr<detail::glyph_rasteriser_context> context = {};
            std::string contextRefusal = {};
            bool contextFailed = false;                         // tried again at the next rasterise()
            std::vector<cached_face> faces = {};
            std::vector<u8> scratch = {};
        };

        // The payloads are declared before the workers, so every face is destroyed before the bytes it reads.
        glyph_pool_desc desc = {};
        std::shared_ptr<detail::glyph_rasteriser> rasteriser = {};
        std::vector<retained_payload> retained = {};
        std::vector<entry> entries = {};
        u32 firstFreeEntry = GLYPH_POOL_NO_ENTRY;
        std::unordered_map<glyph_key, u32, glyph_pool_key_hash> index = {};
        std::unordered_map<glyph_key, u32, glyph_pool_key_hash> sizes = {};
        std::vector<page> pages = {};
        std::vector<u16> dirty = {};
        std::vector<request> requests = {};
        std::vector<u32> order = {};
        std::vector<u64> refusedFamilies = {};
        std::vector<scale_miss> scaleMisses = {};
        glyph_pool_stats stats = {};
        u64 frame = 0;
        u64 lastPaintedFrame = 0;   // the last frame with a lookup: what it drew is what shows
        u32 packedRequests = 0;     // this frame's requests rasterise() has answered
        bool warnedOverBudget = false;
        bool warnedFull = false;
        bool warnedContext = false;
        std::vector<worker> workers = {};

        // The glyphs prewarm() queued, waiting from 'nextPrewarm' on, and the same as a set; then the ones the jobs
        // rasterise, each in the slot its 'workerIndex' names, until begin_frame() has packed them.
        std::vector<glyph_key> prewarmQueue = {};
        std::vector<read_list> readLists = {};          // the prewarm lists prewarm_closure() has read
        std::unordered_set<glyph_key, glyph_pool_key_hash> prewarmQueued = {};
        usize nextPrewarm = 0;
        std::vector<request> prewarming = {};
        std::vector<worker> prewarmWorkers = {};
        core::jobs::job_system *prewarmSystem = nullptr;
        core::jobs::job_handle prewarmJobs = {};

        explicit state(const glyph_pool_desc &poolDesc) :
            desc(poolDesc) {
            desc.pages = std::clamp<u32>(desc.pages, 1, GLYPH_POOL_MAX_PAGES);
            desc.rasterisePerFrame = std::max<u32>(desc.rasterisePerFrame, 1);
            desc.requestCapacity = std::max<u32>(desc.requestCapacity, 1);
            pages.reserve(desc.pages);
            requests.reserve(desc.requestCapacity);
            order.reserve(desc.requestCapacity);
        }

        ~state() {
            join_prewarm();
        }

        state(const state &) = delete;
        state &operator=(const state &) = delete;
        state(state &&) = delete;
        state &operator=(state &&) = delete;

        /*-------------------------------------------------------------------*/
        // Entries

        [[nodiscard]] u32 allocate_entry() {
            if (firstFreeEntry != GLYPH_POOL_NO_ENTRY) {
                const u32 entryIndex = firstFreeEntry;
                firstFreeEntry = entries[entryIndex].nextFree;
                entries[entryIndex] = {};
                return entryIndex;
            }
            entries.emplace_back();
            return static_cast<u32>(entries.size() - 1);
        }

        void free_entry(u32 entryIndex) {
            entry &freed = entries[entryIndex];
            if (freed.status == glyph_pool_entry_state::CACHED) {
                unlink_size(entryIndex);
                --stats.glyphsCached;
            }
            index.erase(freed.key);
            freed = {};
            freed.nextFree = firstFreeEntry;
            firstFreeEntry = entryIndex;
        }

        void link_size(u32 entryIndex) {
            const glyph_key anySize = glyph_pool_any_size(entries[entryIndex].key);
            const auto [found, inserted] = sizes.try_emplace(anySize, entryIndex);
            if (!inserted) {
                entries[entryIndex].nextSameGlyph = found->second;
                found->second = entryIndex;
            }
        }

        void unlink_size(u32 entryIndex) {
            const auto found = sizes.find(glyph_pool_any_size(entries[entryIndex].key));
            if (found == sizes.end()) {
                return;
            }
            const u32 next = entries[entryIndex].nextSameGlyph;
            if (found->second == entryIndex) {
                if (next == GLYPH_POOL_NO_ENTRY) {
                    sizes.erase(found);
                } else {
                    found->second = next;
                }
                return;
            }
            for (u32 previous = found->second; previous != GLYPH_POOL_NO_ENTRY;) {
                if (entries[previous].nextSameGlyph == entryIndex) {
                    entries[previous].nextSameGlyph = next;
                    return;
                }
                previous = entries[previous].nextSameGlyph;
            }
        }

        // The cached size of the key's glyph nearest to the key's size (the larger of two equally near), or none.
        [[nodiscard]] u32 nearest_size(const glyph_key &key) const {
            const auto found = sizes.find(glyph_pool_any_size(key));
            if (found == sizes.end()) {
                return GLYPH_POOL_NO_ENTRY;
            }
            u32 best = GLYPH_POOL_NO_ENTRY;
            i32 bestDistance = 0;
            for (u32 candidate = found->second; candidate != GLYPH_POOL_NO_ENTRY;) {
                const entry &cached = entries[candidate];
                const i32 distance = std::abs(
                  static_cast<i32>(cached.key.sizeQuarterPx) - static_cast<i32>(key.sizeQuarterPx)
                );
                const bool nearer = best == GLYPH_POOL_NO_ENTRY || distance < bestDistance
                                    || (distance == bestDistance
                                        && cached.key.sizeQuarterPx > entries[best].key.sizeQuarterPx);
                if (nearer) {
                    best = candidate;
                    bestDistance = distance;
                }
                candidate = cached.nextSameGlyph;
            }
            return best;
        }

        [[nodiscard]] glyph_lookup fallback(const glyph_key &key) const {
            const u32 nearest = nearest_size(key);
            if (nearest == GLYPH_POOL_NO_ENTRY) {
                return {};
            }
            const entry &held = entries[nearest];
            const f32 ratio = static_cast<f32>(key.sizeQuarterPx) / static_cast<f32>(held.key.sizeQuarterPx);
            return {
              .status = glyph_lookup_status::FALLBACK, .placement = held.placement, .scale = ratio * held.scale,
            };
        }

        // Frees the EMPTY and TOFU entries 'pick' chooses. CACHED ones stay to age out with their page.
        template <typename Pick>
        void free_answers(Pick pick) {
            for (u32 entryIndex = 0; entryIndex < entries.size(); ++entryIndex) {
                const entry &held = entries[entryIndex];
                const bool answer =
                  held.status == glyph_pool_entry_state::EMPTY || held.status == glyph_pool_entry_state::TOFU;
                if (answer && pick(held)) {
                    free_entry(entryIndex);
                }
            }
        }

        void retain(const font_family &family) {
            const u64 identity = family.identity();
            for (const retained_payload &held : retained) {
                if (held.identity == identity) {
                    return;
                }
            }
            retained.push_back({identity, family.data()});
        }

        /*-------------------------------------------------------------------*/
        // Faces

        void release_faces(u64 identity) {
            for (std::vector<worker> *slots : {&workers, &prewarmWorkers}) {
                for (worker &thread : *slots) {
                    std::erase_if(thread.faces, [identity](const cached_face &face) {
                        return face.identity == identity;
                    });
                }
            }
        }

        // Destroys the faces of every payload nothing outside the pool holds any more, then drops the payload and its
        // answers: its identity is never looked up again. No job runs here: the previous frame's rasterise() joined
        // before it returned, and begin_frame() has joined the prewarm jobs.
        void release_unused_payloads() {
            for (usize held = retained.size(); held > 0; --held) {
                retained_payload &payload = retained[held - 1];
                if (payload.data.use_count() > 1) {
                    continue;
                }
                const u64 identity = payload.identity;
                release_faces(identity);
                free_answers([identity](const entry &answered) {
                    return answered.key.family == identity;
                });
                std::erase(refusedFamilies, identity);
                retained.erase(retained.begin() + static_cast<std::ptrdiff_t>(held - 1));
            }
            // A family of which nothing was kept may be gone too, and reading its list again costs little.
            std::erase_if(readLists, [this](const read_list &read) {
                return std::ranges::find(retained, read.family, &retained_payload::identity) == retained.end();
            });
        }

        /*-------------------------------------------------------------------*/
        // Rasterising (on the jobs)

        // The slot caches a face of a payload on its first use. A refused face stays null.
        [[nodiscard]] cached_face &face_of(worker &thread, const request &asked) {
            for (cached_face &cached : thread.faces) {
                if (cached.identity == asked.key.family && cached.style == asked.key.face) {
                    return cached;
                }
            }

            cached_face made = {};
            made.identity = asked.key.family;
            made.style = asked.key.face;
            core::result<std::unique_ptr<detail::glyph_face>> created =
              thread.context->create_face(asked.data->face(static_cast<font_face_style>(asked.key.face)).program);
            if (created.has_value()) {
                made.face = std::move(created).value();
            } else {
                made.refusal = created.get_error().message();
            }
            thread.faces.push_back(std::move(made));
            return thread.faces.back();
        }

        void rasterise_request(worker &thread, request &asked) {
            if (thread.context == nullptr && !thread.contextFailed) {
                core::result<std::unique_ptr<detail::glyph_rasteriser_context>> context = rasteriser->create_context();
                if (context.has_value()) {
                    thread.context = std::move(context).value();
                } else {
                    thread.contextFailed = true;
                    thread.contextRefusal = context.get_error().message();
                }
            }
            if (thread.context == nullptr) {
                // Allow a retry instead of caching TOFU. A later batch may send the glyph to a different slot.
                asked.outcome = glyph_pool_outcome::NOT_RASTERISED;
                asked.refusal = thread.contextRefusal;
                return;
            }

            const cached_face &made = face_of(thread, asked);
            if (made.face == nullptr) {
                asked.outcome = glyph_pool_outcome::REFUSED;
                asked.refusal = made.refusal;
                return;
            }
            detail::glyph_face *face = made.face.get();

            detail::glyph_raster_request raster = {};
            raster.glyph = asked.key.glyph;
            raster.sizePx = static_cast<f32>(asked.key.sizeQuarterPx) * 0.25f;
            raster.offsetX = static_cast<f32>(asked.key.phase) / static_cast<f32>(GLYPH_SUBPIXEL_PHASES);
            raster.hinting = asked.hinting;

            core::result<detail::glyph_image_info> measured = face->measure(raster);
            if (!measured.has_value()) {
                asked.outcome = glyph_pool_outcome::REFUSED;
                asked.refusal = measured.get_error().message();
                return;
            }
            // An image larger than a page is drawn at the size at which it fills one, and scaled up. An image does not
            // grow quite evenly with its size, so the size found is measured again.
            constexpr u32 LARGEST = GLYPH_POOL_PAGE_SIZE - 2 * GLYPH_POOL_PADDING;
            u32 quarters = asked.key.sizeQuarterPx;
            u32 longest = std::max<u32>(measured.value().width, measured.value().height);
            while (longest > LARGEST && quarters > 1) {
                quarters = std::clamp(quarters * LARGEST / longest, 1u, quarters - 1);
                raster.sizePx = static_cast<f32>(quarters) * 0.25f;
                measured = face->measure(raster);
                if (!measured.has_value()) {
                    asked.outcome = glyph_pool_outcome::REFUSED;
                    asked.refusal = measured.get_error().message();
                    return;
                }
                longest = std::max<u32>(measured.value().width, measured.value().height);
            }
            const detail::glyph_image_info image = measured.value();
            if (image.width == 0 || image.height == 0) {
                asked.outcome = glyph_pool_outcome::EMPTY;
                return;
            }
            if (longest > LARGEST) {
                asked.outcome = glyph_pool_outcome::REFUSED;
                asked.refusal = std::format("its {}x{} image does not fit a pool page", image.width, image.height);
                return;
            }
            asked.scale = static_cast<f32>(asked.key.sizeQuarterPx) / static_cast<f32>(quarters);

            const usize offset = thread.scratch.size();
            const usize byteCount = static_cast<usize>(image.width) * image.height;
            thread.scratch.resize(offset + byteCount);
            const std::span<u8> pixels(thread.scratch.data() + offset, byteCount);
            core::result<void> rendered = face->render(raster, pixels);
            if (!rendered.has_value()) {
                thread.scratch.resize(offset);
                asked.outcome = glyph_pool_outcome::REFUSED;
                asked.refusal = rendered.get_error().message();
                return;
            }
            asked.outcome = glyph_pool_outcome::INK;
            asked.image = image;
            asked.scratchOffset = offset;
        }

        // The job system reserves a slot for each participant. The scratch remains valid through pack().
        void rasterise_range(usize begin, usize end, u32 slot) {
            CONJURE_ASSERT(slot < workers.size(), "a glyph pool worker slot is out of range");
            worker &thread = workers[slot];
            for (usize position = begin; position < end; ++position) {
                request &asked = requests[order[position]];
                asked.workerIndex = slot;
                rasterise_request(thread, asked);
            }
        }

        /*-------------------------------------------------------------------*/
        // Packing (main thread)

        void mark_dirty(u16 pageIndex) {
            page &changed = pages[pageIndex];
            if (!changed.dirty) {
                changed.dirty = true;
                dirty.push_back(pageIndex);
            }
        }

        // A page does not count as drawn for a prewarmed glyph, so it can still be evicted this frame.
        [[nodiscard]] bool place_in(
          u16 pageIndex,
          u32 cellWidth,
          u32 cellHeight,
          bool prewarmed,
          glyph_placement &placement
        ) {
            page &target = pages[pageIndex];

            // A shelf takes cells up to a quarter (plus two pixels) shorter than itself, so small glyphs do not fill
            // tall shelves.
            shelf *chosen = nullptr;
            for (shelf &row : target.shelves) {
                const bool fitsHeight = row.height >= cellHeight && row.height <= cellHeight + cellHeight / 4 + 2;
                if (fitsHeight && row.x + cellWidth <= GLYPH_POOL_PAGE_SIZE) {
                    chosen = &row;
                    break;
                }
            }
            if (chosen == nullptr) {
                if (target.nextShelfY + cellHeight > GLYPH_POOL_PAGE_SIZE) {
                    return false;
                }
                target.shelves.push_back({static_cast<u16>(target.nextShelfY), static_cast<u16>(cellHeight), 0});
                target.nextShelfY += cellHeight;
                chosen = &target.shelves.back();
            }

            placement.page = pageIndex;
            placement.x = static_cast<u16>(chosen->x + GLYPH_POOL_PADDING);
            placement.y = static_cast<u16>(chosen->y + GLYPH_POOL_PADDING);
            chosen->x = static_cast<u16>(chosen->x + cellWidth);
            (prewarmed ? target.lastPrewarmedFrame : target.lastDrawnFrame) = frame;
            mark_dirty(pageIndex);
            return true;
        }

        void open_page() {
            page opened = {};
            opened.pixels.assign(static_cast<usize>(GLYPH_POOL_PAGE_SIZE) * GLYPH_POOL_PAGE_SIZE, 0);
            pages.push_back(std::move(opened));
            stats.pagesUsed = static_cast<u32>(pages.size());
        }

        void free_glyphs_of(u16 pageIndex) {
            for (u32 entryIndex = 0; entryIndex < entries.size(); ++entryIndex) {
                const entry &held = entries[entryIndex];
                if (held.status == glyph_pool_entry_state::CACHED && held.placement.page == pageIndex) {
                    free_entry(entryIndex);
                }
            }
            ++stats.pageEvictions;
        }

        void evict(u16 pageIndex) {
            free_glyphs_of(pageIndex);
            page &cleared = pages[pageIndex];
            std::fill(cleared.pixels.begin(), cleared.pixels.end(), u8{0});
            cleared.shelves.clear();
            cleared.nextShelfY = 0;
            mark_dirty(pageIndex);
        }

        // The first lookup of a frame starts a paint. What the last one drew has been showing until now.
        void note_lookup() noexcept {
            if (lastPaintedFrame == frame) {
                return;
            }
            for (page &held : pages) {
                if (held.lastDrawnFrame != 0 && held.lastDrawnFrame == lastPaintedFrame) {
                    held.lastDrawnFrame = frame - 1;
                }
            }
            lastPaintedFrame = frame;
        }

        // True when nothing that shows is drawn from the page and nothing has been for GLYPH_POOL_IDLE_FRAMES. An
        // unchanged screen is not painted again, so the pages of the last painted frame are in use however long ago
        // that was.
        [[nodiscard]] bool idle(const page &held) const noexcept {
            return held.lastDrawnFrame != lastPaintedFrame && frame - held.last_used_frame() >= GLYPH_POOL_IDLE_FRAMES;
        }

        // The least recently used page of [first, last) not drawn this frame (the lowest of equals), or none; for a
        // prewarmed glyph only an idle one.
        [[nodiscard]] u16 victim_in(usize first, usize last, bool prewarmed) const noexcept {
            u16 victim = GLYPH_POOL_NO_PAGE;
            for (usize pageIndex = first; pageIndex < last; ++pageIndex) {
                const page &held = pages[pageIndex];
                if (held.lastDrawnFrame >= frame || (prewarmed && !idle(held))) {
                    continue;
                }
                if (victim == GLYPH_POOL_NO_PAGE || held.last_used_frame() < pages[victim].last_used_frame()) {
                    victim = static_cast<u16>(pageIndex);
                }
            }
            return victim;
        }

        // Finds room in the pages of the budget: an open one, a new one, then the one victim_in() names, which is
        // cleared. When each of them holds a glyph drawn this frame, a glyph of the frame does the same past the
        // budget, clearing a page before it opens one; so the extra pages fall out of use as soon as the budget holds
        // the text again. False when there is no room.
        [[nodiscard]] bool place(const detail::glyph_image_info &image, bool prewarmed, glyph_placement &placement) {
            const u32 cellWidth = image.width + 2 * GLYPH_POOL_PADDING;
            const u32 cellHeight = image.height + 2 * GLYPH_POOL_PADDING;
            const auto placed = [&](usize pageIndex) {
                return place_in(static_cast<u16>(pageIndex), cellWidth, cellHeight, prewarmed, placement);
            };
            const usize budget = desc.pages;
            for (usize pageIndex = 0; pageIndex < std::min(pages.size(), budget); ++pageIndex) {
                if (placed(pageIndex)) {
                    return true;
                }
            }
            if (pages.size() < budget) {
                open_page();
                return placed(pages.size() - 1);
            }
            u16 victim = victim_in(0, budget, prewarmed);
            if (victim == GLYPH_POOL_NO_PAGE) {
                if (prewarmed) {
                    return false;
                }
                for (usize pageIndex = budget; pageIndex < pages.size(); ++pageIndex) {
                    if (placed(pageIndex)) {
                        return true;
                    }
                }
                victim = victim_in(budget, pages.size(), prewarmed);
            }
            if (victim != GLYPH_POOL_NO_PAGE) {
                evict(victim);
                return placed(victim);
            }
            if (pages.size() >= budget * GLYPH_POOL_MAX_GROWTH) {
                return false;
            }
            report_over_budget();
            open_page();
            return placed(pages.size() - 1);
        }

        // Gives back idle pages past the budget, the last one first, so that the others keep their numbers.
        void release_extra_pages() {
            while (pages.size() > desc.pages && idle(pages.back())) {
                free_glyphs_of(static_cast<u16>(pages.size() - 1));
                pages.pop_back();
                stats.pagesUsed = static_cast<u32>(pages.size());
            }
        }

        void copy_image(const worker &thread, const request &packed, const glyph_placement &placement) {
            const u8 *source = thread.scratch.data() + packed.scratchOffset;
            std::vector<u8> &pixels = pages[placement.page].pixels;
            for (u32 row = 0; row < placement.height; ++row) {
                const usize target = (static_cast<usize>(placement.y) + row) * GLYPH_POOL_PAGE_SIZE + placement.x;
                const u8 *sourceRow = source + static_cast<usize>(row) * placement.width;
                std::memcpy(pixels.data() + target, sourceRow, placement.width);
            }
        }

        void report_refusal(const request &refused) {
            const u64 family = refused.key.family;
            if (std::find(refusedFamilies.begin(), refusedFamilies.end(), family) != refusedFamilies.end()) {
                return;
            }
            refusedFamilies.push_back(family);
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "glyph {} of font {} at {} px draws as a missing-glyph box, and so does any other glyph of that font the "
              "rasteriser refuses: {}",
              refused.key.glyph,
              refused.data->head.familyName,
              static_cast<f32>(refused.key.sizeQuarterPx) * 0.25f,
              refused.refusal
            );
        }

        void report_over_budget() {
            if (warnedOverBudget) {
                return;
            }
            warnedOverBudget = true;
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "TEXT_POOL_OVER_BUDGET: the text of one frame needs more than the glyph pool's {} pages, so the pool "
              "grows, to {} pages at most, until that text is gone; raise ui.text.dynamic_pool_pages",
              desc.pages,
              desc.pages * GLYPH_POOL_MAX_GROWTH
            );
        }

        void report_full() {
            if (warnedFull) {
                return;
            }
            warnedFull = true;
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "each of the {} pages the glyph pool can grow to holds a glyph drawn this frame: glyphs that find no "
              "room draw as missing-glyph boxes; raise ui.text.dynamic_pool_pages",
              desc.pages * GLYPH_POOL_MAX_GROWTH
            );
        }

        // Every request in the batch gets an outcome unless its slot has no context.
        void report_no_context(const request &unanswered) {
            if (warnedContext) {
                return;
            }
            warnedContext = true;
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "a glyph rasteriser context could not be made, so some glyphs draw a frame late or not at all: {}",
              unanswered.refusal
            );
        }

        // Copies a request's image from its slot into a page and makes its entry CACHED there. False when there is no
        // room for it.
        [[nodiscard]] bool keep_image(
          u32 entryIndex,
          const worker &thread,
          const request &packed,
          bool prewarmed,
          glyph_placement &placement
        ) {
            placement.width = packed.image.width;
            placement.height = packed.image.height;
            placement.bearingX = packed.image.bearingX;
            placement.bearingY = packed.image.bearingY;
            if (!place(packed.image, prewarmed, placement)) {
                return false;
            }
            copy_image(thread, packed, placement);
            entry &kept = entries[entryIndex];
            kept.status = glyph_pool_entry_state::CACHED;
            kept.request = NO_GLYPH_REQUEST;
            kept.placement = placement;
            kept.scale = packed.scale;
            link_size(entryIndex);
            ++stats.glyphsCached;
            return true;
        }

        void pack(u32 firstRequest) {
            for (usize requestIndex = firstRequest; requestIndex < requests.size(); ++requestIndex) {
                request &packed = requests[requestIndex];
                entry &target = entries[packed.entryIndex];
                switch (packed.outcome) {
                    case glyph_pool_outcome::NOT_RASTERISED:
                        free_entry(packed.entryIndex);
                        ++stats.unansweredRequests;
                        packed.result = {};
                        report_no_context(packed);
                        break;
                    case glyph_pool_outcome::REFUSED:
                        target.status = glyph_pool_entry_state::TOFU;
                        target.request = NO_GLYPH_REQUEST;
                        packed.result = {.status = glyph_lookup_status::TOFU};
                        report_refusal(packed);
                        break;
                    case glyph_pool_outcome::EMPTY:
                        target.status = glyph_pool_entry_state::EMPTY;
                        target.request = NO_GLYPH_REQUEST;
                        packed.result = {.status = glyph_lookup_status::EMPTY};
                        ++stats.glyphsRasterised;
                        break;
                    case glyph_pool_outcome::INK: {
                        ++stats.glyphsRasterised;
                        glyph_placement placement = {};
                        if (!keep_image(packed.entryIndex, workers[packed.workerIndex], packed, false, placement)) {
                            free_entry(packed.entryIndex);
                            ++stats.fullPoolTofu;
                            packed.result = {.status = glyph_lookup_status::TOFU};
                            report_full();
                            break;
                        }
                        packed.result = {
                          .status = glyph_lookup_status::CACHED,
                          .placement = placement,
                          .scale = packed.scale,
                        };
                        break;
                    }
                }
            }
            std::sort(dirty.begin(), dirty.end());
        }

        /*-------------------------------------------------------------------*/
        // Prewarming

        // The system is asked only while a job is unfinished: one that has stopped ran every job, and may be gone.
        // wait() would run every job of a higher priority first, such as asset loads, in the middle of the frame;
        // wait_until() runs only these.
        void join_prewarm() {
            while (!prewarmJobs.is_complete()) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(1);
                static_cast<void>(prewarmSystem->wait_until(prewarmJobs, deadline));
            }
            prewarmJobs.reset();
            prewarmSystem = nullptr;
        }

        void forget_queued_prewarms() noexcept {
            prewarmQueue.clear();
            prewarmQueued.clear();
            nextPrewarm = 0;
        }

        [[nodiscard]] bool prewarm_queue_full() const noexcept {
            return prewarmQueue.size() - nextPrewarm >= GLYPH_POOL_PREWARM_QUEUE;
        }

        // Queues a glyph in each phase it is drawn in, without those the pool holds or that wait, while there is room.
        void queue_prewarm(const font_family &family, const glyph_key &key) {
            const bool subpixel = static_cast<u32>(key.sizeQuarterPx) < family.subpixel_below_px() * 4;
            glyph_key wanted = key;
            for (u32 phase = 0; phase < (subpixel ? GLYPH_SUBPIXEL_PHASES : 1) && !prewarm_queue_full(); ++phase) {
                wanted.phase = static_cast<u8>(phase);
                if (!index.contains(wanted) && prewarmQueued.insert(wanted).second) {
                    prewarmQueue.push_back(wanted);
                    retain(family);
                }
            }
        }

        // Moves up to 'count' glyphs from the queue to 'prewarming', without those the pool holds by now and those
        // whose payload is gone.
        void take_prewarms(usize count) {
            while (nextPrewarm < prewarmQueue.size() && prewarming.size() < count) {
                const glyph_key key = prewarmQueue[nextPrewarm];
                ++nextPrewarm;
                prewarmQueued.erase(key);
                const auto held = std::ranges::find(retained, key.family, &retained_payload::identity);
                if (held == retained.end() || index.contains(key)) {
                    continue;
                }
                request &asked = prewarming.emplace_back();
                asked.key = key;
                asked.data = held->data.get();
                asked.hinting = held->data->head.hinting;
            }
            if (nextPrewarm == prewarmQueue.size()) {
                forget_queued_prewarms();
            } else if (nextPrewarm >= prewarmQueue.size() / 2) {
                // The taken half goes at once, so a queue that never empties does not grow without end.
                prewarmQueue.erase(
                  prewarmQueue.begin(),
                  prewarmQueue.begin() + static_cast<std::ptrdiff_t>(nextPrewarm)
                );
                nextPrewarm = 0;
            }
        }

        // One job: a part of 'prewarming', in a slot no other job has.
        void prewarm_range(usize begin, usize end, u32 slot) {
            for (usize position = begin; position < end; ++position) {
                prewarming[position].workerIndex = slot;
                rasterise_request(prewarmWorkers[slot], prewarming[position]);
            }
        }

        // Packs what the joined jobs drew. A glyph that a frame asked for meanwhile is there already. One that was not
        // drawn (refused, or no context) stays unknown, so the frame that needs it asks again and reports it.
        void pack_prewarmed() {
            for (const request &made : prewarming) {
                const bool drawn = made.outcome == glyph_pool_outcome::INK || made.outcome == glyph_pool_outcome::EMPTY;
                if (!drawn || index.contains(made.key)) {
                    continue;
                }
                const u32 entryIndex = allocate_entry();
                entries[entryIndex].key = made.key;
                entries[entryIndex].status = glyph_pool_entry_state::EMPTY;
                index.emplace(made.key, entryIndex);
                glyph_placement placement = {};
                if (made.outcome == glyph_pool_outcome::INK &&
                    !keep_image(entryIndex, prewarmWorkers[made.workerIndex], made, true, placement)) {
                    free_entry(entryIndex);
                    forget_queued_prewarms();
                    break;
                }
                ++stats.glyphsRasterised;
                ++stats.glyphsPrewarmed;
            }
            prewarming.clear();
            std::sort(dirty.begin(), dirty.end());
        }
    };

    /*=======================================================================*/
    // Constructors and destructors

    glyph_pool::glyph_pool() :
        glyph_pool(glyph_pool_desc{}) {}

    glyph_pool::glyph_pool(const glyph_pool_desc &desc) :
        mState(std::make_unique<state>(desc)) {}

    glyph_pool::~glyph_pool() = default;

    glyph_pool::glyph_pool(glyph_pool &&) noexcept = default;

    glyph_pool &glyph_pool::operator=(glyph_pool &&) noexcept = default;

    /*=======================================================================*/
    // Public methods

    void glyph_pool::begin_frame() {
        state &pool = *mState;
        pool.join_prewarm();
        ++pool.frame;
        for (const u16 pageIndex : pool.dirty) {
            pool.pages[pageIndex].dirty = false;
        }
        pool.dirty.clear();

        // Requests queued after the frame's last rasterise() are still pending: they are asked again.
        for (usize unanswered = pool.packedRequests; unanswered < pool.requests.size(); ++unanswered) {
            pool.free_entry(pool.requests[unanswered].entryIndex);
        }
        pool.requests.clear();
        pool.packedRequests = 0;
        pool.pack_prewarmed();
        pool.release_extra_pages();

        // A new rasteriser may draw what the old one refused. A pool whose owner does not hold the rasteriser's library
        // never takes it: the holder's stop unloads that library while this pool may still run.
        std::shared_ptr<detail::glyph_rasteriser> installed =
          pool.desc.installedRasteriser ? detail::installed_glyph_rasteriser() : nullptr;
        if (installed != pool.rasteriser) {
            pool.workers.clear();
            pool.prewarmWorkers.clear();
            pool.rasteriser = std::move(installed);
            pool.free_answers([](const state::entry &answered) {
                return answered.status == glyph_pool_entry_state::TOFU;
            });
            pool.refusedFamilies.clear();
            pool.readLists.clear();
        }
        pool.release_unused_payloads();
    }

    void glyph_pool::keep_page(u16 page) noexcept {
        state &pool = *mState;
        if (page < pool.pages.size()) {
            pool.pages[page].lastDrawnFrame = pool.frame;
        }
    }

    glyph_lookup glyph_pool::lookup(const font_family &family, const glyph_key &key) {
        state &pool = *mState;
        CONJURE_ASSERT(key.family == family.identity(), "a glyph key names another family than the one looked up");
        CONJURE_ASSERT(key.sizeQuarterPx > 0, "a glyph is looked up at size 0");
        CONJURE_ASSERT(key.phase < GLYPH_SUBPIXEL_PHASES, "a glyph's subpixel phase is out of range");
        CONJURE_ASSERT(key.outlineQuarterPx == 0, "this build draws no glyph outlines");
        CONJURE_ASSERT(key.face < static_cast<u8>(font_face_style::COUNT), "a glyph's face is out of range");
        pool.note_lookup();

        if (family.is_tofu() || family.font_program(static_cast<font_face_style>(key.face)).empty()) {
            return {.status = glyph_lookup_status::TOFU};
        }

        glyph_key normal = key;
        if (static_cast<u32>(normal.sizeQuarterPx) >= family.subpixel_below_px() * 4) {
            normal.phase = 0;
        }

        const auto found = pool.index.find(normal);
        if (found != pool.index.end()) {
            const state::entry &known = pool.entries[found->second];
            switch (known.status) {
                case glyph_pool_entry_state::CACHED:
                    pool.pages[known.placement.page].lastDrawnFrame = pool.frame;
                    return {
                      .status = glyph_lookup_status::CACHED,
                      .placement = known.placement,
                      .scale = known.scale,
                    };
                case glyph_pool_entry_state::EMPTY:
                    return {.status = glyph_lookup_status::EMPTY};
                case glyph_pool_entry_state::TOFU:
                    return {.status = glyph_lookup_status::TOFU};
                case glyph_pool_entry_state::PENDING:
                    return {.status = glyph_lookup_status::REQUESTED, .request = known.request};
                case glyph_pool_entry_state::FREE:
                    break;
            }
            return {};
        }

        if (pool.rasteriser == nullptr) {
            return {};
        }

        if (pool.requests.size() >= pool.desc.rasterisePerFrame) {
            const auto answer = pool.fallback(normal);
            if (answer.status == glyph_lookup_status::FALLBACK) {
                pool.pages[answer.placement.page].lastDrawnFrame = pool.frame;
                ++pool.stats.budgetFallbacks;
                return answer;
            }
        }
        if (pool.requests.size() >= pool.desc.requestCapacity) {
            ++pool.stats.unansweredRequests;
            return {};
        }

        pool.retain(family);
        const u32 entryIndex = pool.allocate_entry();
        state::entry &queued = pool.entries[entryIndex];
        queued.key = normal;
        const u32 requestIndex = static_cast<u32>(pool.requests.size());
        queued.status = glyph_pool_entry_state::PENDING;
        queued.request = requestIndex;
        pool.index.emplace(normal, entryIndex);

        state::request &asked = pool.requests.emplace_back();
        asked.entryIndex = entryIndex;
        asked.key = normal;
        asked.data = family.data().get();
        asked.hinting = family.hinting();
        return {.status = glyph_lookup_status::REQUESTED, .request = requestIndex};
    }

    glyph_lookup glyph_pool::cached(const glyph_key &key) const {
        const state &pool = *mState;
        const auto found = pool.index.find(key);
        if (found != pool.index.end()) {
            const state::entry &held = pool.entries[found->second];
            if (held.status == glyph_pool_entry_state::CACHED) {
                return {.status = glyph_lookup_status::CACHED, .placement = held.placement, .scale = held.scale};
            }
            if (held.status == glyph_pool_entry_state::EMPTY) {
                return {.status = glyph_lookup_status::EMPTY};
            }
            if (held.status == glyph_pool_entry_state::TOFU) {
                return {.status = glyph_lookup_status::TOFU};
            }
        }
        return pool.fallback(key);
    }

    void glyph_pool::rasterise(core::jobs::job_system *jobs) {
        state &pool = *mState;
        const u32 firstRequest = pool.packedRequests;
        if (firstRequest == pool.requests.size()) {
            return;
        }

        const usize count = pool.requests.size() - firstRequest;
        const u32 slots = jobs != nullptr ? jobs->parallel_slot_count(count, GLYPH_POOL_REQUEST_GRAIN) : 1;
        if (pool.workers.size() < slots) {
            pool.workers.resize(slots);
        }
        for (state::worker &thread : std::span(pool.workers).first(slots)) {
            thread.scratch.clear();
            thread.contextFailed = false;
        }

        // Each range then works through one font and size at a time; the packing below keeps request order.
        pool.order.resize(count);
        std::iota(pool.order.begin(), pool.order.end(), firstRequest);
        std::sort(pool.order.begin(), pool.order.end(), [&pool](u32 left, u32 right) {
            const glyph_key &a = pool.requests[left].key;
            const glyph_key &b = pool.requests[right].key;
            return std::tie(a.family, a.face, a.sizeQuarterPx, a.glyph, a.phase)
                   < std::tie(b.family, b.face, b.sizeQuarterPx, b.glyph, b.phase);
        });

        state *rasterising = &pool;
        if (jobs != nullptr) {
            const auto range = [rasterising](usize begin, usize end, u32 slot) {
                rasterising->rasterise_range(begin, end, slot);
            };
            jobs->parallel_for_slots(count, GLYPH_POOL_REQUEST_GRAIN, std::cref(range));
        } else {
            rasterising->rasterise_range(0, pool.order.size(), 0);
        }

        pool.pack(firstRequest);
        pool.packedRequests = static_cast<u32>(pool.requests.size());
    }

    void glyph_pool::prewarm(const font_family &family, const glyph_key &key) {
        state &pool = *mState;
        CONJURE_ASSERT(key.family == family.identity(), "a glyph key names another family than the one prewarmed");
        CONJURE_ASSERT(key.sizeQuarterPx > 0, "a glyph is prewarmed at size 0");
        CONJURE_ASSERT(key.outlineQuarterPx == 0, "this build draws no glyph outlines");
        CONJURE_ASSERT(key.face < static_cast<u8>(font_face_style::COUNT), "a prewarmed glyph's face is out of range");
        if (family.is_tofu() || family.font_program(static_cast<font_face_style>(key.face)).empty()) {
            return;
        }
        pool.queue_prewarm(family, key);
    }

    void glyph_pool::prewarm_closure(const font_family &family, f32 scale) {
        state &pool = *mState;
        // Many characters may draw one glyph, so the queue alone does not bound the walk.
        u32 charactersLeft = GLYPH_POOL_PREWARM_QUEUE;
        for (usize member = 0; member < family.chain_size(); ++member) {
            const font_family &from = family.chain_family(member);
            const state::read_list list = {.family = from.identity(), .scale = scale};
            if (from.prewarm_sizes().empty() || std::ranges::find(pool.readLists, list) != pool.readLists.end()) {
                continue;
            }
            pool.readLists.push_back(list);
            for (const f32 sizePx : from.prewarm_sizes()) {
                const f32 quarters = std::round(sizePx * scale * 4.0f);
                if (!(quarters >= 1.0f && quarters <= static_cast<f32>(detail::FONT_ATLAS_MAX_BUCKET_QUARTER_PX))) {
                    continue;
                }
                glyph_key key = {.family = from.identity(), .sizeQuarterPx = static_cast<u16>(quarters)};
                for (const char32_t character : from.prewarm_characters()) {
                    if (charactersLeft == 0 || pool.prewarm_queue_full()) {
                        return;
                    }
                    --charactersLeft;
                    key.glyph = from.glyph_for(character);
                    if (key.glyph != 0) {
                        prewarm(from, key);
                    }
                }
            }
        }
    }

    void glyph_pool::forget_prewarms() noexcept {
        mState->forget_queued_prewarms();
        mState->readLists.clear();
    }

    void glyph_pool::start_prewarm(core::jobs::job_system *jobs) {
        state &pool = *mState;
        if (pool.nextPrewarm == pool.prewarmQueue.size() || !pool.prewarming.empty()) {
            return;
        }
        if (pool.rasteriser == nullptr) {
            forget_prewarms();
            return;
        }
        if (pool.requests.size() >= pool.desc.rasterisePerFrame) {
            return;
        }
        pool.take_prewarms(pool.desc.rasterisePerFrame - pool.requests.size());
        const usize count = pool.prewarming.size();
        if (count == 0) {
            return;
        }

        const usize workerCount = jobs != nullptr ? jobs->worker_count() : 0;
        const usize wanted = (count + GLYPH_POOL_PREWARM_GRAIN - 1) / GLYPH_POOL_PREWARM_GRAIN;
        const usize slots = std::min(wanted, std::clamp<usize>(workerCount, 1, GLYPH_POOL_PREWARM_JOBS));
        if (pool.prewarmWorkers.size() < slots) {
            pool.prewarmWorkers.resize(slots);
        }
        state *rasterising = &pool;
        std::vector<std::function<void()>> parts = {};
        for (usize slot = 0; slot < slots; ++slot) {
            pool.prewarmWorkers[slot].scratch.clear();
            pool.prewarmWorkers[slot].contextFailed = false;
            const usize begin = count * slot / slots;
            const usize end = count * (slot + 1) / slots;
            parts.emplace_back([rasterising, begin, end, slot] {
                rasterising->prewarm_range(begin, end, static_cast<u32>(slot));
            });
        }
        if (jobs == nullptr) {
            parts.front()();
            return;
        }
        pool.prewarmSystem = jobs;
        pool.prewarmJobs = jobs->schedule(parts, core::jobs::job_priority::LOW);
    }

    glyph_lookup glyph_pool::result(u32 request) const noexcept {
        const state &pool = *mState;
        if (request >= pool.packedRequests) {
            return {};
        }
        return pool.requests[request].result;
    }

    u32 glyph_pool::page_count() const noexcept {
        return static_cast<u32>(mState->pages.size());
    }

    std::span<const u8> glyph_pool::page_pixels(u16 page) const noexcept {
        if (page >= mState->pages.size()) {
            return {};
        }
        return mState->pages[page].pixels;
    }

    std::span<const u16> glyph_pool::dirty_pages() const noexcept {
        return mState->dirty;
    }

    void glyph_pool::report_scale_miss(
      const font_family &family,
      u16 bucketQuarterPx,
      f32 sizePx,
      font_face_style style
    ) {
        state &pool = *mState;
        ++pool.stats.rasterScaleMisses;
        if constexpr (CONJURE_DEV_TOOLS_ENABLED) {
            const state::scale_miss miss = {
              .family = family.identity(),
              .bucketQuarterPx = bucketQuarterPx,
              .style = family.has_face(style) ? style : font_face_style::REGULAR,
            };
            if (std::ranges::find(pool.scaleMisses, miss) != pool.scaleMisses.end()) {
                return;
            }
            pool.scaleMisses.push_back(miss);
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "RASTER_SCALE_MISS: font {} ({}) has no glyphs baked for {} px, so that text is scaled from its {} px "
              "ones and looks soft; add the size to 'render.raster.sizes' or the scale to 'render.raster.scales' of "
              "the font document",
              family.data() == nullptr ? std::string_view() : std::string_view(family.data()->head.familyName),
              to_string(miss.style),
              sizePx,
              static_cast<f32>(bucketQuarterPx) * 0.25f
            );
        } else {
            static_cast<void>(family);
            static_cast<void>(bucketQuarterPx);
            static_cast<void>(sizePx);
            static_cast<void>(style);
        }
    }

    const glyph_pool_stats &glyph_pool::stats() const noexcept {
        return mState->stats;
    }
}
