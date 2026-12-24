#include "glyph_bake.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <utility>

// The glyph bake (glyph_bake.h). Every slot of the two parallel passes has a rasteriser context and faces of its own,
// as the glyph pool's have.
//
// Images are packed on shelves, on the last page only: a new image never goes back to an earlier page, so the pages
// hold the glyphs in the order they were given and packing stays quick for the largest sets.
//
// A distance field is checked against the glyph's coverage: a pixel that is all ink must not read as outside, nor an
// empty one as inside. FreeType makes one field of all the outline's edges, which is wrong where contours overlap; it
// can also join a field a contour, which is wrong where one contour lies in another's hole. A glyph whose first field
// fails the check is made the second way, and the better of the two is kept; the first one, when the rasteriser refuses
// the second, which takes an image a contour.

namespace conjure::text::detail {

    namespace {

        constexpr usize GLYPH_BAKE_MEASURE_GRAIN = 64;
        constexpr usize GLYPH_BAKE_RENDER_GRAIN = 8;
        constexpr usize GLYPH_BAKE_NO_JOB = std::numeric_limits<usize>::max();

        // The most images, page bytes and pages (a page index has 16 bits) of one family, whatever its document allows.
        constexpr usize GLYPH_BAKE_MAX_IMAGES = 1'000'000;
        constexpr usize GLYPH_BAKE_MAX_PAGE_BYTES = usize{1} << 30;
        constexpr usize GLYPH_BAKE_MAX_PAGES = 0xFFFF;

        // Coverage of half a pixel, where a glyph without antialiasing has ink.
        constexpr u8 GLYPH_BAKE_HALF_COVERAGE = 128;

        // The field's value on the outline.
        constexpr i32 GLYPH_BAKE_EDGE = 128;

        enum class glyph_bake_status : u8 {
            REFUSED = 0,
            EMPTY,
            INK
        };

        struct glyph_bake_job {
            u16 face = 0;           // into desc.faces
            u16 bucket = 0;
            u8 phase = 0;
            glyph_bake_status status = glyph_bake_status::REFUSED;
            bool flawed = false;
            u16 glyph = 0;
            glyph_placement placement = {};
        };

        // The first glyph of a face a slot had refused, by its place in the job list.
        struct glyph_bake_refusal {
            usize job = GLYPH_BAKE_NO_JOB;
            std::string message = {};
        };

        struct glyph_bake_slot {
            // The faces go before their context: members are destroyed last to first.
            std::unique_ptr<glyph_rasteriser_context> context = {};
            std::vector<std::unique_ptr<glyph_face>> faces = {};        // by index into desc.faces
            std::vector<glyph_bake_refusal> refusals = {};              // likewise
            std::vector<u8> pixels = {};
            std::vector<u8> joined = {};
            std::vector<u8> coverage = {};
            // What stopped the slot, at the earliest job it met.
            usize stoppedAt = GLYPH_BAKE_NO_JOB;
            glyph_bake_failure stopped = {};
        };

        // A row of images on a page: each as tall as the shelf at most, the next one at 'nextX'.
        struct glyph_bake_shelf {
            u32 y = 0;
            u32 height = 0;
            u32 nextX = 0;
        };

        class glyph_bake {
            private:
                glyph_rasteriser &mRasteriser;
                const glyph_bake_desc &mDesc;
                core::jobs::job_system *mJobs = nullptr;
                std::vector<glyph_bake_job> mList = {};
                std::vector<glyph_bake_slot> mSlots = {};
                font_atlas_data mAtlas = {};
                // What the images measured so far take to render. Measuring stops when it is more than a bake may take:
                // the outlines it loads are what the work is made of.
                std::atomic<u64> mWork = 0;

            public:
                glyph_bake(
                  glyph_rasteriser &rasteriser,
                  const glyph_bake_desc &desc,
                  core::jobs::job_system *jobs
                ) noexcept :
                    mRasteriser(rasteriser),
                    mDesc(desc),
                    mJobs(jobs) {}

            public:
                [[nodiscard]] std::optional<glyph_bake_result> run(glyph_bake_failure &outFailure) {
                    if (!list_jobs(outFailure)) {
                        return std::nullopt;
                    }
                    const bool measured = for_each_job(
                      GLYPH_BAKE_MEASURE_GRAIN,
                      [this](glyph_bake_slot &slot, usize job) { measure(slot, job); },
                      outFailure
                    );
                    if (!measured || !affordable(outFailure) || !pack(outFailure)) {
                        return std::nullopt;
                    }
                    const bool rendered = for_each_job(
                      GLYPH_BAKE_RENDER_GRAIN,
                      [this](glyph_bake_slot &slot, usize job) { render(slot, job); },
                      outFailure
                    );
                    if (!rendered) {
                        return std::nullopt;
                    }
                    return finish();
                }

            private:
                /*-----------------------------------------------------------*/
                // The images

                [[nodiscard]] u32 phases_of(usize bucket) const noexcept {
                    return font_atlas_phases(
                      mDesc.mode,
                      mDesc.antialias,
                      mDesc.bucketsQuarterPx[bucket],
                      mDesc.subpixelBelowPx
                    );
                }

                [[nodiscard]] f32 size_of(const glyph_bake_job &job) const noexcept {
                    return static_cast<f32>(mDesc.bucketsQuarterPx[job.bucket]) * 0.25f;
                }

                [[nodiscard]] bool list_jobs(glyph_bake_failure &outFailure) {
                    usize imagesPerGlyph = 0;
                    for (usize bucket = 0; bucket < mDesc.bucketsQuarterPx.size(); ++bucket) {
                        imagesPerGlyph += phases_of(bucket);
                    }
                    usize count = 0;
                    for (const glyph_bake_face &face : mDesc.faces) {
                        count += face.glyphs.size() * imagesPerGlyph;
                        if (count > GLYPH_BAKE_MAX_IMAGES) {
                            outFailure.style = face.style;
                            outFailure.code = font_error::FONT_BAKE_FAILED;
                            outFailure.message = std::format(
                              "its {} glyphs at {} bring the family to more than {} images; use DYNAMIC, fewer glyph "
                              "sets or fewer sizes and scales",
                              face.glyphs.size(),
                              size_text(),
                              GLYPH_BAKE_MAX_IMAGES
                            );
                            return false;
                        }
                    }
                    mList.reserve(count);
                    for (usize face = 0; face < mDesc.faces.size(); ++face) {
                        for (usize bucket = 0; bucket < mDesc.bucketsQuarterPx.size(); ++bucket) {
                            for (u32 phase = 0; phase < phases_of(bucket); ++phase) {
                                for (const u16 glyph : mDesc.faces[face].glyphs) {
                                    glyph_bake_job job = {};
                                    job.face = static_cast<u16>(face);
                                    job.bucket = static_cast<u16>(bucket);
                                    job.phase = static_cast<u8>(phase);
                                    job.glyph = glyph;
                                    mList.push_back(job);
                                }
                            }
                        }
                    }
                    return true;
                }

                // "48 px", or "6 sizes (10 to 48 px)".
                [[nodiscard]] std::string size_text() const {
                    const std::vector<u16> &buckets = mDesc.bucketsQuarterPx;
                    const f32 smallest = static_cast<f32>(buckets.front()) * 0.25f;
                    if (buckets.size() == 1) {
                        return std::format("{} px", smallest);
                    }
                    const f32 largest = static_cast<f32>(buckets.back()) * 0.25f;
                    return std::format("{} sizes ({} to {} px)", buckets.size(), smallest, largest);
                }

                /*-----------------------------------------------------------*/
                // The slots

                // Runs body(slot, job) for every job, on the job system when there is one. False when a slot could not
                // go on; the failure is that of the earliest job.
                [[nodiscard]] bool for_each_job(
                  usize grain,
                  const std::function<void(glyph_bake_slot &slot, usize job)> &body,
                  glyph_bake_failure &outFailure
                ) {
                    const usize count = mList.size();
                    const u32 slotCount = mJobs != nullptr ? mJobs->parallel_slot_count(count, grain) : 1;
                    if (mSlots.size() < slotCount) {
                        mSlots.resize(slotCount);
                    }
                    const auto range = [this, &body](usize begin, usize end, u32 slot) {
                        CONJURE_ASSERT(slot < mSlots.size(), "a glyph bake slot is out of range");
                        for (usize job = begin; job < end; ++job) {
                            body(mSlots[slot], job);
                        }
                    };
                    if (mJobs != nullptr) {
                        mJobs->parallel_for_slots(count, grain, std::cref(range));
                    } else {
                        range(0, count, 0);
                    }
                    const auto earliest = std::min_element(
                      mSlots.begin(),
                      mSlots.end(),
                      [](const glyph_bake_slot &left, const glyph_bake_slot &right) {
                          return left.stoppedAt < right.stoppedAt;
                      }
                    );
                    if (earliest == mSlots.end() || earliest->stoppedAt == GLYPH_BAKE_NO_JOB) {
                        return true;
                    }
                    outFailure = std::move(earliest->stopped);
                    return false;
                }

                void stop(glyph_bake_slot &slot, usize job, font_error code, const core::error &reason) {
                    if (job >= slot.stoppedAt) {
                        return;
                    }
                    slot.stoppedAt = job;
                    slot.stopped.style = mDesc.faces[mList[job].face].style;
                    slot.stopped.code = code;
                    slot.stopped.message = std::string(reason.message());
                }

                // The slot's face for a job, made on first use; null, with the slot stopped, when it cannot be. After
                // that only an earlier job tries again, so the failure stays that of the earliest one and a damaged
                // program is not opened for every image.
                [[nodiscard]] glyph_face *face_of(glyph_bake_slot &slot, usize job) {
                    if (job >= slot.stoppedAt) {
                        return nullptr;
                    }
                    if (slot.context == nullptr) {
                        core::result<std::unique_ptr<glyph_rasteriser_context>> made = mRasteriser.create_context();
                        if (!made.has_value()) {
                            stop(slot, job, font_error::FONT_BAKE_FAILED, made.get_error());
                            return nullptr;
                        }
                        slot.context = std::move(made).value();
                        slot.faces.resize(mDesc.faces.size());
                        slot.refusals.resize(mDesc.faces.size());
                    }
                    const usize index = mList[job].face;
                    if (slot.faces[index] == nullptr) {
                        core::result<std::unique_ptr<glyph_face>> made =
                          slot.context->create_face(mDesc.faces[index].program);
                        if (!made.has_value()) {
                            stop(slot, job, font_error::FONT_FACE_INVALID, made.get_error());
                            return nullptr;
                        }
                        slot.faces[index] = std::move(made).value();
                    }
                    return slot.faces[index].get();
                }

                void refuse(glyph_bake_slot &slot, usize job, const core::error &reason) {
                    mList[job].status = glyph_bake_status::REFUSED;
                    glyph_bake_refusal &first = slot.refusals[mList[job].face];
                    if (job < first.job) {
                        first.job = job;
                        first.message = std::string(reason.message());
                    }
                }

                /*-----------------------------------------------------------*/
                // Measuring

                [[nodiscard]] glyph_raster_request coverage_request(const glyph_bake_job &job) const noexcept {
                    glyph_raster_request request = {};
                    request.glyph = job.glyph;
                    request.sizePx = size_of(job);
                    request.offsetX = static_cast<f32>(job.phase) / static_cast<f32>(GLYPH_SUBPIXEL_PHASES);
                    request.hinting = mDesc.mode == font_render_mode::SDF ? font_hinting::NONE : mDesc.hinting;
                    return request;
                }

                [[nodiscard]] glyph_sdf_request field_request(const glyph_bake_job &job) const noexcept {
                    glyph_sdf_request request = {};
                    request.glyph = job.glyph;
                    request.emPx = size_of(job);
                    request.spreadPx = mDesc.spreadPx;
                    return request;
                }

                void measure(glyph_bake_slot &slot, usize index) {
                    if (mWork.load(std::memory_order_relaxed) > GLYPH_BAKE_MAX_WORK) {
                        return;
                    }
                    glyph_face *face = face_of(slot, index);
                    if (face == nullptr) {
                        return;
                    }
                    glyph_bake_job &job = mList[index];
                    const core::result<glyph_image_info> image = mDesc.mode == font_render_mode::SDF
                      ? face->measure_sdf(field_request(job))
                      : face->measure(coverage_request(job));
                    if (!image.has_value()) {
                        refuse(slot, index, image.get_error());
                        return;
                    }
                    mWork.fetch_add(image.value().work, std::memory_order_relaxed);
                    if (image.value().width == 0 || image.value().height == 0) {
                        job.status = glyph_bake_status::EMPTY;
                        return;
                    }
                    job.status = glyph_bake_status::INK;
                    job.placement.width = image.value().width;
                    job.placement.height = image.value().height;
                    job.placement.bearingX = image.value().bearingX;
                    job.placement.bearingY = image.value().bearingY;
                }

                // Which glyphs were measured before the sum passed the limit depends on the workers, so the failure is
                // the whole bake's and carries its first face.
                [[nodiscard]] bool affordable(glyph_bake_failure &outFailure) const {
                    if (mWork.load(std::memory_order_relaxed) <= GLYPH_BAKE_MAX_WORK) {
                        return true;
                    }
                    outFailure.style = mDesc.faces.front().style;
                    outFailure.code = font_error::FONT_BAKE_FAILED;
                    outFailure.message = std::format(
                      "the outlines of the family's {} images at {} have too many points to draw them all at import; "
                      "use DYNAMIC, fewer glyph sets or {}",
                      mList.size(),
                      size_text(),
                      mDesc.mode == font_render_mode::SDF ? "a smaller 'bakeEmPx'" : "fewer sizes and scales"
                    );
                    return false;
                }

                /*-----------------------------------------------------------*/
                // Packing

                // Places an image on the page whose shelves these are; false when it has no room left.
                [[nodiscard]] bool place(
                  std::vector<glyph_bake_shelf> &shelves,
                  u32 &nextY,
                  glyph_placement &image
                ) const {
                    const u32 width = image.width + mDesc.paddingPx;
                    const u32 height = image.height + mDesc.paddingPx;
                    const bool newShelfFits = nextY + height <= mDesc.pageSize;
                    glyph_bake_shelf *best = nullptr;
                    for (glyph_bake_shelf &open : shelves) {
                        // A shelf much taller than the image is left to taller ones while the page has room.
                        const bool wasteful = newShelfFits && open.height > height + height / 4;
                        if (open.height < height || wasteful || open.nextX + width > mDesc.pageSize) {
                            continue;
                        }
                        if (best == nullptr || open.height < best->height) {
                            best = &open;
                        }
                    }
                    if (best == nullptr) {
                        if (!newShelfFits) {
                            return false;
                        }
                        shelves.push_back(glyph_bake_shelf{.y = nextY, .height = height, .nextX = mDesc.paddingPx});
                        nextY += height;
                        best = &shelves.back();
                    }
                    image.x = static_cast<u16>(best->nextX);
                    image.y = static_cast<u16>(best->y);
                    best->nextX += width;
                    return true;
                }

                [[nodiscard]] bool pack(glyph_bake_failure &outFailure) {
                    const usize pageBytes = static_cast<usize>(mDesc.pageSize) * mDesc.pageSize;
                    const usize pageLimit = std::min(
                      {static_cast<usize>(mDesc.maxPages), GLYPH_BAKE_MAX_PAGES, GLYPH_BAKE_MAX_PAGE_BYTES / pageBytes}
                    );
                    usize pageCount = 0;
                    u32 nextY = 0;
                    std::vector<glyph_bake_shelf> shelves = {};
                    for (glyph_bake_job &job : mList) {
                        if (job.status != glyph_bake_status::INK) {
                            continue;
                        }
                        const u32 width = job.placement.width + 2 * mDesc.paddingPx;
                        const u32 height = job.placement.height + 2 * mDesc.paddingPx;
                        if (width > mDesc.pageSize || height > mDesc.pageSize) {
                            outFailure.style = mDesc.faces[job.face].style;
                            outFailure.code = font_error::FONT_BAKE_FAILED;
                            outFailure.message = std::format(
                              "its glyph {} at {} px needs {}x{} pixels, more than an atlas page of {}x{} holds; bake "
                              "it smaller, set a larger 'atlas.pageSize' or use DYNAMIC",
                              job.glyph,
                              size_of(job),
                              width,
                              height,
                              mDesc.pageSize,
                              mDesc.pageSize
                            );
                            return false;
                        }
                        if (pageCount == 0 || !place(shelves, nextY, job.placement)) {
                            if (pageCount == pageLimit) {
                                report_no_room(job, pageLimit, outFailure);
                                return false;
                            }
                            ++pageCount;
                            shelves.clear();
                            nextY = mDesc.paddingPx;
                            const bool placed = place(shelves, nextY, job.placement);
                            CONJURE_ASSERT(placed, "a glyph image that fits a page has no room on an empty one");
                            static_cast<void>(placed);
                        }
                        job.placement.page = static_cast<u16>(pageCount - 1);
                    }
                    mAtlas.pageSize = mDesc.pageSize;
                    mAtlas.pixels.assign(pageCount * pageBytes, u8{0});
                    return true;
                }

                void report_no_room(const glyph_bake_job &job, usize pageLimit, glyph_bake_failure &outFailure) const {
                    const glyph_bake_face &face = mDesc.faces[job.face];
                    outFailure.style = face.style;
                    outFailure.code = font_error::FONT_BAKE_FAILED;
                    outFailure.message = std::format(
                      "its {} glyphs at {} do not fit {} atlas page(s) of {}x{}; use DYNAMIC, fewer glyph sets or {}",
                      face.glyphs.size(),
                      size_text(),
                      pageLimit,
                      mDesc.pageSize,
                      mDesc.pageSize,
                      mDesc.mode == font_render_mode::SDF ? "a smaller 'bakeEmPx'" : "fewer sizes and scales"
                    );
                }

                /*-----------------------------------------------------------*/
                // Rendering

                // How many pixels of a field contradict the glyph's coverage by more than half a pixel's distance.
                [[nodiscard]] usize field_flaws(
                  std::span<const u8> field,
                  std::span<const u8> coverage,
                  const glyph_placement &image
                ) const noexcept {
                    const i32 slack = GLYPH_BAKE_EDGE / static_cast<i32>(2 * mDesc.spreadPx);
                    const usize spread = mDesc.spreadPx;
                    const usize width = image.width - 2 * spread;
                    const usize height = image.height - 2 * spread;
                    usize flaws = 0;
                    for (usize y = 0; y < height; ++y) {
                        for (usize x = 0; x < width; ++x) {
                            const u8 covered = coverage[y * width + x];
                            const i32 value = field[(y + spread) * image.width + spread + x];
                            const bool holed = covered == 255 && value + slack < GLYPH_BAKE_EDGE;
                            const bool filled = covered == 0 && value - slack > GLYPH_BAKE_EDGE;
                            flaws += holed || filled ? usize{1} : usize{0};
                        }
                    }
                    return flaws;
                }

                [[nodiscard]] core::result<void> render_field(
                  glyph_bake_slot &slot,
                  glyph_face &face,
                  glyph_bake_job &job
                ) const {
                    const usize width = job.placement.width;
                    const usize height = job.placement.height;
                    const usize border = 2 * static_cast<usize>(mDesc.spreadPx);
                    CONJURE_ASSERT(width > border && height > border, "a distance field is smaller than its border");
                    slot.pixels.resize(width * height);
                    slot.coverage.resize((width - border) * (height - border));
                    CONJURE_TRY(face.render(coverage_request(job), slot.coverage));
                    glyph_sdf_request request = field_request(job);
                    CONJURE_TRY(face.render_sdf(request, slot.pixels));
                    const usize flaws = field_flaws(slot.pixels, slot.coverage, job.placement);
                    if (flaws == 0) {
                        return {};
                    }
                    request.joinContours = true;
                    slot.joined.resize(width * height);
                    if (!face.render_sdf(request, slot.joined).has_value()) {
                        job.flawed = true;
                        return {};
                    }
                    const usize joinedFlaws = field_flaws(slot.joined, slot.coverage, job.placement);
                    if (joinedFlaws < flaws) {
                        std::swap(slot.pixels, slot.joined);
                    }
                    job.flawed = std::min(flaws, joinedFlaws) != 0;
                    return {};
                }

                [[nodiscard]] core::result<void> render_coverage(
                  glyph_bake_slot &slot,
                  glyph_face &face,
                  const glyph_bake_job &job
                ) const {
                    slot.pixels.resize(static_cast<usize>(job.placement.width) * job.placement.height);
                    CONJURE_TRY(face.render(coverage_request(job), slot.pixels));
                    if (!mDesc.antialias) {
                        for (u8 &value : slot.pixels) {
                            value = value >= GLYPH_BAKE_HALF_COVERAGE ? u8{255} : u8{0};
                        }
                    }
                    return {};
                }

                void render(glyph_bake_slot &slot, usize index) {
                    glyph_bake_job &job = mList[index];
                    if (job.status != glyph_bake_status::INK) {
                        return;
                    }
                    glyph_face *face = face_of(slot, index);
                    if (face == nullptr) {
                        return;
                    }
                    const core::result<void> rendered = mDesc.mode == font_render_mode::SDF
                      ? render_field(slot, *face, job)
                      : render_coverage(slot, *face, job);
                    if (!rendered.has_value()) {
                        refuse(slot, index, rendered.get_error());
                        return;
                    }
                    // No two images share a pixel, so the slots write to the pages at once.
                    const usize width = job.placement.width;
                    const usize pageStart = job.placement.page * mAtlas.page_bytes();
                    for (usize row = 0; row < job.placement.height; ++row) {
                        const usize target = pageStart + (job.placement.y + row) * mDesc.pageSize + job.placement.x;
                        std::copy_n(slot.pixels.data() + row * width, width, mAtlas.pixels.data() + target);
                    }
                }

                /*-----------------------------------------------------------*/
                // The result

                // True the first time a glyph is seen.
                [[nodiscard]] static bool first_time(std::vector<bool> &seen, u16 glyph) {
                    if (seen.size() <= glyph) {
                        seen.resize(static_cast<usize>(glyph) + 1, false);
                    }
                    const bool first = !seen[glyph];
                    seen[glyph] = true;
                    return first;
                }

                [[nodiscard]] glyph_bake_result finish() {
                    glyph_bake_result result = {};
                    mAtlas.spreadPx = mDesc.mode == font_render_mode::SDF ? mDesc.spreadPx : 0;
                    mAtlas.antialias = mDesc.mode == font_render_mode::SDF || mDesc.antialias;
                    mAtlas.bucketsQuarterPx = mDesc.bucketsQuarterPx;
                    mAtlas.images.reserve(mList.size());
                    // A glyph refused or flawed at several sizes counts once.
                    std::vector<std::vector<bool>> refused(mDesc.faces.size());
                    std::vector<std::vector<bool>> flawed(mDesc.faces.size());
                    for (usize index = 0; index < mList.size(); ++index) {
                        const glyph_bake_job &job = mList[index];
                        const usize style = static_cast<usize>(mDesc.faces[job.face].style);
                        glyph_bake_faults &faults = result.faults[style];
                        if (job.status == glyph_bake_status::REFUSED) {
                            if (first_time(refused[job.face], job.glyph)) {
                                if (faults.refused.empty()) {
                                    faults.refusal = refusal_of(index);
                                }
                                faults.refused.push_back(job.glyph);
                            }
                            continue;
                        }
                        if (job.flawed && first_time(flawed[job.face], job.glyph) && ++faults.flawed == 1) {
                            faults.firstFlawed = job.glyph;
                        }
                        font_atlas_image image = {};
                        image.key.face = static_cast<u8>(style);
                        image.key.bucket = job.bucket;
                        image.key.phase = job.phase;
                        image.key.glyph = job.glyph;
                        image.placement = job.placement;
                        mAtlas.images.push_back(image);
                    }
                    std::sort(
                      mAtlas.images.begin(),
                      mAtlas.images.end(),
                      [](const font_atlas_image &left, const font_atlas_image &right) { return left.key < right.key; }
                    );
                    result.atlas = std::move(mAtlas);
                    return result;
                }

                // The message of a refused job. A slot keeps that of its earliest one, so the earliest of all has one.
                [[nodiscard]] std::string refusal_of(usize job) const {
                    for (const glyph_bake_slot &slot : mSlots) {
                        for (const glyph_bake_refusal &refusal : slot.refusals) {
                            if (refusal.job == job) {
                                return refusal.message;
                            }
                        }
                    }
                    return {};
                }
        };
    }

    std::optional<glyph_bake_result> bake_glyphs(
      glyph_rasteriser &rasteriser,
      const glyph_bake_desc &desc,
      core::jobs::job_system *jobs,
      glyph_bake_failure &outFailure
    ) {
        CONJURE_ASSERT(desc.mode != font_render_mode::DYNAMIC, "a DYNAMIC family is not baked");
        CONJURE_ASSERT(!desc.bucketsQuarterPx.empty(), "a bake has at least one size");
        glyph_bake bake(rasteriser, desc, jobs);
        return bake.run(outFailure);
    }
}
