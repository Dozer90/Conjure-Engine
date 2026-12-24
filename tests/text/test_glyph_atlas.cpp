#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "text_test_support.h"

#include "conjure/text/glyph_atlas.h"
#include "conjure/text/glyph_pool.h"

#include "conjure/core/log.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// glyph_atlas.h (docs/design/19_ui_system.md 12.1.3, 12.1.7): the view of a baked family's pages; the bucket a RASTER
// family draws a size from, its scale and when that is a miss; an SDF family's scale and edge gain at every size; and
// the pool's count and single warning for the misses. The fake rasteriser bakes the families.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::glyph_id;
using conjure::testing::ligature_glyph;
using conjure::testing::make_ligature_font;

namespace {

    // Buckets of 10, 20 and 40 px; four phases at 10 px only.
    constexpr std::string_view ATLAS_RASTER =
      R"("render": {"mode": "RASTER", "raster": {"sizes": [10, 20, 40], "scales": [1]}, "subpixelBelowPx": 16})";
    constexpr std::string_view ATLAS_SDF = R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 32, "spreadPx": 8}})";

    constexpr u16 ATLAS_LETTER = glyph_id(ligature_glyph::LETTER_A);
}

TEST_SUITE("text/glyph_atlas") {

    TEST_CASE("glyph_atlas - a DYNAMIC family, the tofu family and no family have no pages") {
        text_import_fixture fixture = {};
        const font_family dynamic = fixture.family_of(make_ligature_font());
        const glyph_atlas tofu(font_family::create_fallback());
        for (const glyph_atlas &atlas : {glyph_atlas(), glyph_atlas(dynamic), tofu}) {
            CHECK(atlas.empty());
            CHECK(atlas.page_size() == 0);
            CHECK(atlas.page_count() == 0);
            CHECK(atlas.page_pixels(0).empty());
            CHECK(atlas.size_at(20.0f) == glyph_atlas_size{});
            CHECK_FALSE(atlas.find({}, ATLAS_LETTER).has_value());
        }
    }

    TEST_CASE("glyph_atlas - the pages hold the baked images, and outlive the family they came from") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const std::vector<std::byte> face = make_ligature_font();
        glyph_atlas atlas = {};
        {
            const font_family family = fixture.family_of(face, ATLAS_RASTER);
            atlas = glyph_atlas(family);
        }
        REQUIRE_FALSE(atlas.empty());
        CHECK(atlas.page_size() == DEFAULT_ATLAS_PAGE_SIZE);
        REQUIRE(atlas.page_count() == 1);
        const std::span<const u8> page = atlas.page_pixels(0);
        REQUIRE(page.size() == usize{DEFAULT_ATLAS_PAGE_SIZE} * DEFAULT_ATLAS_PAGE_SIZE);
        CHECK(atlas.page_pixels(1).empty());

        const std::optional<glyph_placement> place = atlas.find(atlas.size_at(20.0f), ATLAS_LETTER);
        REQUIRE(place.has_value());
        std::vector<u8> pixels = {};
        for (usize row = 0; row < place->height; ++row) {
            const usize start = (place->y + row) * atlas.page_size() + place->x;
            const std::span<const u8> line = page.subspan(start, place->width);
            pixels.insert(pixels.end(), line.begin(), line.end());
        }
        CHECK(pixels == fake_glyph_pixels(face, {.glyph = ATLAS_LETTER, .sizePx = 20.0f}));
    }

    TEST_CASE("glyph_atlas - a RASTER family draws from the smallest bucket at or above the size, else its largest") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas atlas(fixture.family_of(make_ligature_font(), ATLAS_RASTER));

        // A bucket's own size, to the quarter pixel: the image as it is, with the phases it was baked at.
        for (const f32 exact : {10.0f, 9.9f, 10.12f}) {
            CAPTURE(exact);
            const glyph_atlas_size size = atlas.size_at(exact);
            CHECK(size.bucket == 0);
            CHECK(size.scale == 1.0f);
            CHECK(size.phases == GLYPH_SUBPIXEL_PHASES);
            CHECK(size.snapsPen);
            CHECK_FALSE(size.miss);
            CHECK(atlas.find(size, ATLAS_LETTER, 3).has_value());
        }
        const glyph_atlas_size twenty = atlas.size_at(20.0f);
        CHECK(twenty.bucket == 1);
        CHECK(twenty.bucketQuarterPx == 80);
        CHECK(twenty.phases == 1);
        CHECK(atlas.find(twenty, ATLAS_LETTER).has_value());
        CHECK_FALSE(atlas.find(twenty, ATLAS_LETTER, 1).has_value());

        // Past a bucket by a quarter pixel, by more, between two and past the last one.
        const glyph_atlas_size justPast = atlas.size_at(10.25f);
        CHECK(justPast.bucket == 0);
        CHECK(justPast.scale == doctest::Approx(1.025f));
        CHECK(justPast.phases == 1);
        CHECK_FALSE(justPast.snapsPen);
        CHECK_FALSE(justPast.miss);
        const glyph_atlas_size past = atlas.size_at(10.5f);
        CHECK(past.bucket == 1);
        CHECK(past.miss);
        const glyph_atlas_size between = atlas.size_at(30.0f);
        CHECK(between.bucket == 2);
        CHECK(between.scale == doctest::Approx(0.75f));
        CHECK(between.phases == 1);
        CHECK_FALSE(between.snapsPen);
        CHECK(between.miss);
        const glyph_atlas_size large = atlas.size_at(100.0f);
        CHECK(large.bucket == 2);
        CHECK(large.scale == doctest::Approx(2.5f));
        CHECK(large.miss);
        const glyph_atlas_size tiny = atlas.size_at(1.0f);
        CHECK(tiny.bucket == 0);
        CHECK(tiny.scale == doctest::Approx(0.1f));

        // A quarter pixel off a bucket is no miss, on either side of it.
        const glyph_atlas_size below = atlas.size_at(19.75f);
        CHECK(below.bucket == 1);
        CHECK(below.scale == doctest::Approx(0.9875f));
        CHECK_FALSE(below.miss);
        CHECK_FALSE(atlas.size_at(40.25f).miss);
        CHECK(atlas.size_at(40.5f).miss);
    }

    TEST_CASE("glyph_atlas - a size at a window's scale finds the bucket baked for it, though the two round apart") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas atlas(fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [128], "scales": [1.333, 2]}}, )"
          R"("glyphs": {"sets": [], "ranges": [[97, 97]]})"
        ));
        // 2560 x 1440 over a design of 1920 x 1080. The bake rounds 170.624 px to 682 quarters, the text 170.667 to
        // 683.
        const glyph_atlas_size title = atlas.size_at(128.0f * (1440.0f / 1080.0f));
        CHECK(title.bucket == 0);
        CHECK(title.bucketQuarterPx == 682);
        CHECK_FALSE(title.miss);
        CHECK(atlas.size_at(256.0f).bucket == 1);
    }

    TEST_CASE("glyph_atlas - the default scales hold every size a common window draws text at") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas atlas(fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [18, 40]}})"
        ));
        // A new project's window is 1600 x 900.
        for (const f32 windowHeight : {720.0f, 900.0f, 1080.0f, 1440.0f, 2160.0f}) {
            for (const f32 sizePx : {18.0f, 40.0f}) {
                CAPTURE(windowHeight);
                CAPTURE(sizePx);
                CHECK_FALSE(atlas.size_at(sizePx * (windowHeight / 1080.0f)).miss);
            }
        }
    }

    TEST_CASE("glyph_atlas - a pixel font keeps to whole pixels at every scale") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas atlas(fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [8], "scales": [1], "antialias": false}})"
        ));
        for (const f32 sizePx : {8.0f, 16.0f, 24.0f}) {
            CAPTURE(sizePx);
            const glyph_atlas_size size = atlas.size_at(sizePx);
            CHECK(size.scale == sizePx / 8.0f);
            CHECK(size.phases == 1);
            CHECK(size.snapsPen);
        }
    }

    TEST_CASE("glyph_atlas - a pixel font is sampled nearest at whole-number ratios, and nothing else is") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas pixels(fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [6, 8], "scales": [1], "antialias": false}})"
        ));
        CHECK(pixels.size_at(8.0f).nearest);
        // To within what the quarter pixels round away: the scale is then the whole number itself.
        for (const f32 sizePx : {24.0f, 23.9f, 24.25f, 18.0f * (1440.0f / 1080.0f)}) {
            CAPTURE(sizePx);
            const glyph_atlas_size size = pixels.size_at(sizePx);
            CHECK(size.nearest);
            CHECK_FALSE(size.miss);                 // sharp, so there is nothing to report
            CHECK(size.scale == 3.0f);
            CHECK(size.bucketQuarterPx == 32);
        }
        // Between whole numbers, on either side of one, and smaller than the image: bilinear. 12 px is twice the
        // smaller bucket, but text past the largest draws from the largest.
        for (const f32 sizePx : {12.0f, 15.5f, 16.5f, 20.0f, 7.0f, 4.0f}) {
            CAPTURE(sizePx);
            const glyph_atlas_size size = pixels.size_at(sizePx);
            CHECK_FALSE(size.nearest);
            CHECK(size.miss);
            CHECK(size.scale == doctest::Approx(sizePx / (static_cast<f32>(size.bucketQuarterPx) * 0.25f)));
        }

        // A bucket baked at a window's scale is itself rounded: 16 px at 1.333 is 85 quarters, and text of 32, 48 and
        // 64 px in a window of 2560 x 1440 is 171, 256 and 341.
        const glyph_atlas scaled(fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [16], "scales": [1, 1.333], "antialias": false}})"
        ));
        for (const u32 multiple : {1u, 2u, 3u, 4u}) {
            CAPTURE(multiple);
            const glyph_atlas_size size = scaled.size_at(static_cast<f32>(16 * multiple) * (1440.0f / 1080.0f));
            CHECK(size.bucketQuarterPx == 85);
            CHECK(size.nearest);
            CHECK_FALSE(size.miss);
            CHECK(size.scale == static_cast<f32>(multiple));
        }
        // A quarter pixel off the bucket the ratio is 1, and so is the scale.
        const glyph_atlas_size offByOne = scaled.size_at(21.5f);
        CHECK(offByOne.bucketQuarterPx == 85);
        CHECK(offByOne.nearest);
        CHECK(offByOne.scale == 1.0f);

        const glyph_atlas smooth(fixture.family_of(make_ligature_font(), ATLAS_RASTER));
        const glyph_atlas field(fixture.family_of(make_ligature_font(), ATLAS_SDF));
        for (const f32 sizePx : {32.0f, 40.0f, 64.0f, 80.0f}) {
            CAPTURE(sizePx);
            CHECK_FALSE(smooth.size_at(sizePx).nearest);
            CHECK_FALSE(field.size_at(sizePx).nearest);
        }
    }

    TEST_CASE("glyph_atlas - an SDF family draws every size from its one bake with the edge gain of its scale") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const glyph_atlas atlas(fixture.family_of(make_ligature_font(), ATLAS_SDF));
        for (const f32 sizePx : {7.0f, 32.0f, 200.0f}) {
            CAPTURE(sizePx);
            const glyph_atlas_size size = atlas.size_at(sizePx);
            CHECK(size.bucket == 0);
            CHECK(size.bucketQuarterPx == 128);
            CHECK(size.scale == doctest::Approx(sizePx / 32.0f));
            // 128 steps of the field are 8 bake pixels, so one step is this much of a target pixel.
            CHECK(size.edgeGain == doctest::Approx(8.0f * sizePx / 32.0f / 128.0f));
            CHECK_FALSE(size.snapsPen);
            CHECK_FALSE(size.miss);
            CHECK(atlas.find(size, ATLAS_LETTER).has_value());
        }
        const std::optional<glyph_placement> space =
          atlas.find(atlas.size_at(32.0f), glyph_id(ligature_glyph::SPACE));
        REQUIRE(space.has_value());
        CHECK(space->width == 0);
        // The fake refuses '!', so the bake has no image of it; 0x0301 is not among the characters.
        CHECK_FALSE(atlas.find(atlas.size_at(32.0f), FAKE_REFUSED_GLYPH).has_value());
        CHECK_FALSE(atlas.find(atlas.size_at(32.0f), glyph_id(ligature_glyph::MARK)).has_value());
        // A style without a face draws with the regular one's glyphs.
        CHECK(
          atlas.find(atlas.size_at(32.0f), ATLAS_LETTER, 0, font_face_style::BOLD) ==
          atlas.find(atlas.size_at(32.0f), ATLAS_LETTER)
        );
    }

    TEST_CASE("glyph_atlas - choosing a size and finding a glyph allocate nothing") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font(), ATLAS_RASTER);
        CONJURE_CHECK_NO_ALLOCATIONS([&family]() {
            const glyph_atlas atlas(family);
            static_cast<void>(atlas.find(atlas.size_at(13.0f), ATLAS_LETTER));
        }());
    }

    TEST_CASE("glyph_pool - a scale miss counts each time and warns once for each family, face and bucket") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font(), ATLAS_RASTER);
        const font_family reloaded = fixture.family_of(make_ligature_font(), ATLAS_RASTER);
        const conjure::testing::log_capture logs = {};
        glyph_pool pool = {};
        for (u32 frame = 0; frame < 3; ++frame) {
            pool.begin_frame();
            pool.report_scale_miss(family, 80, 15.0f);
            // No bold face: the text draws in the regular one, whose bucket was reported.
            pool.report_scale_miss(family, 80, 15.0f, font_face_style::BOLD);
        }
        CHECK(pool.stats().rasterScaleMisses == 6);
        // A Distribution build counts, and reports nothing.
        CHECK(logs.count(core::log_level::WARN) == reports(1));
        for (const std::string_view part : {"RASTER_SCALE_MISS", "15 px", "20 px"}) {
            CAPTURE(part);
            CHECK(logs.contains(core::log_level::WARN, part) == (reports(1) == 1));
        }

        pool.report_scale_miss(family, 160, 30.0f);
        CHECK(logs.count(core::log_level::WARN) == reports(2));
        // A reload may have changed the sizes, so its payload reports anew.
        pool.report_scale_miss(reloaded, 80, 15.0f);
        CHECK(logs.count(core::log_level::WARN) == reports(3));
    }
}
