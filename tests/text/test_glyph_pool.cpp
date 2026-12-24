#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "freetype_test_support.h"
#include "text_test_support.h"

#include "conjure/text/glyph_pool.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/text_layout.h"

#include "conjure/core/hash.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/json.h"
#include "conjure/core/log.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <memory>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// glyph_pool.h (docs/design/19_ui_system.md 12.1.7, 12.1.8, 21.1): the DYNAMIC pool with the fake rasteriser. A glyph
// requested in a frame is drawn in that frame; glyphs drawn this frame are never evicted and a pool full of them draws
// the tofu box; the per-frame budget falls back to the nearest cached size; the pages and statistics do not depend on
// the worker count; a reloaded font's old payload outlives its last rasterisation and is released at the next frame;
// a pool set not to take the installed rasteriser never references it; a warm frame allocates nothing. With the real
// conjure_freetype component installed, the engine font's glyphs match the committed hashes of
// tests/text/data/dynamic_glyph_hashes.json and a warm frame still allocates nothing.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::ligature_font_options;
using conjure::testing::make_ligature_font;

namespace {

    [[nodiscard]] glyph_key key_of(const font_family &family, u16 glyph, f32 sizePx, u8 phase = 0) {
        glyph_key key = {};
        key.family = family.identity();
        key.sizeQuarterPx = static_cast<u16>(sizePx * 4.0f);
        key.glyph = glyph;
        key.phase = phase;
        return key;
    }

    // One frame: every lookup, then rasterise(), then the answers of the requested ones.
    [[nodiscard]] std::vector<glyph_lookup> run_frame(
      glyph_pool &pool,
      const font_family &family,
      std::span<const glyph_key> keys,
      core::jobs::job_system *jobs = nullptr
    ) {
        pool.begin_frame();
        std::vector<glyph_lookup> answers = {};
        for (const glyph_key &key : keys) {
            answers.push_back(pool.lookup(family, key));
        }
        pool.rasterise(jobs);
        for (glyph_lookup &answer : answers) {
            if (answer.status == glyph_lookup_status::REQUESTED) {
                answer = pool.result(answer.request);
            }
        }
        return answers;
    }

    // The pixels a placement covers, rows top first.
    [[nodiscard]] std::vector<u8> pixels_at(const glyph_pool &pool, const glyph_placement &placement) {
        const std::span<const u8> page = pool.page_pixels(placement.page);
        std::vector<u8> pixels = {};
        for (u32 row = 0; row < placement.height; ++row) {
            const usize start = (static_cast<usize>(placement.y) + row) * GLYPH_POOL_PAGE_SIZE + placement.x;
            pixels.insert(pixels.end(), page.begin() + static_cast<std::ptrdiff_t>(start),
                          page.begin() + static_cast<std::ptrdiff_t>(start + placement.width));
        }
        return pixels;
    }

    [[nodiscard]] detail::glyph_raster_request raster_of(const font_family &family, const glyph_key &key) {
        detail::glyph_raster_request request = {};
        request.glyph = key.glyph;
        request.sizePx = static_cast<f32>(key.sizeQuarterPx) * 0.25f;
        request.offsetX = static_cast<f32>(key.phase) / static_cast<f32>(GLYPH_SUBPIXEL_PHASES);
        request.hinting = family.hinting();
        return request;
    }

    [[nodiscard]] std::vector<glyph_key> keys_of(const font_family &family, u16 first, u16 count, f32 sizePx) {
        std::vector<glyph_key> keys = {};
        for (u16 glyph = first; glyph < first + count; ++glyph) {
            keys.push_back(key_of(family, glyph, sizePx));
        }
        return keys;
    }

    // What the installed rasteriser allocates: the first frame of a new pool over 'keys', and one context with one
    // face of 'program' made outside any frame.
    struct cold_counts {
        u64 frame = 0;
        u64 worker = 0;
    };

    [[nodiscard]] cold_counts cold_counts_of(
      const font_family &family,
      std::span<const glyph_key> keys,
      std::span<const std::byte> program,
      core::jobs::job_system &jobs
    ) {
        cold_counts counts = {};
        {
            glyph_pool pool = {};
            conjure::testing::allocation_scope scope = {};
            static_cast<void>(run_frame(pool, family, keys, &jobs));
            counts.frame = scope.allocation_count();
            REQUIRE(pool.stats().glyphsCached == keys.size());
        }
        const std::shared_ptr<detail::glyph_rasteriser> rasteriser = detail::installed_glyph_rasteriser();
        REQUIRE(rasteriser != nullptr);
        conjure::testing::allocation_scope scope = {};
        core::result<std::unique_ptr<detail::glyph_rasteriser_context>> context = rasteriser->create_context();
        CONJURE_REQUIRE_OK(context);
        core::result<std::unique_ptr<detail::glyph_face>> face = context.value()->create_face(program);
        CONJURE_REQUIRE_OK(face);
        counts.worker = scope.allocation_count();
        return counts;
    }

    // Everything a run of frames shows: the answers, the statistics and a copy of every page after each frame.
    struct pool_trace {
        std::vector<std::vector<glyph_lookup>> answers = {};
        std::vector<glyph_pool_stats> stats = {};
        std::vector<std::vector<u8>> pages = {};
    };

    [[nodiscard]] pool_trace trace_frames(
      const font_family &family,
      std::span<const std::vector<glyph_key>> frames,
      u32 workerCount
    ) {
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = workerCount;
        REQUIRE(jobs.start(desc).has_value());

        glyph_pool_desc poolDesc = {};
        poolDesc.pages = 2;
        glyph_pool pool(poolDesc);
        pool_trace trace = {};
        for (const std::vector<glyph_key> &frame : frames) {
            trace.answers.push_back(run_frame(pool, family, frame, &jobs));
            trace.stats.push_back(pool.stats());
            for (u16 page = 0; page < pool.page_count(); ++page) {
                const std::span<const u8> pixels = pool.page_pixels(page);
                trace.pages.emplace_back(pixels.begin(), pixels.end());
            }
        }
        jobs.stop();
        return trace;
    }

    // The engine font's glyphs the committed hashes cover: name, character, size in pixels and subpixel phase.
    struct hashed_glyph {
        std::string_view name;
        char32_t character = 0;
        f32 sizePx = 0.0f;
        u8 phase = 0;
    };

    constexpr hashed_glyph HASHED_GLYPHS[] = {
      {"A@12", U'A', 12.0f, 0}, {"A@12/2", U'A', 12.0f, 2}, {"g@12", U'g', 12.0f, 0}, {"g@12/1", U'g', 12.0f, 1},
      {"W@16", U'W', 16.0f, 0}, {"j@16/3", U'j', 16.0f, 3}, {"Q@24", U'Q', 24.0f, 0}, {"@@24", U'@', 24.0f, 0},
      {"a@48", U'a', 48.0f, 0}, {"&@48", U'&', 48.0f, 0}, {"0@72", U'0', 72.0f, 0}, {"y@13.25", U'y', 13.25f, 0},
    };

    // FNV-1a over a placed glyph's size, bearing and coverage.
    [[nodiscard]] u64 glyph_hash(const glyph_pool &pool, const glyph_placement &placement) {
        u64 hash = core::hash::FNV1A64_OFFSET_BASIS;
        const auto mix = [&hash](u32 value) {
            for (u32 shift = 0; shift < 32; shift += 8) {
                hash = core::hash::fnv1a64_step(hash, static_cast<u8>(value >> shift));
            }
        };
        mix(placement.width);
        mix(placement.height);
        mix(static_cast<u32>(static_cast<i32>(placement.bearingX)));
        mix(static_cast<u32>(static_cast<i32>(placement.bearingY)));
        for (const u8 value : pixels_at(pool, placement)) {
            hash = core::hash::fnv1a64_step(hash, value);
        }
        return hash;
    }

    [[nodiscard]] bool same_answers(const std::vector<glyph_lookup> &left, const std::vector<glyph_lookup> &right) {
        if (left.size() != right.size()) {
            return false;
        }
        for (usize answer = 0; answer < left.size(); ++answer) {
            if (left[answer].status != right[answer].status || left[answer].placement != right[answer].placement) {
                return false;
            }
        }
        return true;
    }
}

TEST_SUITE("text/glyph_pool") {

    TEST_CASE("glyph_pool - a requested glyph is rasterised and drawn in its frame, then found cached") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};

        pool.begin_frame();
        const glyph_key key = key_of(family, 5, 16.0f);
        const glyph_lookup first = pool.lookup(family, key);
        const glyph_lookup again = pool.lookup(family, key);
        REQUIRE(first.status == glyph_lookup_status::REQUESTED);
        CHECK(again.status == glyph_lookup_status::REQUESTED);
        CHECK(again.request == first.request);
        CHECK(pool.result(first.request).status == glyph_lookup_status::REQUESTED);
        pool.rasterise(nullptr);

        const glyph_lookup drawn = pool.result(first.request);
        REQUIRE(drawn.status == glyph_lookup_status::CACHED);
        const detail::glyph_image_info image = fake_glyph_image(raster_of(family, key));
        CHECK(drawn.placement.width == image.width);
        CHECK(drawn.placement.height == image.height);
        CHECK(drawn.placement.bearingX == image.bearingX);
        CHECK(drawn.placement.bearingY == image.bearingY);
        CHECK(pixels_at(pool, drawn.placement) == fake_glyph_pixels(family.font_program(), raster_of(family, key)));
        REQUIRE(pool.dirty_pages().size() == 1);
        CHECK(pool.dirty_pages()[0] == 0);
        CHECK(pool.page_count() == 1);
        CHECK(pool.page_pixels(0).size() == static_cast<usize>(GLYPH_POOL_PAGE_SIZE) * GLYPH_POOL_PAGE_SIZE);
        CHECK(pool.page_pixels(1).empty());
        CHECK(pool.stats().glyphsRasterised == 1);
        CHECK(pool.stats().glyphsCached == 1);
        CHECK(pool.stats().pagesUsed == 1);
        CHECK(fake.counters().glyphsRendered == 1);

        pool.begin_frame();
        const glyph_lookup cached = pool.lookup(family, key);
        CHECK(cached.status == glyph_lookup_status::CACHED);
        CHECK(cached.placement == drawn.placement);
        pool.rasterise(nullptr);
        CHECK(pool.dirty_pages().empty());
        CHECK(pool.stats().glyphsRasterised == 1);
    }

    TEST_CASE("glyph_pool - a glyph of another face is rasterised from that face's program") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        ligature_font_options options = {};
        options.extraGlyphs = 1;
        fixture.write("assets/fonts/face.ttf", make_ligature_font());
        fixture.write("assets/fonts/bold.ttf", make_ligature_font(options));
        fixture.write(
          "assets/fonts/test.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "face.ttf", "bold": "bold.ttf"}})"
        );
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const core::result<font_family> loaded = fixture.load(imported.value().assets.at(0).payload);
        CONJURE_REQUIRE_OK(loaded);
        const font_family &family = loaded.value();

        glyph_pool pool = {};
        glyph_key bold = key_of(family, 7, 30.0f);
        bold.face = static_cast<u8>(font_face_style::BOLD);
        const std::vector<glyph_key> keys = {key_of(family, 7, 30.0f), bold};
        const std::vector<glyph_lookup> drawn = run_frame(pool, family, keys);
        REQUIRE(drawn[0].status == glyph_lookup_status::CACHED);
        REQUIRE(drawn[1].status == glyph_lookup_status::CACHED);
        CHECK(drawn[0].placement != drawn[1].placement);
        const detail::glyph_raster_request request = raster_of(family, bold);
        const std::vector<u8> regularPixels = fake_glyph_pixels(family.font_program(), request);
        const std::vector<u8> boldPixels = fake_glyph_pixels(family.font_program(font_face_style::BOLD), request);
        REQUIRE(regularPixels != boldPixels);
        CHECK(pixels_at(pool, drawn[0].placement) == regularPixels);
        CHECK(pixels_at(pool, drawn[1].placement) == boldPixels);
        CHECK(fake.counters().facesCreated == 2);
    }

    TEST_CASE("glyph_pool - a glyph with no ink is EMPTY, a refused glyph and the tofu family draw the tofu box") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};
        conjure::testing::log_capture logs = {};

        const std::vector<glyph_key> keys = {
          key_of(family, FAKE_EMPTY_GLYPH, 16.0f),
          key_of(family, FAKE_REFUSED_GLYPH, 16.0f),
          key_of(family, FAKE_REFUSED_GLYPH, 20.0f)
        };
        const std::vector<glyph_lookup> answers = run_frame(pool, family, keys);
        CHECK(answers[0].status == glyph_lookup_status::EMPTY);
        CHECK(answers[1].status == glyph_lookup_status::TOFU);
        CHECK(answers[2].status == glyph_lookup_status::TOFU);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "the fake refuses this glyph"));
        CHECK(pool.page_count() == 0);
        CHECK(pool.stats().glyphsCached == 0);

        // Both answers are remembered: the next frame asks the rasteriser nothing.
        const std::vector<glyph_lookup> next = run_frame(pool, family, keys);
        CHECK(next[0].status == glyph_lookup_status::EMPTY);
        CHECK(next[1].status == glyph_lookup_status::TOFU);
        CHECK(pool.stats().glyphsRasterised == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);

        pool.begin_frame();
        const font_family tofu = font_family::create_fallback();
        const glyph_lookup tofuGlyph = pool.lookup(tofu, key_of(tofu, 0, 16.0f));
        CHECK(tofuGlyph.status == glyph_lookup_status::TOFU);
        CHECK(tofuGlyph.request == NO_GLYPH_REQUEST);
    }

    TEST_CASE("glyph_pool - with no rasteriser installed a glyph draws nothing and nothing is queued") {
        REQUIRE(detail::installed_glyph_rasteriser() == nullptr);
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};

        pool.begin_frame();
        const glyph_lookup found = pool.lookup(family, key_of(family, 5, 16.0f));
        CHECK(found.status == glyph_lookup_status::REQUESTED);
        CHECK(found.request == NO_GLYPH_REQUEST);
        pool.rasterise(nullptr);
        CHECK(pool.result(found.request).status == glyph_lookup_status::REQUESTED);
        CHECK(pool.stats() == glyph_pool_stats{});
        CHECK(pool.page_count() == 0);

        // A rasteriser installed between frames is picked up by the next one.
        const scoped_fake_rasteriser fake = {};
        const std::vector<glyph_key> keys = {key_of(family, 5, 16.0f)};
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::CACHED);
    }

    TEST_CASE("glyph_pool - a pool that does not take the installed rasteriser queues nothing and never references "
              "it") {
        const scoped_fake_rasteriser fake = {};
        const std::weak_ptr<detail::glyph_rasteriser> installed = detail::installed_glyph_rasteriser();
        REQUIRE(installed.use_count() == 2);    // the installation and the scoped fake
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.installedRasteriser = false;
        glyph_pool pool(desc);

        for (u32 frame = 0; frame < 2; ++frame) {
            pool.begin_frame();
            const glyph_lookup found = pool.lookup(family, key_of(family, 5, 16.0f));
            CHECK(found.status == glyph_lookup_status::REQUESTED);
            CHECK(found.request == NO_GLYPH_REQUEST);
            pool.rasterise(nullptr);
            CHECK(pool.result(found.request).status == glyph_lookup_status::REQUESTED);
            CHECK(installed.use_count() == 2);
        }
        CHECK(fake.counters().contextsCreated == 0);
        CHECK(fake.counters().glyphsRendered == 0);
        CHECK(pool.stats() == glyph_pool_stats{});
        CHECK(pool.page_count() == 0);
    }

    TEST_CASE("glyph_pool - a glyph drawn this frame is never evicted, a pool full of them draws the tofu box, counts "
              "it and warns once, and the next frame evicts as usual") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.pages = 1;
        glyph_pool pool(desc);
        conjure::testing::log_capture logs = {};

        // At 300 px a fake glyph's cell is about 152 x 227 pixels: six fill the one page.
        const std::vector<glyph_key> six = keys_of(family, 10, 6, 300.0f);
        const std::vector<glyph_lookup> filled = run_frame(pool, family, six);
        for (const glyph_lookup &answer : filled) {
            CHECK(answer.status == glyph_lookup_status::CACHED);
        }
        REQUIRE(pool.page_count() == 1);

        std::vector<glyph_key> sixAndOne = six;
        sixAndOne.push_back(key_of(family, 20, 300.0f));
        const std::vector<glyph_lookup> full = run_frame(pool, family, sixAndOne);
        for (usize drawn = 0; drawn < six.size(); ++drawn) {
            CHECK(full[drawn].status == glyph_lookup_status::CACHED);
            CHECK(full[drawn].placement == filled[drawn].placement);
        }
        CHECK(full[6].status == glyph_lookup_status::TOFU);
        CHECK(pool.stats().fullPoolTofu == 1);
        CHECK(pool.stats().pageEvictions == 0);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "ui.text.dynamic_pool_pages"));

        // Again: counted again, not logged again.
        static_cast<void>(run_frame(pool, family, sixAndOne));
        CHECK(pool.stats().fullPoolTofu == 2);
        CHECK(logs.count(core::log_level::WARN) == 1);

        // A frame that draws only the new glyph evicts the page and packs it.
        const std::vector<glyph_key> one = {key_of(family, 20, 300.0f)};
        const std::vector<glyph_lookup> evicted = run_frame(pool, family, one);
        CHECK(evicted[0].status == glyph_lookup_status::CACHED);
        CHECK(pool.stats().pageEvictions == 1);
        CHECK(pool.stats().glyphsCached == 1);
        REQUIRE(pool.dirty_pages().size() == 1);

        pool.begin_frame();
        const glyph_lookup gone = pool.lookup(family, six[0]);
        CHECK(gone.status == glyph_lookup_status::REQUESTED);
        CHECK(gone.request != NO_GLYPH_REQUEST);
        pool.rasterise(nullptr);
    }

    TEST_CASE("glyph_pool - past the per-frame budget a glyph draws its nearest cached size scaled, and a glyph with "
              "no cached size is rasterised anyway") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.rasterisePerFrame = 2;
        glyph_pool pool(desc);

        const std::vector<glyph_key> warm = {key_of(family, 5, 20.0f), key_of(family, 5, 40.0f)};
        static_cast<void>(run_frame(pool, family, warm));
        REQUIRE(pool.stats().glyphsRasterised == 2);

        const std::vector<glyph_key> keys = {
          key_of(family, 6, 20.0f),
          key_of(family, 7, 20.0f),
          key_of(family, 5, 32.0f),     // over budget: 40 px is nearest
          key_of(family, 5, 30.0f),     // over budget: 20 and 40 px are as near, the larger wins
          key_of(family, 8, 20.0f)      // over budget, nothing cached: rasterised anyway
        };
        const std::vector<glyph_lookup> answers = run_frame(pool, family, keys);
        CHECK(answers[0].status == glyph_lookup_status::CACHED);
        CHECK(answers[1].status == glyph_lookup_status::CACHED);
        REQUIRE(answers[2].status == glyph_lookup_status::FALLBACK);
        CHECK(answers[2].scale == doctest::Approx(32.0f / 40.0f));
        CHECK(answers[2].placement.height == fake_glyph_image(raster_of(family, warm[1])).height);
        REQUIRE(answers[3].status == glyph_lookup_status::FALLBACK);
        CHECK(answers[3].scale == doctest::Approx(30.0f / 40.0f));
        CHECK(answers[4].status == glyph_lookup_status::CACHED);
        CHECK(pool.stats().budgetFallbacks == 2);
        CHECK(pool.stats().glyphsRasterised == 5);

        // The next frame has budget again, so the fallen-back size is requested.
        const std::vector<glyph_key> retry = {key_of(family, 5, 32.0f)};
        CHECK(run_frame(pool, family, retry)[0].status == glyph_lookup_status::CACHED);
        CHECK(pool.stats().glyphsRasterised == 6);
    }

    TEST_CASE("glyph_pool - below the family's subpixel size a glyph has four phases, at or above it one") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        REQUIRE(family.subpixel_below_px() == 24);
        glyph_pool pool = {};

        std::vector<glyph_key> keys = {};
        for (u8 phase = 0; phase < GLYPH_SUBPIXEL_PHASES; ++phase) {
            keys.push_back(key_of(family, 5, 23.0f, phase));
        }
        for (u8 phase = 0; phase < GLYPH_SUBPIXEL_PHASES; ++phase) {
            keys.push_back(key_of(family, 5, 24.0f, phase));
        }
        const std::vector<glyph_lookup> answers = run_frame(pool, family, keys);
        CHECK(pool.stats().glyphsRasterised == GLYPH_SUBPIXEL_PHASES + 1);

        std::set<std::vector<u8>> phases = {};
        for (u32 phase = 0; phase < GLYPH_SUBPIXEL_PHASES; ++phase) {
            REQUIRE(answers[phase].status == glyph_lookup_status::CACHED);
            phases.insert(pixels_at(pool, answers[phase].placement));
        }
        CHECK(phases.size() == GLYPH_SUBPIXEL_PHASES);
        for (u32 phase = 1; phase < GLYPH_SUBPIXEL_PHASES; ++phase) {
            CHECK(answers[GLYPH_SUBPIXEL_PHASES + phase].placement == answers[GLYPH_SUBPIXEL_PHASES].placement);
        }
    }

    TEST_CASE("glyph_pool - a warm frame allocates nothing") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        REQUIRE(jobs.start(desc).has_value());
        glyph_pool pool = {};

        const std::vector<glyph_key> keys = keys_of(family, 3, 40, 16.0f);
        static_cast<void>(run_frame(pool, family, keys, &jobs));
        REQUIRE(pool.stats().glyphsCached == 40);

        std::vector<glyph_lookup> answers(keys.size());
        conjure::testing::allocation_scope scope = {};
        pool.begin_frame();
        for (usize key = 0; key < keys.size(); ++key) {
            answers[key] = pool.lookup(family, keys[key]);
        }
        pool.rasterise(&jobs);
        const usize dirty = pool.dirty_pages().size();
        const u64 allocations = scope.allocation_count();
        CHECK(allocations == 0);
        CHECK(dirty == 0);
        for (const glyph_lookup &answer : answers) {
            CHECK(answer.status == glyph_lookup_status::CACHED);
        }
        jobs.stop();
    }

    TEST_CASE("regression - #298 external helpers keep separate glyph contexts and pixels through packing [parallel]") {
        std::atomic<bool> timedOut = false;
        const auto waitUntil = [&](const auto &ready) {
            if (!conjure::testing::spin_until_polls([&] { return timedOut.load() || ready(); })) {
                timedOut.store(true);
            }
            return !timedOut.load();
        };

        // The serial glyph reserves 64 x 96 bytes, enough for all 24 smaller images even in one scratch vector.
        // Clearing the vector for the next batch retains that allocation. Compare addresses only, never old bytes.
        constexpr u32 GRAIN = 8;
        constexpr u32 FIRST_GLYPH = 3;
        constexpr u16 WARM_GLYPH = FIRST_GLYPH + 3 * GRAIN;
        const void *callerBase = nullptr;
        std::array<bool, 3 * GRAIN> startsAtCallerBase = {};
        const auto observe = [&](u16 glyph, std::span<const u8> pixels) {
            if (glyph == WARM_GLYPH) {
                callerBase = pixels.data();
            } else if (glyph >= FIRST_GLYPH && glyph < WARM_GLYPH) {
                startsAtCallerBase[glyph - FIRST_GLYPH] = pixels.data() == callerBase;
            }
        };

        // Overlap the first measure() of all three ranges, then render whole ranges in reverse order. With
        // shared scratch the last helper takes the caller's base first, without racing a resize on the caller.
        thread_local u32 participant = 3;    // Only the caller and the two designated helpers set labels 0..2.
        participant = 0;
        std::atomic<u32> measures = 0;
        std::array<u32, 3> entrants = {};
        const auto measureGate = [&](const fake_rasteriser_counters &counts) {
            if (callerBase == nullptr) {
                return true;
            }
            const u32 turn = measures.fetch_add(1);
            if (turn < entrants.size()) {
                entrants[turn] = participant;
            }
            if (turn < 2) {
                const u32 target = 1 + (2u - turn) * GRAIN;
                return waitUntil([&] { return counts.glyphsRendered.load() >= target; });
            }
            return !timedOut.load();
        };
        const scoped_fake_rasteriser fake(measureGate, observe);
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};
        const auto warm = run_frame(pool, family, keys_of(family, WARM_GLYPH, 1, 128.0f));
        REQUIRE(warm.size() == 1);
        REQUIRE(warm.front().status == glyph_lookup_status::CACHED);
        REQUIRE(callerBase != nullptr);
        const std::vector<glyph_key> keys = keys_of(family, FIRST_GLYPH, 3 * GRAIN, 16.0f);

        // Park the only worker. Each external waiter takes a queued range while waiting for this unrelated job.
        std::atomic<bool> parked = false;
        std::atomic<bool> release = false;
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 1;
        REQUIRE(jobs.start(desc).has_value());
        const core::jobs::job_handle blocker = jobs.schedule([&] {
            parked.store(true);
            static_cast<void>(waitUntil([&] { return release.load(); }));
        });
        const bool started = waitUntil([&] { return parked.load(); });
        const auto help = [&](u32 turn) {
            participant = turn;
            if (waitUntil([&] { return measures.load() >= turn; })) {
                jobs.wait(blocker);
            }
        };
        core::jobs::dedicated_thread first("glyph-first", [&](std::stop_token) { help(1); });
        core::jobs::dedicated_thread second("glyph-second", [&](std::stop_token) { help(2); });
        std::vector<glyph_lookup> answers = {};
        if (started) {
            answers = run_frame(pool, family, keys, &jobs);
        }
        release.store(true);
        first.join();
        second.join();
        jobs.wait(blocker);
        jobs.stop();

        REQUIRE_FALSE(timedOut.load());
        CHECK(entrants[0] == 0);
        CHECK(entrants[1] == 1);
        CHECK(entrants[2] == 2);
        CHECK(fake.counters().contextsCreated.load() == 3);
        CHECK(fake.counters().facesCreated.load() == 3);
        CHECK(fake.counters().concurrentUses.load() == 0);
        CHECK(fake.counters().glyphsRendered.load() == warm.size() + keys.size());
        REQUIRE(answers.size() == keys.size());
        for (usize index = 0; index < keys.size(); ++index) {
            CAPTURE(index);
            CHECK(startsAtCallerBase[index] == (index == 0));
            REQUIRE(answers[index].status == glyph_lookup_status::CACHED);
            const auto expected = fake_glyph_pixels(family.font_program(), raster_of(family, keys[index]));
            CHECK(pixels_at(pool, answers[index].placement) == expected);
        }
    }

    TEST_CASE("glyph_pool - placements, pages and statistics are the same at 0, 2 and 8 workers [parallel]") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());

        // Two pages: the second and third frames evict, the last mixes sizes and phases.
        std::vector<std::vector<glyph_key>> frames = {};
        frames.push_back(keys_of(family, 3, 60, 120.0f));
        frames.push_back(keys_of(family, 63, 60, 120.0f));
        frames.push_back(keys_of(family, 123, 40, 120.0f));
        std::vector<glyph_key> mixed = {};
        for (u16 glyph = 3; glyph < 120; ++glyph) {
            mixed.push_back(key_of(family, glyph, 12.0f + static_cast<f32>(glyph % 13), static_cast<u8>(glyph % 4)));
        }
        frames.push_back(mixed);

        const pool_trace inline_run = trace_frames(family, frames, 0);
        const pool_trace two = trace_frames(family, frames, 2);
        const pool_trace eight = trace_frames(family, frames, 8);
        REQUIRE(inline_run.stats.back().pageEvictions > 0);
        for (usize frame = 0; frame < frames.size(); ++frame) {
            CHECK(same_answers(inline_run.answers[frame], two.answers[frame]));
            CHECK(same_answers(inline_run.answers[frame], eight.answers[frame]));
        }
        CHECK(inline_run.stats == two.stats);
        CHECK(inline_run.stats == eight.stats);
        CHECK(inline_run.pages == two.pages);
        CHECK(inline_run.pages == eight.pages);
        CHECK(fake.counters().concurrentUses == 0);
    }

    TEST_CASE("glyph_pool - a font reloaded while its glyphs are requested keeps its old payload to the frame's end "
              "and draws the next frame as a cold pool does") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        conjure::testing::ligature_font_options kerned = {};
        kerned.kernPairs = conjure::testing::standard_kern_pairs(kerned);
        font_family before = fixture.family_of(make_ligature_font());
        const std::weak_ptr<const detail::font_family_data> beforePayload = before.data();
        glyph_pool pool = {};

        pool.begin_frame();
        const std::vector<glyph_key> beforeKeys = keys_of(before, 3, 6, 18.0f);
        for (const glyph_key &key : beforeKeys) {
            CHECK(pool.lookup(before, key).status == glyph_lookup_status::REQUESTED);
        }

        // The reload: the new payload replaces the old one, whose last holder outside the pool lets go mid-frame.
        const font_family after = fixture.family_of(make_ligature_font(kerned));
        before = font_family{};
        REQUIRE_FALSE(beforePayload.expired());
        pool.rasterise(nullptr);
        CHECK(fake.counters().facesLive == 1);
        CHECK_FALSE(beforePayload.expired());

        const std::vector<glyph_key> afterKeys = keys_of(after, 3, 6, 18.0f);
        const std::vector<glyph_lookup> answers = run_frame(pool, after, afterKeys);
        CHECK(beforePayload.expired());
        CHECK(fake.counters().facesCreated == 2);
        CHECK(fake.counters().facesLive == 1);

        glyph_pool cold = {};
        const std::vector<glyph_lookup> coldAnswers = run_frame(cold, after, afterKeys);
        for (usize glyph = 0; glyph < afterKeys.size(); ++glyph) {
            REQUIRE(answers[glyph].status == glyph_lookup_status::CACHED);
            REQUIRE(coldAnswers[glyph].status == glyph_lookup_status::CACHED);
            CHECK(pixels_at(pool, answers[glyph].placement) == pixels_at(cold, coldAnswers[glyph].placement));
        }
        CHECK(pixels_at(pool, answers[0].placement)
              != fake_glyph_pixels(make_ligature_font(), raster_of(after, afterKeys[0])));
    }

    TEST_CASE("glyph_pool - a 64 KiB scrolled text requests only the glyphs that show, and a full request list asks "
              "the rest next frame") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family =
          fixture.family_of(make_ligature_font(), R"("glyphs": {"sets": ["BASIC_LATIN"]})");
        std::string text = {};
        const std::string_view letters = "abcdefghijklmnopqrstuvwxyz0123456789 ";
        while (text.size() < 64u * 1024u) {
            text += letters;
        }
        text.resize(64u * 1024u);

        layout_cache cache(4);
        layout_request request = {};
        request.text = text;
        request.style.family = family;
        request.style.sizePx = 16.0f;
        core::result<laid_out_text> laid = cache.layout(request);
        CONJURE_REQUIRE_OK(laid);

        // A 400-pixel window scrolled 20,000 pixels in. Skipping the glyphs outside the clip is paint's half, tested
        // with paint; here the case filters them itself and checks the pool's half: each distinct glyph that shows is
        // rasterised once.
        constexpr f32 scroll = 20000.0f;
        constexpr f32 window = 400.0f;
        std::vector<glyph_key> shown = {};
        std::set<u16> distinct = {};
        for (const positioned_glyph &glyph : laid.value().glyphs) {
            if (glyph.penX + request.style.sizePx < scroll || glyph.penX > scroll + window) {
                continue;
            }
            shown.push_back(key_of(family, glyph.glyph, request.style.sizePx));
            distinct.insert(glyph.glyph);
        }
        REQUIRE(shown.size() < laid.value().glyphs.size() / 10);
        REQUIRE_FALSE(shown.empty());

        glyph_pool pool = {};
        static_cast<void>(run_frame(pool, family, shown));
        CHECK(pool.stats().glyphsRasterised == distinct.size());

        // Four requests a frame: the fifth distinct glyph is asked again next frame.
        glyph_pool_desc small = {};
        small.requestCapacity = 4;
        glyph_pool limited(small);
        const std::vector<glyph_key> five = keys_of(family, 3, 5, 16.0f);
        const std::vector<glyph_lookup> first = run_frame(limited, family, five);
        CHECK(first[3].status == glyph_lookup_status::CACHED);
        CHECK(first[4].status == glyph_lookup_status::REQUESTED);
        CHECK(limited.stats().glyphsRasterised == 4);
        const std::vector<glyph_lookup> second = run_frame(limited, family, five);
        CHECK(second[4].status == glyph_lookup_status::CACHED);
        CHECK(limited.stats().glyphsRasterised == 5);
    }

    TEST_CASE("glyph_pool - a glyph too large for a page draws the tofu box") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};
        conjure::testing::log_capture logs = {};

        const std::vector<glyph_key> keys = {key_of(family, 5, 800.0f)};
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::TOFU);
        CHECK(logs.contains(core::log_level::WARN, "does not fit a pool page"));
        CHECK(pool.page_count() == 0);
    }

    TEST_CASE("glyph_pool - a second rasterise() in a frame answers only the lookups made since the first") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.rasterisePerFrame = 2;
        glyph_pool pool(desc);

        pool.begin_frame();
        const glyph_lookup first = pool.lookup(family, key_of(family, 5, 20.0f));
        pool.rasterise(nullptr);
        const glyph_lookup firstDrawn = pool.result(first.request);
        REQUIRE(firstDrawn.status == glyph_lookup_status::CACHED);
        const glyph_lookup second = pool.lookup(family, key_of(family, 6, 20.0f));
        REQUIRE(second.status == glyph_lookup_status::REQUESTED);
        CHECK(pool.result(second.request).status == glyph_lookup_status::REQUESTED);
        pool.rasterise(nullptr);
        pool.rasterise(nullptr);
        CHECK(pool.result(first.request).placement == firstDrawn.placement);
        const glyph_lookup secondDrawn = pool.result(second.request);
        REQUIRE(secondDrawn.status == glyph_lookup_status::CACHED);
        CHECK(secondDrawn.placement != firstDrawn.placement);
        CHECK(pool.stats().glyphsRasterised == 2);
        CHECK(pool.stats().glyphsCached == 2);
        CHECK(fake.counters().glyphsRendered == 2);

        // Over budget, the first glyph at another size still finds its one cached size.
        pool.begin_frame();
        static_cast<void>(pool.lookup(family, key_of(family, 7, 20.0f)));
        static_cast<void>(pool.lookup(family, key_of(family, 8, 20.0f)));
        const glyph_lookup scaled = pool.lookup(family, key_of(family, 5, 30.0f));
        REQUIRE(scaled.status == glyph_lookup_status::FALLBACK);
        CHECK(scaled.placement == firstDrawn.placement);
        pool.rasterise(nullptr);
    }

    TEST_CASE("glyph_pool - the least recently drawn page is evicted, not one drawn this frame") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.pages = 2;
        glyph_pool pool(desc);

        // Six 300 px glyphs fill a page: the first frame fills page 0, the second page 1.
        const std::vector<glyph_key> older = keys_of(family, 10, 6, 300.0f);
        const std::vector<glyph_key> newer = keys_of(family, 30, 6, 300.0f);
        CHECK(run_frame(pool, family, older)[0].placement.page == 0);
        CHECK(run_frame(pool, family, newer)[0].placement.page == 1);

        // The older page is drawn again, so the newer one is the victim.
        std::vector<glyph_key> olderAndOne = older;
        olderAndOne.push_back(key_of(family, 40, 300.0f));
        const std::vector<glyph_lookup> answers = run_frame(pool, family, olderAndOne);
        REQUIRE(answers.back().status == glyph_lookup_status::CACHED);
        CHECK(answers.back().placement.page == 1);
        CHECK(pool.stats().pageEvictions == 1);

        pool.begin_frame();
        CHECK(pool.lookup(family, older[0]).status == glyph_lookup_status::CACHED);
        CHECK(pool.lookup(family, newer[0]).status == glyph_lookup_status::REQUESTED);
        pool.rasterise(nullptr);
    }

    TEST_CASE("glyph_pool - a pool keeps an uninstalled rasteriser's contexts and faces until its next begin_frame()") {
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        const std::shared_ptr<fake_glyph_rasteriser> fake = std::make_shared<fake_glyph_rasteriser>();
        detail::install_glyph_rasteriser(fake);
        glyph_pool pool = {};

        const std::vector<glyph_key> keys = {key_of(family, 5, 16.0f)};
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::CACHED);
        detail::install_glyph_rasteriser(nullptr);
        CHECK(fake->counters().contextsLive == 1);
        CHECK(fake->counters().facesLive == 1);

        pool.begin_frame();
        CHECK(fake->counters().contextsLive == 0);
        CHECK(fake->counters().facesLive == 0);
        CHECK(fake.use_count() == 1);
    }

    TEST_CASE("glyph_pool - a newly installed rasteriser is asked again for glyphs the old one refused") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool pool = {};
        conjure::testing::log_capture logs = {};

        const std::vector<glyph_key> keys = {key_of(family, FAKE_REFUSED_GLYPH, 16.0f)};
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::TOFU);
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::TOFU);
        CHECK(fake.counters().facesCreated == 1);

        const std::shared_ptr<fake_glyph_rasteriser> replacement = std::make_shared<fake_glyph_rasteriser>();
        detail::install_glyph_rasteriser(replacement);
        CHECK(run_frame(pool, family, keys)[0].status == glyph_lookup_status::TOFU);
        CHECK(replacement->counters().facesCreated == 1);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("glyph_pool - a page count past the largest is clamped, and zero counts are raised to one") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_pool_desc desc = {};
        desc.pages = 0xFFFFFFFFu;
        CHECK_NOTHROW(static_cast<void>(glyph_pool(desc)));

        glyph_pool_desc zero = {};
        zero.pages = 0;
        zero.rasterisePerFrame = 0;
        zero.requestCapacity = 0;
        glyph_pool pool(zero);
        const std::vector<glyph_key> keys = {key_of(family, 5, 16.0f), key_of(family, 6, 16.0f)};
        const std::vector<glyph_lookup> answers = run_frame(pool, family, keys);
        CHECK(answers[0].status == glyph_lookup_status::CACHED);
        CHECK(answers[1].status == glyph_lookup_status::REQUESTED);
        CHECK(pool.page_count() == 1);
    }

    TEST_CASE("glyph_pool - the engine font rasterised by conjure_freetype matches the committed glyph hashes") {
        const scoped_freetype_component component = {};
        text_import_fixture fixture = {};
        const std::vector<std::byte> inter = engine_font_regular();
        core::result<opentype_font> parsed = opentype_font::parse(std::vector<std::byte>(inter));
        CONJURE_REQUIRE_OK(parsed);
        const font_family family = fixture.family_of(inter);
        glyph_pool pool = {};

        std::vector<glyph_key> keys = {};
        for (const hashed_glyph &glyph : HASHED_GLYPHS) {
            keys.push_back(key_of(family, parsed.value().glyph_for(glyph.character), glyph.sizePx, glyph.phase));
        }
        const std::vector<glyph_lookup> answers = run_frame(pool, family, keys);

        core::vfs::native_file_system data(CONJURE_TEST_TEXT_DATA_DIRECTORY, true);
        core::result<std::vector<std::byte>> committed = data.read_file("dynamic_glyph_hashes.json");
        CONJURE_REQUIRE_OK(committed);
        const std::string text(reinterpret_cast<const char *>(committed.value().data()), committed.value().size());
        core::result<core::json::document> document = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(document);
        const core::json::value hashes = document.value().root()["glyphs"];
        REQUIRE(hashes.is_object());
        CHECK(hashes.size() == std::size(HASHED_GLYPHS));

        for (usize index = 0; index < std::size(HASHED_GLYPHS); ++index) {
            const hashed_glyph &glyph = HASHED_GLYPHS[index];
            CAPTURE(glyph.name);
            REQUIRE(answers[index].status == glyph_lookup_status::CACHED);
            const std::string computed = std::format("fnv1a64:{:016x}", glyph_hash(pool, answers[index].placement));
            const std::string expected =
              hashes.contains(glyph.name) ? std::string(hashes[glyph.name].as_string()) : std::string();
            CHECK_MESSAGE(computed == expected, "\"" << glyph.name << "\": \"" << computed << "\"");
        }
    }

    TEST_CASE("glyph_pool - with conjure_freetype a warm frame allocates nothing, and a cold one counts FreeType's "
              "memory") {
        text_import_fixture fixture = {};
        const std::vector<std::byte> inter = engine_font_regular();
        const font_family family = fixture.family_of(inter);
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        REQUIRE(jobs.start(desc).has_value());
        const std::vector<glyph_key> keys = keys_of(family, 40, 60, 18.0f);

        // The same cold frame and one worker's context and face, first with the fake rasteriser (after a frame that
        // warms the job system), then with the component: what the component's counts exceed the fake's by is
        // FreeType's memory, which the engine counts through core::memory.
        cold_counts fake = {};
        {
            const scoped_fake_rasteriser installed = {};
            static_cast<void>(cold_counts_of(family, keys, inter, jobs));
            fake = cold_counts_of(family, keys, inter, jobs);
        }
        const scoped_freetype_component component = {};
        const cold_counts freetype = cold_counts_of(family, keys, inter, jobs);
        CAPTURE(fake.frame);
        CAPTURE(fake.worker);
        CAPTURE(freetype.frame);
        CAPTURE(freetype.worker);
        // FreeType's library and face for one worker, beyond the fake's context and face.
        REQUIRE(freetype.worker > fake.worker + 10);
        const u64 freetypeShare = freetype.worker - fake.worker;
        // The cold frame creates at least one worker's context and face.
        CHECK(freetype.frame >= fake.frame + freetypeShare);

        glyph_pool pool = {};
        static_cast<void>(run_frame(pool, family, keys, &jobs));
        REQUIRE(pool.stats().glyphsCached == 60);

        std::vector<glyph_lookup> answers(keys.size());
        conjure::testing::allocation_scope scope = {};
        pool.begin_frame();
        for (usize key = 0; key < keys.size(); ++key) {
            answers[key] = pool.lookup(family, keys[key]);
        }
        pool.rasterise(&jobs);
        const u64 allocations = scope.allocation_count();
        CHECK(allocations == 0);
        for (const glyph_lookup &answer : answers) {
            CHECK(answer.status == glyph_lookup_status::CACHED);
        }
        jobs.stop();
    }
}
