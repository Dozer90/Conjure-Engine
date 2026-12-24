#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"

#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// text_layout.h (docs/design/19_ui_system.md 12.1.4, 12.2, 12.4, 22.2): the cooked family's accessors, the tofu
// fallback, single-line layout with kerning and a width limit, measure(), and the fixed-capacity cache whose eviction
// allocates nothing.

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
