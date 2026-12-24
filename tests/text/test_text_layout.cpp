#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"

#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// text_layout.h (docs/design/19_ui_system.md 12.1.4, 12.1.16, 12.2, 12.4, 22.2): the cooked family's accessors, the
// tofu fallback, the chain a character is looked up in and the global fallback at its end, single-line layout with
// kerning and a width limit, measure(), and the fixed-capacity cache whose eviction allocates nothing. The chain's
// order and its reload are test_font_importer.cpp's.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::glyph_id;
using conjure::testing::ligature_font_options;
using conjure::testing::ligature_glyph;
using conjure::testing::LIGATURE_FONT_CELL;
using conjure::testing::make_ligature_font;
using conjure::testing::standard_kern_pairs;

namespace {

    // The test face kerned "ax" -80 and "xa" -40 font units; its em is 1000 and every mapped glyph one 600-unit cell.
    [[nodiscard]] font_family kerned_family(text_import_fixture &fixture) {
        ligature_font_options options = {};
        options.kernPairs = standard_kern_pairs(options);
        return fixture.family_of(make_ligature_font(options), R"("glyphs": {"sets": ["BASIC_LATIN"]})");
    }

    // How many of these warnings a build logs: a Distribution build none.
    [[nodiscard]] constexpr u32 reports(u32 count) noexcept {
        return CONJURE_DEV_TOOLS_ENABLED ? count : 0;
    }

    constexpr char32_t ZHE = U'\u0416';     // in the fallback faces below, not in kerned_family's
    constexpr char32_t SHA = U'\u0428';

    // The test face with these characters besides its own, each drawn with glyph COUNT; 'members' as family_of's.
    [[nodiscard]] font_family family_with(
      std::span<const char32_t> characters,
      std::string_view members = R"("glyphs": {"sets": ["BASIC_LATIN", "CYRILLIC"]})"
    ) {
        ligature_font_options options = {};
        options.extraGlyphs = 1;
        for (const char32_t character : characters) {
            options.extraCharacters.emplace_back(static_cast<char16_t>(character), glyph_id(ligature_glyph::COUNT));
        }
        text_import_fixture fixture = {};
        return fixture.family_of(make_ligature_font(options), members);
    }

    // The family with its regular face as its bold one too, or with another em.
    [[nodiscard]] font_family with_bold(const font_family &family) {
        return edited_family(family, [](detail::font_family_data &data) {
            data.faces[static_cast<usize>(font_face_style::BOLD)] = data.faces[0];
        });
    }

    [[nodiscard]] font_family with_em(const font_family &family, u16 unitsPerEm) {
        return edited_family(family, [unitsPerEm](detail::font_family_data &data) {
            data.faces[0].unitsPerEm = unitsPerEm;
        });
    }

    [[nodiscard]] layout_request request_of(std::string_view text, const font_family &family, f32 sizePx = 10.0f) {
        layout_request request = {};
        request.text = text;
        request.style.family = family;
        request.style.sizePx = sizePx;
        return request;
    }
}

TEST_SUITE("text/text_layout") {

    TEST_CASE("font_family - the tofu fallback is a code-built face of one-em boxes") {
        const font_family tofu = font_family::create_fallback();
        CHECK(tofu.is_tofu());
        CHECK(tofu.identity() == 0);
        CHECK(tofu.data() == nullptr);
        CHECK(tofu.glyph_for(U'A') == 0);
        CHECK(tofu.advance(0) == tofu.units_per_em());
        CHECK(tofu.kerning(0, 0) == 0);
        CHECK(tofu.font_program().empty());
        CHECK(tofu.mode() == font_render_mode::DYNAMIC);
        CHECK(tofu.licence().type == font_licence_type::UNDECLARED);
        const line_metrics metrics = tofu.metrics_at(10.0f);
        CHECK(metrics.ascender == doctest::Approx(8.0f));
        CHECK(metrics.descender == doctest::Approx(-2.0f));
        CHECK(metrics.lineHeight == doctest::Approx(10.0f));

        layout_cache cache(4);
        core::result<laid_out_text> laid = cache.layout(request_of("ab", tofu));
        CONJURE_REQUIRE_OK(laid);
        REQUIRE(laid.value().glyphs.size() == 2);
        CHECK(laid.value().glyphs[0].glyph == 0);
        CHECK(laid.value().glyphs[1].penX == doctest::Approx(10.0f));
        CHECK(laid.value().metrics.size.x == doctest::Approx(20.0f));
    }

    TEST_CASE("font_family - copies share the payload and its identity, and the asset type is the font document's") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        const font_family copy = family;
        CHECK(copy.identity() == family.identity());
        CHECK(copy.data() == family.data());
        CHECK(family.identity() != 0);
        CHECK(assets::asset_type_traits<font_family>::NAME == "conjure.text.font");
        CHECK(assets::asset_type_traits<font_family>::id() == assets::make_asset_type_id("conjure.text.font"));
        const font_ref unset = {};
        CHECK_FALSE(unset.is_bound());
    }

    TEST_CASE("font_family - a reload gets a new identity even when the payload reuses the address") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", make_ligature_font());
        fixture.write("assets/fonts/test.font.json", font_document_text());
        core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> &payload = imported.value().assets[0].payload;

        // Each load frees the previous payload first, so the allocator may place the next one at the same address;
        // the identity is a counter, so it never repeats whatever the address.
        std::vector<u64> identities = {};
        for (u32 load = 0; load < 8; ++load) {
            core::result<font_family> family = fixture.load(payload);
            CONJURE_REQUIRE_OK(family);
            const u64 identity = family.value().identity();
            CHECK(std::find(identities.begin(), identities.end(), identity) == identities.end());
            identities.push_back(identity);
        }
    }

    TEST_CASE("layout_cache - one line, pen positions in pixels with kerning between neighbours") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        layout_cache cache(8);

        // At 10 px an em of 1000 units scales by 0.01: a cell is 6 px, "ax" kerns -0.8 px and "xa" -0.4 px.
        core::result<laid_out_text> laid = cache.layout(request_of("axa", family));
        CONJURE_REQUIRE_OK(laid);
        const std::span<const positioned_glyph> glyphs = laid.value().glyphs;
        REQUIRE(glyphs.size() == 3);
        CHECK(glyphs[0].glyph == glyph_id(ligature_glyph::LETTER_A));
        CHECK(glyphs[1].glyph == glyph_id(ligature_glyph::LETTER_X));
        CHECK(glyphs[0].penX == doctest::Approx(0.0f));
        CHECK(glyphs[1].penX == doctest::Approx(5.2f));
        CHECK(glyphs[2].penX == doctest::Approx(10.8f));
        CHECK(glyphs[2].cluster == 2);
        const text_metrics &metrics = laid.value().metrics;
        CHECK(metrics.size.x == doctest::Approx(16.8f));
        CHECK(metrics.size.y == doctest::Approx(10.0f));
        CHECK(metrics.baseline == doctest::Approx(8.0f));
        CHECK(metrics.lineCount == 1);
        CHECK_FALSE(metrics.truncated);

        // measure() gives the same box; the free forms call the cache.
        core::result<text_metrics> measured = measure(cache, request_of("axa", family));
        CONJURE_REQUIRE_OK(measured);
        CHECK(measured.value().size.x == doctest::Approx(16.8f));
        core::result<laid_out_text> freeForm = layout(cache, request_of("axa", family));
        CONJURE_REQUIRE_OK(freeForm);
        CHECK(freeForm.value().glyphs.size() == 3);

        // A character the family lacks is the missing glyph at its advance; clusters are byte offsets.
        core::result<laid_out_text> accented = cache.layout(request_of("\xC3\xA9" "a", family));
        CONJURE_REQUIRE_OK(accented);
        REQUIRE(accented.value().glyphs.size() == 2);
        CHECK(accented.value().glyphs[0].glyph == 0);
        CHECK(accented.value().glyphs[1].cluster == 2);
        CHECK(accented.value().glyphs[1].penX == doctest::Approx(static_cast<f32>(family.advance(0)) * 0.01f));

        // An empty run is one empty line.
        core::result<text_metrics> empty = cache.measure(request_of("", family));
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value().size.x == 0.0f);
        CHECK(empty.value().size.y == doctest::Approx(10.0f));
        CHECK(empty.value().lineCount == 1);
    }

    TEST_CASE("font_family - a character comes from the first family of the chain that has it") {
        text_import_fixture fixture = {};
        const font_family zhe = family_with(std::vector{ZHE});
        const font_family both = family_with(std::vector{ZHE, SHA});
        const font_family family = with_chain(kerned_family(fixture), {zhe, both});
        REQUIRE(family.chain_size() == 3);
        CHECK(family.chain_family(0).identity() == family.identity());
        CHECK(family.chain_family(1).identity() == zhe.identity());
        CHECK(family.chain_family(2).identity() == both.identity());

        const u16 letter = glyph_id(ligature_glyph::LETTER_A);
        const u16 extra = glyph_id(ligature_glyph::COUNT);
        CHECK(family.find_in_chain(U'a') == font_chain_glyph{.family = 0, .glyph = letter});
        CHECK(family.find_in_chain(ZHE) == font_chain_glyph{.family = 1, .glyph = extra});
        CHECK(family.find_in_chain(SHA) == font_chain_glyph{.family = 2, .glyph = extra});
        CHECK(family.find_in_chain(U'\u3042') == font_chain_glyph{});     // the family's own missing glyph
        CHECK(font_family::create_fallback().find_in_chain(U'a') == font_chain_glyph{});
        CHECK(font_family::create_fallback().chain_size() == 1);
    }

    TEST_CASE("font_family - a requested style takes that face of each family, or its regular one") {
        text_import_fixture fixture = {};
        const font_family bold = with_bold(kerned_family(fixture));
        const font_family fallback = family_with(std::vector{ZHE});
        const font_family family = with_chain(bold, {fallback});
        CHECK(family.find_in_chain(U'a', font_face_style::BOLD).face == font_face_style::BOLD);
        CHECK(family.find_in_chain(U'a', font_face_style::ITALIC).face == font_face_style::REGULAR);
        const font_chain_glyph zhe = family.find_in_chain(ZHE, font_face_style::BOLD);
        CHECK(zhe.family == 1);
        CHECK(zhe.face == font_face_style::REGULAR);
        // A character nothing has is the missing glyph of the face the text asked for.
        CHECK(family.find_in_chain(SHA, font_face_style::BOLD) == font_chain_glyph{.face = font_face_style::BOLD});

        layout_cache cache(4);
        layout_request request = request_of("a", family);
        request.style.face = font_face_style::BOLD;
        const core::result<laid_out_text> laid = cache.layout(request);
        CONJURE_REQUIRE_OK(laid);
        REQUIRE(laid.value().glyphs.size() == 1);
        CHECK(laid.value().glyphs[0].face == font_face_style::BOLD);
        // The style is part of what a run is cached by.
        const core::result<laid_out_text> regular = cache.layout(request_of("a", family));
        CONJURE_REQUIRE_OK(regular);
        CHECK(regular.value().glyphs[0].face == font_face_style::REGULAR);
    }

    TEST_CASE("layout_cache - a fallback character has its own face's advance, no kerning with its neighbours, and "
              "leaves the line as it was") {
        text_import_fixture fixture = {};
        // The fallback's em is 500 units, so its cell of 600 is 12 px at 10 px where the family's own is 6.
        const font_family primary = kerned_family(fixture);
        const font_family family = with_chain(primary, {with_em(family_with(std::vector{ZHE}), 500)});
        layout_cache cache(8);
        const core::result<laid_out_text> laid = cache.layout(request_of("ax\xD0\x96" "ax", family));
        CONJURE_REQUIRE_OK(laid);
        const std::span<const positioned_glyph> glyphs = laid.value().glyphs;
        REQUIRE(glyphs.size() == 5);
        CHECK(glyphs[1].penX == doctest::Approx(5.2f));     // "ax" kerns -0.8 px
        CHECK(glyphs[2].family == 1);
        CHECK(glyphs[2].glyph == glyph_id(ligature_glyph::COUNT));
        CHECK(glyphs[2].penX == doctest::Approx(11.2f));
        CHECK(glyphs[2].cluster == 2);
        CHECK(glyphs[3].family == 0);
        CHECK(glyphs[3].penX == doctest::Approx(23.2f));
        CHECK(glyphs[3].cluster == 4);
        CHECK(glyphs[4].penX == doctest::Approx(28.4f));
        CHECK(laid.value().metrics.size.x == doctest::Approx(34.4f));
        CHECK(cache.family_at(family, glyphs[2].family).identity() == family.chain_family(1).identity());
        CHECK(cache.family_at(family, 0).identity() == family.identity());

        const core::result<text_metrics> alone = cache.measure(request_of("ax", primary));
        CONJURE_REQUIRE_OK(alone);
        CHECK(laid.value().metrics.size.y == alone.value().size.y);
        CHECK(laid.value().metrics.baseline == alone.value().baseline);

        // The width limit counts the fallback's advance: 23.2 px end the third glyph.
        layout_request narrow = request_of("ax\xD0\x96" "ax", family);
        narrow.maxWidthPx = 23.0f;
        const core::result<laid_out_text> cut = cache.layout(narrow);
        CONJURE_REQUIRE_OK(cut);
        CHECK(cut.value().glyphs.size() == 2);
        CHECK(cut.value().metrics.truncated);
    }

    TEST_CASE("layout_cache - two families with one kerning table do not kern a pair across them") {
        text_import_fixture fixture = {};
        ligature_font_options options = {};
        options.kernPairs = {{glyph_id(ligature_glyph::LETTER_A), glyph_id(ligature_glyph::COUNT), -200}};
        options.extraGlyphs = 1;
        // A family keeps the pairs of the glyphs it maps, so the first font reaches the glyph through '&'.
        options.extraCharacters = {{u'&', glyph_id(ligature_glyph::COUNT)}};
        const font_family primary = fixture.family_of(make_ligature_font(options));
        options.extraCharacters = {{static_cast<char16_t>(ZHE), glyph_id(ligature_glyph::COUNT)}};
        const font_family fallback =
          fixture.family_of(make_ligature_font(options), R"("glyphs": {"sets": ["BASIC_LATIN", "CYRILLIC"]})");
        layout_cache cache(4);
        const std::string_view pair = "a\xD0\x96";
        const core::result<text_metrics> kerned = cache.measure(request_of(pair, fallback));
        CONJURE_REQUIRE_OK(kerned);
        REQUIRE(kerned.value().size.x == doctest::Approx(10.0f));
        const core::result<text_metrics> own = cache.measure(request_of("a&", primary));
        CONJURE_REQUIRE_OK(own);
        REQUIRE(own.value().size.x == doctest::Approx(10.0f));
        const core::result<text_metrics> across = cache.measure(request_of(pair, with_chain(primary, {fallback})));
        CONJURE_REQUIRE_OK(across);
        CHECK(across.value().size.x == doctest::Approx(12.0f));
    }

    TEST_CASE("layout_cache - a character no family has is the missing glyph, counted, and reported once") {
        text_import_fixture fixture = {};
        const font_family family = with_chain(kerned_family(fixture), {family_with(std::vector{ZHE})});
        layout_cache cache(4);
        const conjure::testing::log_capture logs = {};
        const core::result<laid_out_text> laid = cache.layout(request_of("a\xD0\xA8\xD0\x96\xD0\xA8", family));
        CONJURE_REQUIRE_OK(laid);
        REQUIRE(laid.value().glyphs.size() == 4);
        CHECK(laid.value().glyphs[1].glyph == 0);
        CHECK(laid.value().glyphs[1].family == 0);
        CHECK(laid.value().glyphs[2].family == 1);
        CHECK(cache.missing_characters() == 2);
        CHECK(logs.count(core::log_level::WARN) == reports(1));
        CHECK(logs.contains(core::log_level::WARN, "U+0428") == (reports(1) == 1));

        // A cached run counts no more, another run does, and neither is reported again.
        CONJURE_REQUIRE_OK(cache.layout(request_of("a\xD0\xA8\xD0\x96\xD0\xA8", family)));
        CHECK(cache.missing_characters() == 2);
        CONJURE_REQUIRE_OK(cache.layout(request_of("\xD0\xA8", family)));
        CHECK(cache.missing_characters() == 3);
        CHECK(logs.count(core::log_level::WARN) == reports(1));

        // The tofu family stands for a font that did not load, which the asset system reported.
        CONJURE_REQUIRE_OK(cache.layout(request_of("a", font_family::create_fallback())));
        CHECK(cache.missing_characters() == 3);
        CHECK(logs.count(core::log_level::WARN) == reports(1));
    }

    TEST_CASE("layout_cache - text in a script no font has fills neither the log nor the cache's memory") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        layout_cache cache(4);
        const conjure::testing::log_capture logs = {};
        std::string text = {};
        for (u32 index = 0; index < 1000; ++index) {
            const u32 character = 0x4E00 + index;
            text += static_cast<char>(0xE0u | (character >> 12u));
            text += static_cast<char>(0x80u | ((character >> 6u) & 0x3Fu));
            text += static_cast<char>(0x80u | (character & 0x3Fu));
        }
        CONJURE_REQUIRE_OK(cache.layout(request_of(text, family)));
        CHECK(cache.missing_characters() == 1000);
        CHECK(logs.count(core::log_level::WARN) == reports(257));    // 256 characters, and that there are more
    }

    TEST_CASE("layout_cache - the global fallback ends every chain while it is set") {
        text_import_fixture fixture = {};
        const font_family zhe = family_with(std::vector{ZHE});
        const font_family engineFont = with_bold(family_with(std::vector{ZHE, SHA}));
        const font_family family = with_chain(kerned_family(fixture), {zhe});
        const std::string_view text = "\xD0\x96\xD0\xA8";       // ZHE, SHA
        layout_cache cache(4);
        const conjure::testing::log_capture logs = {};
        const auto glyphs_of = [&cache](const layout_request &request) {
            const core::result<laid_out_text> laid = cache.layout(request);
            CONJURE_REQUIRE_OK(laid);
            return std::vector(laid.value().glyphs.begin(), laid.value().glyphs.end());
        };
        std::vector<positioned_glyph> glyphs = glyphs_of(request_of(text, family));
        CHECK(glyphs.at(1).glyph == 0);
        const core::result<text_metrics> before = cache.measure(request_of(text, family));
        CONJURE_REQUIRE_OK(before);

        // On: it draws what the chain lacks, after the chain, and the line stays as it was.
        cache.set_global_fallback(engineFont);
        glyphs = glyphs_of(request_of(text, family));
        CHECK(glyphs.at(0).family == 1);
        CHECK(glyphs.at(1).family == 2);
        CHECK(glyphs.at(1).glyph == glyph_id(ligature_glyph::COUNT));
        CHECK(cache.family_at(family, 1).identity() == zhe.identity());
        CHECK(cache.family_at(family, 2).identity() == engineFont.identity());
        const core::result<text_metrics> after = cache.measure(request_of(text, family));
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().size.y == before.value().size.y);
        CHECK(after.value().baseline == before.value().baseline);
        layout_request bold = request_of(text, family);
        bold.style.face = font_face_style::BOLD;
        CHECK(glyphs_of(bold).at(1).face == font_face_style::BOLD);

        // A chain that lists it keeps it at its listed place.
        const font_family listing = with_chain(kerned_family(fixture), {engineFont, zhe});
        CHECK(glyphs_of(request_of(text, listing)).at(1).family == 1);

        // Text of a font that did not load stays boxes.
        CHECK(glyphs_of(request_of("a", font_family::create_fallback())).at(0).glyph == 0);

        // Off again: the runs laid out with it are forgotten.
        cache.set_global_fallback(font_family::create_fallback());
        CHECK(glyphs_of(request_of(text, family)).at(1).glyph == 0);
    }

    TEST_CASE("layout_cache - a width limit cuts the run at a glyph and says so") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        layout_cache cache(8);
        layout_request request = request_of("0000", family);
        request.maxWidthPx = 13.0f;

        // "00" kerns +0.2 px: glyphs end at 6, 12.2, 18.4 and 24.6 px, so two fit in 13 px.
        core::result<laid_out_text> cut = cache.layout(request);
        CONJURE_REQUIRE_OK(cut);
        CHECK(cut.value().glyphs.size() == 2);
        CHECK(cut.value().metrics.truncated);
        CHECK(cut.value().metrics.size.x == doctest::Approx(12.2f));

        request.maxWidthPx = 0.0f;
        core::result<laid_out_text> whole = cache.layout(request);
        CONJURE_REQUIRE_OK(whole);
        CHECK(whole.value().glyphs.size() == 4);
        CHECK_FALSE(whole.value().metrics.truncated);
        CHECK(static_cast<f32>(LIGATURE_FONT_CELL) * 0.04f + 0.6f == doctest::Approx(whole.value().metrics.size.x));
    }

    TEST_CASE("layout_cache - a line that ends exactly on its width keeps its last glyph") {
        // Ems of 1,000 units at 16 px: 16 / 1000 is no f32, so scaled by it the third box would end just past 48 px.
        const font_family tofu = font_family::create_fallback();
        layout_cache cache(8);
        for (const usize count : {usize{3}, usize{13}}) {
            CAPTURE(count);
            const std::string text(count, 'a');
            const f32 width = static_cast<f32>(count) * 16.0f;
            layout_request request = request_of(text, tofu, 16.0f);
            request.maxWidthPx = width;
            core::result<laid_out_text> laid = cache.layout(request);
            CONJURE_REQUIRE_OK(laid);
            REQUIRE(laid.value().glyphs.size() == count);
            CHECK(laid.value().glyphs.back().penX == width - 16.0f);
            CHECK(laid.value().metrics.size.x == width);
            CHECK_FALSE(laid.value().metrics.truncated);

            // A width a rounding short of the text still holds it, one that is visibly narrower does not.
            request.maxWidthPx = width - 1.0f / 128.0f;
            core::result<text_metrics> rounded = cache.measure(request);
            CONJURE_REQUIRE_OK(rounded);
            CHECK(rounded.value().size.x == width);
            request.maxWidthPx = width - 1.0f / 32.0f;
            core::result<text_metrics> narrower = cache.measure(request);
            CONJURE_REQUIRE_OK(narrower);
            CHECK(narrower.value().size.x == width - 16.0f);
            CHECK(narrower.value().truncated);
        }
    }

    TEST_CASE("layout_cache - text that is not UTF-8 and sizes or widths out of range are refused") {
        const font_family tofu = font_family::create_fallback();
        layout_cache cache(2);
        CONJURE_CHECK_ERROR(cache.layout(request_of("\xC3", tofu)), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(cache.measure(request_of("a", tofu, 0.5f)), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(cache.measure(request_of("a", tofu, 5000.0f)), core::error_code::INVALID_ARGUMENT);
        layout_request widthRequest = request_of("a", tofu);
        widthRequest.maxWidthPx = -1.0f;
        CONJURE_CHECK_ERROR(cache.layout(widthRequest), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_OK(cache.layout(request_of("a", tofu, 1.0f)));
        CONJURE_CHECK_OK(cache.layout(request_of("a", tofu, 4096.0f)));
    }

    TEST_CASE("layout_cache - runs are kept per family, size and width") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        const font_family tofu = font_family::create_fallback();
        layout_cache cache(3);
        CHECK(cache.capacity() == 3);
        CHECK(layout_cache(0).capacity() == 1);

        // The same text in two families, two sizes and two widths are separate runs.
        const auto metrics_of = [&cache](const layout_request &request) {
            core::result<text_metrics> measured = cache.measure(request);
            REQUIRE(measured.has_value());
            return measured.value();
        };
        CHECK(metrics_of(request_of("ax", family)).size.x == doctest::Approx(11.2f));
        CHECK(metrics_of(request_of("ax", tofu)).size.x == doctest::Approx(20.0f));
        CHECK(metrics_of(request_of("ax", family, 20.0f)).size.x == doctest::Approx(22.4f));
        layout_request narrow = request_of("ax", family);
        narrow.maxWidthPx = 7.0f;
        CHECK(metrics_of(narrow).truncated);

        // Many more runs than entries, revisited in turns: every answer matches a cache that never evicts.
        layout_cache reference(256);
        std::vector<std::string> texts = {};
        for (u32 index = 0; index < 40; ++index) {
            texts.push_back(std::string(index % 7 + 1, index % 2 == 0 ? 'a' : 'x') + std::string(index % 3, '0'));
        }
        for (u32 round = 0; round < 3; ++round) {
            for (u32 index = 0; index < texts.size(); index += round + 1) {
                core::result<text_metrics> cached = cache.measure(request_of(texts[index], family));
                core::result<text_metrics> expected = reference.measure(request_of(texts[index], family));
                CONJURE_REQUIRE_OK(cached);
                CONJURE_REQUIRE_OK(expected);
                CHECK(cached.value().size.x == expected.value().size.x);
            }
        }
        cache.clear();
        CHECK(metrics_of(request_of("ax", family)).size.x == doctest::Approx(11.2f));
    }

    TEST_CASE("layout_cache - a miss evicts the run used least recently") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        layout_cache cache(2);
        const auto storage_of = [&cache, &family](std::string_view text) {
            core::result<laid_out_text> laid = cache.layout(request_of(text, family));
            REQUIRE(laid.has_value());
            return laid.value().glyphs.data();
        };

        // A run's glyphs live in its entry, so the storage names the entry: "aaa" in one, "xx" in the other.
        const positioned_glyph *aaa = storage_of("aaa");
        const positioned_glyph *xx = storage_of("xx");
        REQUIRE(aaa != xx);
        CHECK(storage_of("aaa") == aaa);

        // "aaa" was used last, so "00" takes the entry of "xx" and "aaa" is still a hit.
        CHECK(storage_of("00") == xx);
        CHECK(storage_of("aaa") == aaa);
    }

    TEST_CASE("layout_cache - a hit and an eviction by a run no longer than the entry held allocate nothing") {
        text_import_fixture fixture = {};
        const font_family family = kerned_family(fixture);
        layout_cache cache(4);
        const std::vector<std::string> warm = {"axaxaxaxaxaxaxaxaxaxaxaxaxax", "0000000000000000000000000000",
                                               "xxxxxxxxxxxxxxxxxxxxxxxxxxxx", "aaaaaaaaaaaaaaaaaaaaaaaaaaaa"};
        for (const std::string &text : warm) {
            CONJURE_REQUIRE_OK(cache.layout(request_of(text, family)));
        }
        const std::vector<std::string> evicting = {"ax0", "x0a0", "0a", "axa"};

        conjure::testing::allocation_scope scope = {};
        bool allOk = cache.layout(request_of(warm[3], family)).has_value();
        for (const std::string &text : evicting) {
            allOk = cache.layout(request_of(text, family)).has_value() && allOk;
        }
        const u64 allocations = scope.allocation_count();
        CHECK(allOk);
        CHECK(allocations == 0);

        // The gate counts: a run longer than any entry held grows that entry's storage.
        const std::string longer(64, 'a');
        scope.reset();
        const bool longerOk = cache.layout(request_of(longer, family)).has_value();
        const u64 longerAllocations = scope.allocation_count();
        CHECK(longerOk);
        CHECK(longerAllocations > 0);
    }
}
