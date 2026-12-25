#include "conjure/testing/doctest.h"

#include "editor/kit/text/accents.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>

// accents.h (private): a letter and the accents stored after it, composed into one character when the font can show it,
// the accents left to place, and the caret that moves along (docs/design/04b_editor_widget_kit.md 3.16.2).

using namespace conjure;
using namespace conjure::editor::kit::text;

namespace {
    const drawable_function EVERY_CHARACTER = [](char32_t) { return true; };

    struct composed_pair {
        std::string_view apart = {};
        std::string_view together = {};
    };

    [[nodiscard]] accented_text composed(
      std::string_view text,
      const drawable_function &drawable = EVERY_CHARACTER,
      usize caret = 0
    ) {
        accented_text out = {};
        compose_accents(text, drawable, out, caret);
        return out;
    }
}

TEST_SUITE("editor/kit/text/accents") {
    TEST_CASE("holds_non_ascii - finds a byte outside ASCII at any place of a text") {
        CHECK_FALSE(holds_non_ascii(""));
        for (usize length = 1; length <= 20; ++length) {
            std::string text(length, 'a');
            CHECK_FALSE(holds_non_ascii(text));
            for (usize index = 0; index < length; ++index) {
                text[index] = '\x80';
                CAPTURE(length);
                CAPTURE(index);
                CHECK(holds_non_ascii(text));
                text[index] = 'a';
            }
        }
    }

    TEST_CASE("holds_accents - true for an accent apart from its letter, not for a letter that has one") {
        CHECK(holds_accents("e\xCC\x81"));          // U+0301
        CHECK(holds_accents("o\xCD\xA1"));          // U+0361
        CHECK_FALSE(holds_accents("plain"));
        CHECK_FALSE(holds_accents("\u00E9 \u1EA5 \u2192 \u4E2D"));
    }

    TEST_CASE("compose_accents - letters of European and Vietnamese names become the characters they are") {
        constexpr std::array<composed_pair, 13> PAIRS = {{
            {"Cafe\u0301", "Caf\u00E9"},
            {"A\u030Angstro\u0308m", "\u00C5ngstr\u00F6m"},
            {"Dvor\u030Ca\u0301k", "Dvo\u0159\u00E1k"},
            {"S\u0326tefan", "\u0218tefan"},
            {"I\u0307stanbul", "\u0130stanbul"},
            {"Vie\u0323\u0302t", "Vi\u1EC7t"},              // the order Unicode stores: the dot first
            {"Vie\u0302\u0323t", "Vi\u1EC7t"},              // and the other one
            {"u\u031B\u0301", "\u1EE9"},                    // a horn, then an accent
            {"Vi\u00EA\u0323t", "Vi\u1EC7t"},               // as Windows' Vietnamese keyboard types it
            {"\u00E2\u0323\u0103\u0323", "\u1EAD\u1EB7"},
            {"\u00D4\u0323", "\u1ED8"},
            {"\u00F3\u031B", "\u1EDB"},                    // the horn after the accent
            {"\u0107\u0327", "\u1E09"},                    // a cedilla after the accent
        }};
        for (const composed_pair &pair : PAIRS) {
            CAPTURE(pair.together);
            const accented_text out = composed(pair.apart);
            CHECK(out.text == pair.together);
            CHECK(out.accents.empty());
        }
    }

    TEST_CASE("compose_accents - an accent without a composed character is left to place on its letter") {
        const accented_text above = composed("av\u0301x");
        CHECK(above.text == "avx");
        REQUIRE(above.accents.size() == 1);
        CHECK(above.accents[0].letter == 1);
        CHECK(above.accents[0].accent == 0x0301);
        CHECK(above.accents[0].place == accent_place::ABOVE);

        // Yoruba: the dot below composes, the acute after it does not.
        const accented_text both = composed("\u1ECD\u0301");
        CHECK(both.text == "\u1ECD");
        REQUIRE(both.accents.size() == 1);
        CHECK(both.accents[0].accent == 0x0301);

        const accented_text below = composed("x\u0323");
        REQUIRE(below.accents.size() == 1);
        CHECK(below.accents[0].place == accent_place::BELOW);
        CHECK(place_of(0x0335) == accent_place::THROUGH);
    }

    TEST_CASE("compose_accents - an accent placed above an i or a j takes the dot's place") {
        // What "\u0130" becomes in lower case in Python and JavaScript.
        const accented_text dot = composed("i\u0307stanbul");
        CHECK(dot.text == "\u0131stanbul");
        REQUIRE(dot.accents.size() == 1);
        CHECK(dot.accents[0].accent == 0x0307);
        CHECK(composed("j\u0301").text == "\u0237");

        // Navajo and Igbo: the ogonek and the dot below are placed too, before what stands above.
        for (const auto &[text, below] : {std::pair("a\u012F\u0301", 0x0328), std::pair("ai\u0323\u0301", 0x0323)}) {
            CAPTURE(below);
            const accented_text both = composed(text);
            CHECK(both.text == "a\u0131");
            REQUIRE(both.accents.size() == 2);
            CHECK(both.accents[0].letter == 1);
            CHECK(both.accents[0].accent == static_cast<char32_t>(below));
            CHECK(both.accents[0].place == accent_place::BELOW);
            CHECK(both.accents[1].accent == 0x0301);
            CHECK(both.accents[1].place == accent_place::ABOVE);
        }

        // Unicode's own characters, an accent below alone and a font without the dotless letter keep the letter.
        CHECK(composed("i\u0301").text == "\u00ED");
        CHECK(composed("\u00ED\u0302").text == "\u00ED");
        CHECK(composed("j\u0323").text == "j");
        const drawable_function noDotless = [](char32_t character) { return character != 0x0131; };
        CHECK(composed("i\u0307", noDotless).text == "i");
        CHECK(composed("i\u0307", noDotless).accents.size() == 1);
    }

    TEST_CASE("compose_accents - a letter keeps the accent it holds when no font has that accent by itself") {
        const drawable_function noCircumflex = [](char32_t character) {
            return character != 0x0302 && character != 0x1EC7;
        };
        const accented_text out = composed("\u00EA\u0323", noCircumflex);
        CHECK(out.text == "\u00EA");
        REQUIRE(out.accents.size() == 1);
        CHECK(out.accents[0].accent == 0x0323);
    }

    TEST_CASE("compose_accents - an accent left over keeps later ones of its kind from the letter") {
        // n with a circumflex has no character, so the tilde over it is not the one of an n with a tilde.
        const accented_text out = composed("n\u0302\u0303");
        CHECK(out.text == "n");
        REQUIRE(out.accents.size() == 2);
        CHECK(out.accents[0].accent == 0x0302);
        CHECK(out.accents[1].accent == 0x0303);
    }

    TEST_CASE("compose_accents - a composed character the font lacks is not used, nor an accent it lacks") {
        const drawable_function noComposed = [](char32_t character) { return character != 0x00E9; };
        const accented_text placed = composed("e\u0301", noComposed);
        CHECK(placed.text == "e");
        CHECK(placed.accents.size() == 1);
        const drawable_function ascii = [](char32_t character) { return character < 0x80; };
        const accented_text missing = composed("e\u0301", ascii);
        CHECK(missing.text == "e\u0301");
        CHECK(missing.accents.empty());
    }

    TEST_CASE("compose_accents - an accent first, after a line's end or past the most a letter takes stands alone") {
        CHECK(composed("\u0301x").text == "\u0301x");
        CHECK(composed("a\n\u0301").text == "a\n\u0301");
        std::string many = "a";
        for (usize index = 0; index < MAX_ACCENTS + 1; ++index) {
            many += "\u0316";
        }
        const accented_text out = composed(many);
        CHECK(out.text == "a\u0316");
        CHECK(out.accents.size() == MAX_ACCENTS);
    }

    TEST_CASE("compose_accents - the caret lands before its letter, or after it from inside its accents") {
        constexpr std::string_view SAMPLE = "ae\u0301x";      // bytes: a, e, two of the accent, x
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 0).caret == 0);
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 1).caret == 1);
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 2).caret == 3);
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 4).caret == 3);
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 5).caret == 4);
        CHECK(composed(SAMPLE, EVERY_CHARACTER, 99).caret > 4);
    }

    TEST_CASE("compose_accents - a text without accents, a zero and invalid bytes keep their characters") {
        CHECK(composed("").text.empty());
        CHECK(composed("a\u1EA5\u4E2D b").text == "a\u1EA5\u4E2D b");
        const std::string_view zero("a\0b", 3);
        CHECK(composed(zero).text == zero);
        // ImGui reads an invalid byte as U+FFFD.
        CHECK(composed("a\xFF" "b").text == "a\uFFFD" "b");
    }

    TEST_CASE("next_cluster - gives the bytes of a letter with its accents, whatever the font has") {
        accent_cluster cluster = {};
        CHECK(next_cluster("", EVERY_CHARACTER, cluster) == 0);
        CHECK(next_cluster("ab", EVERY_CHARACTER, cluster) == 1);
        CHECK(next_cluster("e\u0302\u0301x", EVERY_CHARACTER, cluster) == 5);
        CHECK(cluster.letter == 0x1EBF);
        CHECK(cluster.placed == 0);
        CHECK(next_cluster("e\u0302\u0301x", [](char32_t) { return false; }, cluster) == 5);
        CHECK(cluster.letter == U'e');
        CHECK(cluster.missing == 2);
    }
}
