#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "freetype_test_support.h"
#include "text_test_support.h"

#include "text/font_family_data.h"
#include "text/glyph_bake.h"
#include "text/glyph_rasteriser.h"

#include "conjure/text/font_document.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/opentype_font.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The bake of RASTER and SDF families (text/glyph_bake.h; docs/design/19_ui_system.md 12.1.3 to 12.1.5): what a baked
// payload holds, that its images are the ones the rasteriser draws, its sizes, its failures, and that threads change
// nothing. The cases that look at pixels use the build's FreeType component, the others the fake rasteriser.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::glyph_id;
using conjure::testing::ligature_font_options;
using conjure::testing::ligature_glyph;
using conjure::testing::make_ligature_font;
using conjure::testing::overlap_glyph;
using conjure::testing::overlap_glyph_id;
using conjure::testing::standard_kern_pairs;
using conjure::testing::stress_glyph;
using conjure::testing::stress_glyph_id;

namespace {

    [[nodiscard]] bool has_text(std::string_view text, std::string_view part) {
        return text.find(part) != std::string_view::npos;
    }

    [[nodiscard]] std::vector<std::byte> baked_font() {
        ligature_font_options options = {};
        options.outlineGlyphs = true;
        options.kernPairs = standard_kern_pairs(options);
        return make_ligature_font(options);
    }

    // The atlas of a baked family, which must have one.
    [[nodiscard]] const detail::font_atlas_data &atlas_of(const font_family &family) {
        REQUIRE(family.data() != nullptr);
        REQUIRE(family.data()->atlas.pageSize != 0);
        return family.data()->atlas;
    }

    // The bytes of an image in its page, rows top first.
    [[nodiscard]] std::vector<u8> image_pixels(const detail::font_atlas_data &atlas, const glyph_placement &place) {
        std::vector<u8> pixels = {};
        const usize pageStart = place.page * atlas.page_bytes();
        for (usize row = 0; row < place.height; ++row) {
            for (usize column = 0; column < place.width; ++column) {
                pixels.push_back(atlas.pixels.at(pageStart + (place.y + row) * atlas.pageSize + place.x + column));
            }
        }
        return pixels;
    }

    // A face of the installed rasteriser with the context it lives in.
    struct raster_face {
        std::shared_ptr<detail::glyph_rasteriser> rasteriser = {};
        std::unique_ptr<detail::glyph_rasteriser_context> context = {};
        std::unique_ptr<detail::glyph_face> face = {};

        explicit raster_face(std::span<const std::byte> program) :
            rasteriser(detail::installed_glyph_rasteriser()) {
            REQUIRE(rasteriser != nullptr);
            core::result<std::unique_ptr<detail::glyph_rasteriser_context>> made = rasteriser->create_context();
            CONJURE_REQUIRE_OK(made);
            context = std::move(made).value();
            core::result<std::unique_ptr<detail::glyph_face>> opened = context->create_face(program);
            CONJURE_REQUIRE_OK(opened);
            face = std::move(opened).value();
        }

        [[nodiscard]] std::vector<u8> draw(
          const detail::glyph_raster_request &request,
          detail::glyph_image_info &outImage
        ) {
            const core::result<detail::glyph_image_info> image = face->measure(request);
            CONJURE_REQUIRE_OK(image);
            outImage = image.value();
            std::vector<u8> pixels(static_cast<usize>(outImage.width) * outImage.height);
            CONJURE_REQUIRE_OK(face->render(request, pixels));
            return pixels;
        }
    };

    // How many pixels of an SDF family's image are on the wrong side of the outline: all ink and below 128, or without
    // ink and above it.
    [[nodiscard]] usize wrong_side(const font_family &family, std::span<const std::byte> program, u16 glyph) {
        const detail::font_atlas_data &atlas = atlas_of(family);
        const glyph_placement *place = atlas.find({.glyph = glyph});
        REQUIRE(place != nullptr);
        const std::vector<u8> field = image_pixels(atlas, *place);

        raster_face drawn(program);
        detail::glyph_raster_request request = {};
        request.glyph = glyph;
        request.sizePx = static_cast<f32>(atlas.bucketsQuarterPx.at(0)) * 0.25f;
        request.hinting = font_hinting::NONE;
        detail::glyph_image_info image = {};
        const std::vector<u8> coverage = drawn.draw(request, image);
        REQUIRE(image.width + 2 * atlas.spreadPx == place->width);
        REQUIRE(image.height + 2 * atlas.spreadPx == place->height);
        usize wrong = 0;
        for (usize y = 0; y < image.height; ++y) {
            for (usize x = 0; x < image.width; ++x) {
                const u8 covered = coverage.at(y * image.width + x);
                const u8 value = field.at((y + atlas.spreadPx) * place->width + atlas.spreadPx + x);
                wrong += (covered == 255 && value < 128) || (covered == 0 && value > 128) ? usize{1} : usize{0};
            }
        }
        return wrong;
    }

    // The error of importing "assets/fonts/test.font.json" with these members.
    [[nodiscard]] core::error import_error(text_import_fixture &fixture, std::string_view members) {
        fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", members));
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        REQUIRE_FALSE(imported.has_value());
        return imported.get_error();
    }

    // A rasteriser that opens no font program, and counts the tries.
    class refusing_rasteriser final : public detail::glyph_rasteriser {
        public:
            u32 opened = 0;

        private:
            class context final : public detail::glyph_rasteriser_context {
                private:
                    u32 &mOpened;

                public:
                    explicit context(u32 &opened) noexcept :
                        mOpened(opened) {}

                public:
                    core::result<std::unique_ptr<detail::glyph_face>> create_face(std::span<const std::byte>) override {
                        ++mOpened;
                        return core::error(core::error_code::INVALID_ARGUMENT, "no font program is good enough");
                    }
            };

        public:
            core::result<std::unique_ptr<detail::glyph_rasteriser_context>> create_context() override {
                return std::unique_ptr<detail::glyph_rasteriser_context>(std::make_unique<context>(opened));
            }
    };

    constexpr std::string_view RASTER_MEMBERS =
      R"("render": {"mode": "RASTER", "raster": {"sizes": [10, 24], "scales": [1]}, "subpixelBelowPx": 12})";
    constexpr std::string_view SDF_MEMBERS = R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 50, "spreadPx": 6}})";

    // Copies a mutation loop tries.
    constexpr u32 BAKE_MUTATED_COPIES = 10000;

    // xorshift64: the same mutations on every platform and run.
    [[nodiscard]] u64 bake_random(u64 &state) noexcept {
        state ^= state << 13u;
        state ^= state >> 7u;
        state ^= state << 17u;
        return state;
    }
}

TEST_SUITE("text/glyph_bake") {

    TEST_CASE("glyph_bake - a baked family has a DYNAMIC one's metrics, its glyph images and no font program") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> face = baked_font();
        text_import_fixture fixture = {};
        const font_family live = fixture.family_of(face);
        for (const std::string_view members : {RASTER_MEMBERS, SDF_MEMBERS}) {
            CAPTURE(members);
            const font_family baked = fixture.family_of(face, members);
            CHECK(fixture.warnings.empty());
            CHECK(baked.mode() != font_render_mode::DYNAMIC);
            CHECK(baked.font_program().empty());

            // Text is as wide and as high whatever draws it, so changing the mode moves nothing on a screen.
            const line_metrics expected = live.metrics_at(17.0f);
            const line_metrics metrics = baked.metrics_at(17.0f);
            CHECK(metrics.ascender == expected.ascender);
            CHECK(metrics.descender == expected.descender);
            CHECK(metrics.lineHeight == expected.lineHeight);
            CHECK(baked.units_per_em() == live.units_per_em());
            for (const char32_t character : std::u32string_view(U" !-.=><a0xov")) {
                const u16 glyph = live.glyph_for(character);
                CAPTURE(glyph);
                REQUIRE(glyph != 0);
                CHECK(baked.glyph_for(character) == glyph);
                CHECK(baked.advance(glyph) == live.advance(glyph));
                for (const char32_t next : std::u32string_view(U"a0xov")) {
                    const u16 right = live.glyph_for(next);
                    CHECK(baked.kerning(glyph, right) == live.kerning(glyph, right));
                }
                CHECK(atlas_of(baked).find({.glyph = glyph}) != nullptr);
            }
            // The missing glyph is always there; a glyph no listed character draws is not.
            CHECK(atlas_of(baked).find({.glyph = 0}) != nullptr);
            CHECK(atlas_of(baked).find({.glyph = glyph_id(ligature_glyph::MARK)}) == nullptr);
        }

        // Not a byte run of the font is in the payload.
        fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", SDF_MEMBERS));
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> &payload = imported.value().assets.at(0).payload;
        const std::span<const std::byte> header = std::span<const std::byte>(face).first(64);
        CHECK(std::search(payload.begin(), payload.end(), header.begin(), header.end()) == payload.end());
    }

    TEST_CASE("glyph_bake - a RASTER family holds the pixels a DYNAMIC one draws, a phase each below the threshold") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> face = baked_font();
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(face, RASTER_MEMBERS);
        const detail::font_atlas_data &atlas = atlas_of(family);
        CHECK(atlas.bucketsQuarterPx == std::vector<u16>{40, 96});
        CHECK(atlas.spreadPx == 0);

        // 10 px is below the family's threshold of 12 px, 24 px is not. 13 glyphs: 12 characters' and the missing one.
        CHECK(atlas.images.size() == 13 * (GLYPH_SUBPIXEL_PHASES + 1));
        raster_face drawn(face);
        for (const detail::font_atlas_image &baked : atlas.images) {
            CAPTURE(baked.key.glyph);
            CAPTURE(baked.key.bucket);
            CAPTURE(static_cast<u32>(baked.key.phase));
            detail::glyph_raster_request request = {};
            request.glyph = baked.key.glyph;
            request.sizePx = static_cast<f32>(atlas.bucketsQuarterPx.at(baked.key.bucket)) * 0.25f;
            request.offsetX = static_cast<f32>(baked.key.phase) * 0.25f;
            detail::glyph_image_info image = {};
            const std::vector<u8> pixels = drawn.draw(request, image);
            CHECK(baked.placement.width == image.width);
            CHECK(baked.placement.height == image.height);
            CHECK(baked.placement.bearingX == image.bearingX);
            CHECK(baked.placement.bearingY == image.bearingY);
            CHECK(image_pixels(atlas, baked.placement) == pixels);
        }
        // A space has an answer, and nothing to draw.
        const glyph_placement *space = atlas.find({.glyph = glyph_id(ligature_glyph::SPACE)});
        REQUIRE(space != nullptr);
        CHECK(*space == glyph_placement{});
    }

    TEST_CASE("glyph_bake - antialias false leaves coverage of 0 and 255, and one phase") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> face = baked_font();
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          face,
          R"("render": {"mode": "RASTER", "raster": {"sizes": [11], "scales": [1], "antialias": false}})"
        );
        const detail::font_atlas_data &atlas = atlas_of(family);
        CHECK_FALSE(atlas.antialias);
        CHECK(atlas.images.size() == 13);
        CHECK(std::ranges::count(atlas.pixels, u8{255}) > 0);
        CHECK(std::ranges::all_of(atlas.pixels, [](u8 value) { return value == 0 || value == 255; }));

        // Half a pixel's coverage is where ink starts.
        raster_face drawn(face);
        detail::glyph_raster_request request = {};
        request.glyph = family.glyph_for(U'o');
        request.sizePx = 11.0f;
        detail::glyph_image_info image = {};
        std::vector<u8> expected = drawn.draw(request, image);
        REQUIRE(std::ranges::any_of(expected, [](u8 value) { return value != 0 && value != 255; }));
        for (u8 &value : expected) {
            value = value >= 128 ? u8{255} : u8{0};
        }
        const glyph_placement *place = atlas.find({.glyph = request.glyph});
        REQUIRE(place != nullptr);
        CHECK(image_pixels(atlas, *place) == expected);
    }

    TEST_CASE("glyph_bake - a distance field is 128 on the outline and gains 128 a spread towards the inside") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> face = baked_font();
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(face, SDF_MEMBERS);
        const detail::font_atlas_data &atlas = atlas_of(family);
        CHECK(family.hinting() == font_hinting::NONE);
        CHECK(atlas.spreadPx == 6);
        CHECK(atlas.bucketsQuarterPx == std::vector<u16>{200});

        // At an em of 50 px the letter is a box from 5 to 25 px and 0 to 30 px high; the spread goes all round it.
        const glyph_placement *place = atlas.find({.glyph = glyph_id(ligature_glyph::LETTER_A)});
        REQUIRE(place != nullptr);
        CHECK(place->width == 20 + 2 * 6);
        CHECK(place->height == 30 + 2 * 6);
        CHECK(place->bearingX == 5 - 6);
        CHECK(place->bearingY == 30 + 6);
        const std::vector<u8> field = image_pixels(atlas, *place);
        const usize middleRow = static_cast<usize>(place->height) / 2;
        for (usize column = 0; column < 12; ++column) {
            CAPTURE(column);
            const f32 inside = static_cast<f32>(column) + 0.5f - 6.0f;
            const f32 expected = 128.0f + inside * 128.0f / 6.0f;
            const f32 value = static_cast<f32>(field.at(middleRow * place->width + column));
            CHECK(value >= expected - 2.0f);
            CHECK(value <= expected + 2.0f);
        }
        for (const char32_t character : std::u32string_view(U"-a.ov")) {
            CAPTURE(static_cast<u32>(character));
            CHECK(wrong_side(family, face, family.glyph_for(character)) == 0);
        }
    }

    TEST_CASE("glyph_bake - contours that overlap are baked right, and a glyph no field shows right warns") {
        const scoped_freetype_component component = {};
        ligature_font_options options = {};
        options.overlapGlyphs = true;
        const std::vector<std::byte> face = make_ligature_font(options);
        const u16 cross = overlap_glyph_id(options, overlap_glyph::CROSS);
        const u16 dot = overlap_glyph_id(options, overlap_glyph::DOT_IN_RING);

        // Each of the two ways FreeType makes a field gets one of these wrong.
        raster_face drawn(face);
        for (const bool joined : {false, true}) {
            CAPTURE(joined);
            detail::glyph_sdf_request request = {};
            request.glyph = joined ? dot : cross;
            request.emPx = 50.0f;
            request.joinContours = joined;
            const core::result<detail::glyph_image_info> image = drawn.face->measure_sdf(request);
            CONJURE_REQUIRE_OK(image);
            const usize width = image.value().width;
            std::vector<u8> field(width * image.value().height);
            CONJURE_REQUIRE_OK(drawn.face->render_sdf(request, field));
            // Beside the crossing, inside one bar and outside the other; or the middle of the square in the ring.
            const usize x = static_cast<usize>((joined ? 15 : 18) - image.value().bearingX);
            const usize y = static_cast<usize>(image.value().bearingY - 1 - 15);
            CHECK(field.at(y * width + x) < 128);
        }

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          face,
          R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 50}}, )"
          R"("glyphs": {"sets": [], "ranges": [[43, 43], [64, 64]]})"
        );
        CHECK(fixture.warnings.empty());
        CHECK(wrong_side(family, face, cross) == 0);
        CHECK(wrong_side(family, face, dot) == 0);

        const font_family flawed = fixture.family_of(
          face,
          R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 50}}, "glyphs": {"sets": [], "ranges": [[35, 43]]})"
        );
        CHECK(atlas_of(flawed).find({.glyph = overlap_glyph_id(options, overlap_glyph::CROSS_IN_RING)}) != nullptr);
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(has_text(fixture.warnings[0], "1 glyph(s) of faces.regular 'face.ttf'"));
        CHECK(has_text(fixture.warnings[0], "the first U+0023"));
    }

    TEST_CASE("glyph_bake - AUTO sizes and extra characters come from the glyph list, and 16 px stands in for it") {
        const scoped_fake_rasteriser fake = {};
        ligature_font_options options = {};
        options.extraCharacters = {{u'Ж', glyph_id(ligature_glyph::MARK)}};
        const std::vector<std::byte> face = make_ligature_font(options);
        const u16 listedGlyph = glyph_id(ligature_glyph::MARK);
        // Of one character, so that the glyph the fake refuses is not among them and warns of nothing.
        constexpr std::string_view AUTO_RENDER = R"("render": {"mode": "RASTER", "raster": {"scales": [1, 2]}}, )";
        const std::string automatic = std::string(AUTO_RENDER) + R"("glyphs": {"sets": [], "ranges": [[97, 97]]})";
        text_import_fixture fixture = {};

        // No list yet: the project draws no text with the family, so there is nothing to warn about.
        const font_family unlisted = fixture.family_of(face, automatic);
        CHECK(fixture.warnings.empty());
        CHECK(atlas_of(unlisted).bucketsQuarterPx == std::vector<u16>{64, 128});
        CHECK(atlas_of(unlisted).find({.glyph = listedGlyph}) == nullptr);

        fixture.write(
          "assets/fonts/test.glyphs.json",
          R"({"format": "conjure.font_glyphs", "version": 1, "characters": [1046], "sizesPx": [9, 18]})"
        );
        const font_family listed = fixture.family_of(face, automatic);
        CHECK(atlas_of(listed).bucketsQuarterPx == std::vector<u16>{36, 72, 144});
        CHECK(listed.glyph_for(U'Ж') == listedGlyph);
        for (u16 bucket = 0; bucket < 3; ++bucket) {
            CHECK(atlas_of(listed).find({.bucket = bucket, .glyph = listedGlyph}) != nullptr);
        }

        // A document that takes no list never gets sizes from one.
        const std::string closed =
          std::string(AUTO_RENDER) + R"("glyphs": {"sets": [], "ranges": [[97, 97]], "closure": false})";
        const font_family alone = fixture.family_of(face, closed);
        CHECK(atlas_of(alone).bucketsQuarterPx == std::vector<u16>{64, 128});
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(has_text(fixture.warnings[0], "AUTO"));
    }

    TEST_CASE("glyph_bake - sizes times scales are rounded to quarter pixels, each once, and kept to text's sizes") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const std::vector<std::byte> face = make_ligature_font();
        // 6.67, 8.33, 10, 13.33 and 20 px; 20 px gives 13.34, 16.66, 20 again, 26.66 and 40 px.
        const font_family defaults =
          fixture.family_of(face, R"("render": {"mode": "RASTER", "raster": {"sizes": [10, 20]}})");
        CHECK(atlas_of(defaults).bucketsQuarterPx == std::vector<u16>{27, 33, 40, 53, 67, 80, 107, 160});

        const font_family kept = fixture.family_of(
          face,
          R"("render": {"mode": "RASTER", "raster": {"sizes": [0.5, 12, 5000, 1e300], "scales": [1, 1e300]}})"
        );
        CHECK(atlas_of(kept).bucketsQuarterPx == std::vector<u16>{48});

        fixture.write("assets/fonts/face.ttf", face);
        const core::error none =
          import_error(fixture, R"("render": {"mode": "RASTER", "raster": {"sizes": [5000], "scales": [1]}})");
        CHECK(none.is(font_error::FONT_BAKE_FAILED));

        // As many products as a document can ask for, all of one size.
        std::string ones = "1";
        for (usize number = 1; number < MAX_FONT_SIZE_COUNT; ++number) {
            ones += ",1";
        }
        const std::string repeated =
          R"("render": {"mode": "RASTER", "raster": {"sizes": [)" + ones + R"(], "scales": [)" + ones + "]}}";
        CHECK(atlas_of(fixture.family_of(face, repeated)).bucketsQuarterPx == std::vector<u16>{4});
    }

    TEST_CASE("glyph_bake - every face of a family is baked, and a style without one is not") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> regular = baked_font();
        const std::vector<std::byte> bold = make_ligature_font();
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/regular.ttf", regular);
        fixture.write("assets/fonts/bold.ttf", bold);
        fixture.write(
          "assets/fonts/test.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "regular.ttf", "bold": "bold.ttf"}, )"
          R"("render": {"mode": "SDF"}, "glyphs": {"sets": []}})"
        );
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const core::result<font_family> family = fixture.load(imported.value().assets.at(0).payload);
        CONJURE_REQUIRE_OK(family);
        const detail::font_atlas_data &atlas = atlas_of(family.value());
        // Without a single character each face still has the missing glyph.
        REQUIRE(atlas.images.size() == 2);
        CHECK(atlas.images[0].key == detail::font_atlas_key{.face = 0});
        CHECK(atlas.images[1].key == detail::font_atlas_key{.face = 1});
        CHECK(atlas.images[1].placement.width != 0);
        CHECK(atlas.find({.face = 2}) == nullptr);
        CHECK(family.value().font_program(font_face_style::BOLD).empty());
    }

    TEST_CASE("glyph_bake - a bake that does not fit, or has no rasteriser, fails and says what to change") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", make_ligature_font());
        const core::error unloaded = import_error(fixture, SDF_MEMBERS);
        CHECK(unloaded.is(font_error::FONT_RASTERISER_MISSING));
        CHECK(has_text(unloaded.message(), "assets://fonts/test.font.json"));

        const scoped_freetype_component component = {};
        // Ten characters' glyphs and the missing one, most of them boxes of 80 by 120 px: six fit a page.
        const core::error pages = import_error(
          fixture,
          R"("render": {"mode": "RASTER", "raster": {"sizes": [200], "scales": [1]}}, )"
          R"("atlas": {"pageSize": 256, "maxPages": 1})"
        );
        CHECK(pages.is(font_error::FONT_BAKE_FAILED));
        CHECK(has_text(pages.message(), "faces.regular 'face.ttf'"));
        CHECK(has_text(pages.message(), "11 glyphs at 200 px do not fit 1 atlas page(s) of 256x256"));
        CHECK(has_text(pages.message(), "DYNAMIC"));

        const core::error oversize = import_error(
          fixture,
          R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 600}}, "atlas": {"pageSize": 256, "maxPages": 9})"
        );
        CHECK(oversize.is(font_error::FONT_BAKE_FAILED));
        CHECK(has_text(oversize.message(), "glyph 0 at 600 px"));

        const core::error spread = import_error(fixture, R"("render": {"mode": "SDF", "sdf": {"spreadPx": 0}})");
        CHECK(spread.is(font_error::FONT_VALUE_INVALID));
    }

    TEST_CASE("glyph_bake - a glyph the rasteriser refuses warns with its character and has no image") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          make_ligature_font(),
          R"("render": {"mode": "RASTER", "raster": {"sizes": [12, 20], "scales": [1]}})"
        );
        // '!' is the glyph the fake refuses, at each size; it counts once, and the family no longer has the character.
        CHECK(family.glyph_for(U'!') == 0);
        CHECK(atlas_of(family).find({.glyph = FAKE_REFUSED_GLYPH}) == nullptr);
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(has_text(fixture.warnings[0], "1 glyph(s) of faces.regular 'face.ttf'"));
        CHECK(has_text(fixture.warnings[0], "the first U+0021: the fake refuses this glyph"));
    }

    TEST_CASE("glyph_bake - a character whose glyph could not be baked is drawn by a fallback that has it") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const std::vector<std::byte> face = make_ligature_font();
        const font_family live = fixture.family_of(face);
        for (const std::string_view members : {RASTER_MEMBERS, SDF_MEMBERS}) {
            CAPTURE(members);
            const font_family baked = with_chain(fixture.family_of(face, members), {live});
            CHECK(baked.glyph_for(U'!') == 0);
            CHECK(baked.find_in_chain(U'!').family == 1);
            CHECK(baked.find_in_chain(U'!').glyph == FAKE_REFUSED_GLYPH);
            CHECK(baked.find_in_chain(U'a').family == 0);
        }
    }

    TEST_CASE("glyph_bake - an outline too large to join contours keeps its first field, and one too large for any "
              "draws as the missing glyph [slow]") {
        const scoped_freetype_component component = {};
        ligature_font_options options = {};
        options.stressGlyphs = true;
        const std::vector<std::byte> face = make_ligature_font(options);
        const u16 boxes = stress_glyph_id(options, stress_glyph::BOXES);
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          face,
          R"("render": {"mode": "SDF"}, "glyphs": {"sets": [], "ranges": [[36, 37]]})"
        );
        CHECK(family.glyph_for(U'%') == boxes);
        CHECK(atlas_of(family).find({.glyph = boxes}) != nullptr);
        CHECK(family.glyph_for(U'$') == 0);
        REQUIRE(fixture.warnings.size() == 2);
        CHECK(has_text(fixture.warnings[0], "the first U+0024"));
        CHECK(has_text(fixture.warnings[0], "too many points or contours for a distance field"));
        CHECK(has_text(fixture.warnings[1], "the first U+0025"));
    }

    TEST_CASE("glyph_bake - a glyph of more than 16 em is refused by name in every mode, and the font's others draw") {
        const scoped_freetype_component component = {};
        ligature_font_options options = {};
        options.extraGlyphs = 1;
        options.extraGlyphsInked = true;
        options.tildeGlyph = glyph_id(ligature_glyph::COUNT);
        options.extraGlyphWidth = 15 * conjure::testing::LIGATURE_FONT_UNITS_PER_EM;
        const std::vector<std::byte> wide = make_ligature_font(options);
        options.extraGlyphWidth = 30 * conjure::testing::LIGATURE_FONT_UNITS_PER_EM;
        const std::vector<std::byte> tooWide = make_ligature_font(options);
        const std::string refusal = std::format("glyph {} at", options.tildeGlyph);
        constexpr std::string_view REASON = "is more than 16 em wide or high";
        text_import_fixture fixture = {};
        const font_family live = fixture.family_of(wide);

        // At 48 px the refused glyph would need more than a page of 1024 px, which fails the import of one that draws.
        constexpr std::array<std::string_view, 2> MODES = {
          R"("render": {"mode": "RASTER", "raster": {"sizes": [48], "scales": [1]}})",
          R"("render": {"mode": "SDF"})"
        };
        for (const std::string_view members : MODES) {
            CAPTURE(members);
            CHECK(fixture.family_of(wide, members).glyph_for(U'~') == options.tildeGlyph);
            CHECK(fixture.warnings.empty());

            const font_family refused = with_chain(fixture.family_of(tooWide, members), {live});
            REQUIRE(fixture.warnings.size() == 1);
            CHECK(has_text(fixture.warnings[0], "the first U+007E: " + refusal));
            CHECK(has_text(fixture.warnings[0], REASON));
            CHECK(refused.find_in_chain(U'~').family == 1);
            CHECK(refused.find_in_chain(U'a').family == 0);
        }

        // A DYNAMIC family finds out when the glyph is drawn: a box, as for any glyph the rasteriser refuses.
        for (const bool draws : {true, false}) {
            CAPTURE(draws);
            const font_family family = draws ? live : fixture.family_of(tooWide);
            conjure::testing::log_capture logs = {};
            glyph_pool pool = {};
            pool.begin_frame();
            const auto request_of = [&pool, &family](u16 glyph) {
                return pool.lookup(family, {.family = family.identity(), .sizeQuarterPx = 120, .glyph = glyph}).request;
            };
            const u32 oversize = request_of(options.tildeGlyph);
            const u32 letter = request_of(glyph_id(ligature_glyph::LETTER_A));
            pool.rasterise(nullptr);
            CHECK(pool.result(oversize).status == (draws ? glyph_lookup_status::CACHED : glyph_lookup_status::TOFU));
            CHECK(pool.result(letter).status == glyph_lookup_status::CACHED);
            CHECK(logs.contains(core::log_level::WARN, refusal) == !draws);
            CHECK(logs.contains(core::log_level::WARN, REASON) == !draws);
        }
    }

    TEST_CASE("glyph_bake - a font program the rasteriser does not open is tried once, not for every image") {
        const std::vector<std::byte> program = make_ligature_font();
        refusing_rasteriser rasteriser = {};
        detail::glyph_bake_desc desc = {};
        desc.bucketsQuarterPx = {40, 90, 200};
        detail::glyph_bake_face &face = desc.faces.emplace_back();
        face.program = program;
        for (u16 glyph = 0; glyph < 150; ++glyph) {
            face.glyphs.push_back(glyph);
        }
        detail::glyph_bake_failure failure = {};
        CHECK_FALSE(detail::bake_glyphs(rasteriser, desc, nullptr, failure).has_value());
        CHECK(failure.code == font_error::FONT_FACE_INVALID);
        CHECK(has_text(failure.message, "no font program is good enough"));
        CHECK(rasteriser.opened == 1);
    }

    TEST_CASE("glyph_bake - images that take too much work together fail the bake before one is rendered") {
        const std::vector<std::byte> program = make_ligature_font();
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 3;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        for (const font_render_mode mode : {font_render_mode::RASTER, font_render_mode::SDF}) {
            CAPTURE(to_string(mode));
            // A thousand images take what a bake may; one more is refused, however the images are shared out.
            fake_glyph_rasteriser rasteriser({}, {}, detail::GLYPH_BAKE_MAX_WORK / 1000);
            detail::glyph_bake_desc desc = {};
            desc.mode = mode;
            desc.spreadPx = mode == font_render_mode::SDF ? 4u : 0u;
            desc.bucketsQuarterPx = {160};
            detail::glyph_bake_face &face = desc.faces.emplace_back();
            face.program = program;
            for (u16 glyph = 100; glyph < 1100; ++glyph) {
                face.glyphs.push_back(glyph);
            }
            detail::glyph_bake_failure failure = {};
            CHECK(detail::bake_glyphs(rasteriser, desc, &jobs, failure).has_value());
            const u32 rendered = rasteriser.counters().glyphsRendered;
            CHECK(rendered >= 1000);

            face.glyphs.push_back(1100);
            std::string message = {};
            for (core::jobs::job_system *system : {static_cast<core::jobs::job_system *>(nullptr), &jobs}) {
                CHECK_FALSE(detail::bake_glyphs(rasteriser, desc, system, failure).has_value());
                CHECK(failure.code == font_error::FONT_BAKE_FAILED);
                CHECK(failure.style == font_face_style::REGULAR);
                CHECK(has_text(failure.message, "1001 images at 40 px have too many points"));
                CHECK(has_text(failure.message, "DYNAMIC"));
                CHECK(rasteriser.counters().glyphsRendered == rendered);
                CHECK((message.empty() || message == failure.message));
                message = failure.message;
            }
        }
        jobs.stop();
    }

    TEST_CASE("glyph_bake - 21,000 characters, each as heavy as the engine font's heaviest glyph, may be baked at any "
              "size their pages have room for") {
        const scoped_freetype_component component = {};
        const std::vector<std::byte> program = engine_font_regular();
        const raster_face inter(program);
        const core::result<opentype_font> parsed = opentype_font::parse(program);
        CONJURE_REQUIRE_OK(parsed);
        // The engine has no Chinese font. The heaviest glyph of its own, of over a hundred points and wider than an em,
        // stands for every character of one.
        constexpr u64 CHARACTERS = 21000;
        const auto share_of = [&inter, &parsed](f32 emPx) {
            detail::glyph_sdf_request request = {};
            request.emPx = emPx;
            request.spreadPx = DEFAULT_SDF_SPREAD_PX;
            u64 heaviest = 0;
            for (u32 glyph = 0; glyph < parsed.value().glyph_count(); ++glyph) {
                request.glyph = static_cast<u16>(glyph);
                const core::result<detail::glyph_image_info> image = inter.face->measure_sdf(request);
                CONJURE_REQUIRE_OK(image);
                heaviest = std::max(heaviest, image.value().work);
            }
            return static_cast<f64>(heaviest * CHARACTERS) / static_cast<f64>(detail::GLYPH_BAKE_MAX_WORK);
        };
        const f64 standard = share_of(static_cast<f32>(DEFAULT_SDF_BAKE_EM_PX));
        CAPTURE(standard);
        CHECK(standard > 0.1);
        CHECK(standard < 0.2);
        // Above this em, 21,000 images as wide and high as it do not fit into the 1 GiB of pages a bake may have.
        const f64 largest = share_of(214.0f);
        CAPTURE(largest);
        CHECK(largest < 0.75);
    }

    TEST_CASE("glyph_bake - a small font of many composites of one heavy glyph is refused, and a few of them bake "
              "[slow]") {
        const scoped_freetype_component component = {};
        ligature_font_options options = {};
        options.stressGlyphs = true;
        options.stressComposites = 1400;
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", make_ligature_font(options));
        // Every composite is the zigzag of 14,000 points in 75 x 75 px: some 26 million distances, a fifth of what
        // one glyph may take. The pages have room for all of them.
        const core::error refused = import_error(
          fixture,
          R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 100}}, "atlas": {"maxPages": 64}, )"
          R"("glyphs": {"sets": [], "ranges": [[19968, 21367]]})"
        );
        CHECK(refused.is(font_error::FONT_BAKE_FAILED));
        CHECK(has_text(refused.message(), "faces.regular 'face.ttf'"));
        CHECK(has_text(refused.message(), "1401 images at 100 px have too many points"));

        const font_family few = fixture.family_of(
          make_ligature_font(options),
          R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 100}}, "glyphs": {"sets": [], "ranges": [[19968, 19969]]})"
        );
        CHECK(few.glyph_for(U'\u4E00') != 0);
        CHECK(atlas_of(few).find({.glyph = few.glyph_for(U'\u4E01')}) != nullptr);
    }

    TEST_CASE("glyph_bake - the pages are the same with and without jobs, and no two images touch") {
        const std::vector<std::byte> face = make_ligature_font();
        for (const font_render_mode mode : {font_render_mode::RASTER, font_render_mode::SDF}) {
            CAPTURE(to_string(mode));
            const scoped_fake_rasteriser fake = {};
            const std::shared_ptr<detail::glyph_rasteriser> rasteriser = detail::installed_glyph_rasteriser();
            detail::glyph_bake_desc desc = {};
            desc.mode = mode;
            desc.spreadPx = mode == font_render_mode::SDF ? 4u : 0u;
            desc.pageSize = 256;
            desc.paddingPx = 2;
            desc.bucketsQuarterPx = {40, 90, 200};
            if (mode == font_render_mode::SDF) {
                desc.bucketsQuarterPx = {160};
            }
            detail::glyph_bake_face &baked = desc.faces.emplace_back();
            baked.program = face;
            for (u16 glyph = 0; glyph < 150; ++glyph) {
                baked.glyphs.push_back(glyph);
            }

            detail::glyph_bake_failure failure = {};
            const std::optional<detail::glyph_bake_result> alone =
              detail::bake_glyphs(*rasteriser, desc, nullptr, failure);
            REQUIRE(alone.has_value());
            const detail::font_atlas_data &atlas = alone->atlas;
            CHECK(atlas.page_count() > 1);
            CHECK(alone->faults[0].refused == std::vector<u16>{FAKE_REFUSED_GLYPH});

            for (const u32 workerCount : {0u, 7u}) {
                CAPTURE(workerCount);
                core::jobs::job_system jobs = {};
                core::jobs::job_system_desc jobsDesc = {};
                jobsDesc.workerCount = workerCount;
                CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
                const std::optional<detail::glyph_bake_result> shared =
                  detail::bake_glyphs(*rasteriser, desc, &jobs, failure);
                jobs.stop();
                REQUIRE(shared.has_value());
                CHECK(shared->atlas.pixels == atlas.pixels);
                CHECK(shared->faults[0].refusal == alone->faults[0].refusal);
                REQUIRE(shared->atlas.images.size() == atlas.images.size());
                for (usize index = 0; index < atlas.images.size(); ++index) {
                    CHECK(shared->atlas.images[index].key == atlas.images[index].key);
                    CHECK(shared->atlas.images[index].placement == atlas.images[index].placement);
                }
            }
            CHECK(fake.counters().concurrentUses == 0);
            CHECK(fake.counters().contextsLive == 0);
            CHECK(fake.counters().facesLive == 0);

            // Each image with its two pixels of padding below and to the right owns its part of the page.
            std::vector<bool> taken(atlas.pixels.size(), false);
            for (const detail::font_atlas_image &image : atlas.images) {
                const glyph_placement &place = image.placement;
                if (place.width == 0) {
                    continue;
                }
                REQUIRE(place.x >= 2);
                REQUIRE(place.y >= 2);
                REQUIRE(place.x + place.width + 2u <= atlas.pageSize);
                REQUIRE(place.y + place.height + 2u <= atlas.pageSize);
                usize shared = 0;
                for (usize row = 0; row < place.height + usize{2}; ++row) {
                    for (usize column = 0; column < place.width + usize{2}; ++column) {
                        const usize at =
                          place.page * atlas.page_bytes() + (place.y + row) * atlas.pageSize + place.x + column;
                        shared += taken.at(at) ? usize{1} : usize{0};
                        taken.at(at) = true;
                    }
                }
                CHECK(shared == 0);
            }
        }
    }

    TEST_CASE("glyph_bake - two imports give the same bytes") {
        const scoped_freetype_component component = {};
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", baked_font());
        for (const std::string_view members : {RASTER_MEMBERS, SDF_MEMBERS}) {
            CAPTURE(members);
            fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", members));
            const core::result<assets::import_output> first = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
            const core::result<assets::import_output> second = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
            CONJURE_REQUIRE_OK(first);
            CONJURE_REQUIRE_OK(second);
            CHECK(first.value().assets.at(0).payload == second.value().assets.at(0).payload);
        }
    }

    TEST_CASE("font_family loader - an atlas that would be read outside itself is refused") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(baked_font(), RASTER_MEMBERS);
        const detail::font_family_data &good = *family.data();
        CONJURE_REQUIRE_OK(detail::decode_font_family(detail::encode_font_family(good)));
        REQUIRE(good.atlas.images.size() > 3);
        const auto inked = std::ranges::find_if(good.atlas.images, [](const detail::font_atlas_image &image) {
            return image.placement.width != 0;
        });
        REQUIRE(inked != good.atlas.images.end());
        const usize ink = static_cast<usize>(inked - good.atlas.images.begin());

        const auto refused = [&good](std::string_view what, auto &&change) {
            CAPTURE(what);
            detail::font_family_data bad = good;
            change(bad);
            CONJURE_CHECK_ERROR(
              detail::decode_font_family(detail::encode_font_family(bad)),
              core::error_code::PARSE_FAILURE
            );
        };
        refused("a page that is not there", [ink](detail::font_family_data &bad) {
            bad.atlas.images.at(ink).placement.page = 0xFFFF;
        });
        refused("a rectangle past the right edge", [ink](detail::font_family_data &bad) {
            bad.atlas.images.at(ink).placement.x = 0xFFFF;
        });
        refused("a rectangle past the bottom edge", [ink](detail::font_family_data &bad) {
            bad.atlas.images.at(ink).placement.height = 0xFFFF;
        });
        refused("an image of no ink with a place", [ink](detail::font_family_data &bad) {
            bad.atlas.images.at(ink).placement.width = 0;
        });
        refused("images out of order", [](detail::font_family_data &bad) {
            std::swap(bad.atlas.images.at(0), bad.atlas.images.at(1));
        });
        refused("an image twice", [](detail::font_family_data &bad) {
            bad.atlas.images.at(1) = bad.atlas.images.at(0);
        });
        refused("a face the family has not", [](detail::font_family_data &bad) {
            bad.atlas.images.back().key.face = 3;
        });
        refused("a glyph past the face", [](detail::font_family_data &bad) {
            bad.atlas.images.back().key.glyph = 0xFFFF;
        });
        refused("a phase the size has not", [](detail::font_family_data &bad) {
            bad.atlas.images.back().key.phase = 1;
        });
        refused("sizes out of order", [](detail::font_family_data &bad) {
            std::swap(bad.atlas.bucketsQuarterPx.at(0), bad.atlas.bucketsQuarterPx.at(1));
        });
        refused("no size", [](detail::font_family_data &bad) { bad.atlas.bucketsQuarterPx.clear(); });
        refused("a spread for coverage", [](detail::font_family_data &bad) { bad.atlas.spreadPx = 6; });
        refused("two sizes for a distance field", [](detail::font_family_data &bad) {
            bad.head.mode = font_render_mode::SDF;
            bad.atlas.spreadPx = 6;
        });
        refused("a page size that is no power of two", [](detail::font_family_data &bad) {
            bad.atlas.pageSize = 1000;
        });
        refused("a font program", [](detail::font_family_data &bad) { bad.faces.at(0).program.resize(4); });

        std::vector<std::byte> cut = detail::encode_font_family(good);
        cut.pop_back();
        CONJURE_CHECK_ERROR(detail::decode_font_family(cut), core::error_code::PARSE_FAILURE);
        cut.resize(cut.size() + 2);
        CONJURE_CHECK_ERROR(detail::decode_font_family(cut), core::error_code::PARSE_FAILURE);
    }

    TEST_CASE("font_family loader - 10,000 mutated copies of a baked payload load and read back, or are refused "
              "[slow]") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        std::string members = {};
        SUBCASE("RASTER") {
            members = R"("render": {"mode": "RASTER", "raster": {"sizes": [10, 24], "scales": [1]}})";
        }
        SUBCASE("SDF") {
            members = R"("render": {"mode": "SDF"})";
        }
        const font_family family = fixture.family_of(baked_font(), members + R"(, "atlas": {"pageSize": 256})");
        const std::vector<std::byte> payload = detail::encode_font_family(*family.data());
        // The pages come last; any byte of theirs is valid, so nearly every mutation goes to what lies before.
        const usize pagesStart = payload.size() - atlas_of(family).pixels.size();

        u64 state = 0xA24BAED4963EE407ull;
        u64 checksum = 0;
        u32 loaded = 0;
        for (u32 copy = 0; copy < BAKE_MUTATED_COPIES; ++copy) {
            std::vector<std::byte> mutated = payload;
            const u64 changes = 1 + bake_random(state) % 8;
            for (u64 change = 0; change < changes; ++change) {
                const usize at = static_cast<usize>(bake_random(state) % pagesStart);
                mutated.at(at) = static_cast<std::byte>(bake_random(state));
            }
            if (bake_random(state) % 4 == 0) {
                mutated.resize(static_cast<usize>(bake_random(state) % mutated.size()));
            }
            const core::result<detail::font_family_data> data = detail::decode_font_family(mutated);
            if (!data.has_value()) {
                continue;
            }
            ++loaded;
            for (const detail::font_atlas_image &image : data.value().atlas.images) {
                for (const u8 value : image_pixels(data.value().atlas, image.placement)) {
                    checksum += value;
                }
            }
        }
        MESSAGE(
          "loaded " << loaded << " of " << BAKE_MUTATED_COPIES << " mutated copies (checksum " << checksum << ")"
        );
        CHECK(loaded > 0);
        CHECK(loaded < BAKE_MUTATED_COPIES);
    }
}
