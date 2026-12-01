#include "conjure/testing/doctest.h"

#include "renderer/debug_font.h"

#include "conjure/core/types.h"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

// debug_font.h (wave 3 GAP-CSHARP 2.5): the built-in stroke font of debug text. Every printable ASCII glyph has
// strokes inside the cell, lowercase shares the uppercase strokes, everything else draws '?', and the UTF-8
// helpers decode and cut text without splitting a code point.

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr char32_t FIRST_PRINTABLE = 0x20;
    constexpr char32_t LAST_PRINTABLE = 0x7E;

    /// <summary>
    /// Up to 16 decoded code points and how many there are.
    /// </summary>
    struct decoded_text {
        std::array<char32_t, 16> codePoints = {};
        usize count = 0;
    };

    /// <summary>
    /// Every code point of 'utf8' in order, decoded with next_utf8_code_point, at most 16 of them.
    /// </summary>
    [[nodiscard]] decoded_text decode_all(std::string_view utf8) {
        decoded_text decoded = {};
        usize offset = 0;
        while (offset < utf8.size() && decoded.count < decoded.codePoints.size()) {
            decoded.codePoints[decoded.count] = next_utf8_code_point(utf8, offset);
            ++decoded.count;
        }
        return decoded;
    }

    [[nodiscard]] bool same_strokes(std::span<const debug_glyph_segment> a, std::span<const debug_glyph_segment> b) {
        return a.data() == b.data() && a.size() == b.size();
    }
}

TEST_SUITE("renderer/debug_font") {

    TEST_CASE("debug_font - the constants describe a 4 x 6 cell with a descender, an advance and a line height") {
        CHECK(DEBUG_FONT_CELL_WIDTH == 4);
        CHECK(DEBUG_FONT_CELL_HEIGHT == 6);
        CHECK(DEBUG_FONT_DESCENDER == 2);
        CHECK(DEBUG_FONT_ADVANCE == 5);
        CHECK(DEBUG_FONT_LINE_HEIGHT == 9);
        // A gap between neighbouring glyphs and between a descender and the next line's caps.
        CHECK(DEBUG_FONT_ADVANCE > DEBUG_FONT_CELL_WIDTH);
        CHECK(DEBUG_FONT_LINE_HEIGHT > DEBUG_FONT_CELL_HEIGHT + DEBUG_FONT_DESCENDER);
        CHECK(INVALID_CODE_POINT == 0xFFFD);
    }

    TEST_CASE("debug_glyph_segment - unpacks both ends with the descender bias removed") {
        debug_glyph_segment segment = {};
        segment.from = static_cast<u8>((3 << 4) | (0 + DEBUG_FONT_DESCENDER));
        segment.to = static_cast<u8>((4 << 4) | (-2 + DEBUG_FONT_DESCENDER));
        CHECK(segment.from_x() == 3);
        CHECK(segment.from_y() == 0);
        CHECK(segment.to_x() == 4);
        CHECK(segment.to_y() == -2);
        const debug_glyph_segment copy = segment;
        CHECK(copy == segment);
        CHECK(sizeof(debug_glyph_segment) == 2);
    }

    TEST_CASE("debug_glyph - every printable character but the space has strokes inside the cell") {
        usize total = 0;
        for (char32_t codePoint = FIRST_PRINTABLE; codePoint <= LAST_PRINTABLE; ++codePoint) {
            CAPTURE(static_cast<u32>(codePoint));
            const std::span<const debug_glyph_segment> strokes = debug_glyph(codePoint);
            if (codePoint == U' ') {
                CHECK(strokes.empty());
                continue;
            }
            CHECK_FALSE(strokes.empty());
            for (const debug_glyph_segment &segment : strokes) {
                CHECK(segment.from_x() >= 0);
                CHECK(segment.from_x() <= DEBUG_FONT_CELL_WIDTH);
                CHECK(segment.to_x() >= 0);
                CHECK(segment.to_x() <= DEBUG_FONT_CELL_WIDTH);
                CHECK(segment.from_y() >= -DEBUG_FONT_DESCENDER);
                CHECK(segment.from_y() <= DEBUG_FONT_CELL_HEIGHT);
                CHECK(segment.to_y() >= -DEBUG_FONT_DESCENDER);
                CHECK(segment.to_y() <= DEBUG_FONT_CELL_HEIGHT);
                // A stroke has length: two equal ends would draw nothing.
                CHECK_FALSE(segment.from == segment.to);
            }
            total += strokes.size();
        }
        // Small enough to stay a debug font: two bytes a stroke, well under 1 KiB in all.
        CHECK(total * sizeof(debug_glyph_segment) < 1024);
    }

    TEST_CASE("debug_glyph - lowercase letters draw the uppercase strokes") {
        for (char32_t letter = U'a'; letter <= U'z'; ++letter) {
            CAPTURE(static_cast<u32>(letter));
            CHECK(same_strokes(debug_glyph(letter), debug_glyph(letter - 0x20)));
        }
    }

    TEST_CASE("debug_glyph - glyphs that look alike are told apart") {
        // The pairs a stroke font tends to merge; each must keep strokes of its own.
        constexpr std::array<std::array<char32_t, 2>, 5> PAIRS = {{
          {{U'0', U'O'}}, {{U'5', U'S'}}, {{U'1', U'I'}}, {{U'2', U'Z'}}, {{U'8', U'B'}},
        }};
        for (const std::array<char32_t, 2> &pair : PAIRS) {
            CAPTURE(static_cast<u32>(pair[0]));
            const std::span<const debug_glyph_segment> first = debug_glyph(pair[0]);
            const std::span<const debug_glyph_segment> second = debug_glyph(pair[1]);
            const bool equalStrokes = first.size() == second.size()
              && std::equal(first.begin(), first.end(), second.begin());
            CHECK_FALSE(equalStrokes);
        }
    }

    TEST_CASE("debug_glyph - anything outside printable ASCII draws a question mark") {
        const std::span<const debug_glyph_segment> question = debug_glyph(U'?');
        REQUIRE_FALSE(question.empty());
        SUBCASE("a letter with a diacritic, U+00E9") {
            CHECK(same_strokes(debug_glyph(U'é'), question));
        }
        SUBCASE("the replacement character of invalid UTF-8") {
            CHECK(same_strokes(debug_glyph(INVALID_CODE_POINT), question));
        }
        SUBCASE("control characters and DEL") {
            CHECK(same_strokes(debug_glyph(U'\t'), question));
            CHECK(same_strokes(debug_glyph(U'\n'), question));
            CHECK(same_strokes(debug_glyph(0x00), question));
            CHECK(same_strokes(debug_glyph(0x7F), question));
        }
        SUBCASE("beyond the basic plane") {
            CHECK(same_strokes(debug_glyph(0x1F600), question));
            CHECK(same_strokes(debug_glyph(0x10FFFF), question));
        }
    }

    TEST_CASE("next_utf8_code_point - decodes one to four byte sequences") {
        const decoded_text decoded = decode_all("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z");
        REQUIRE(decoded.count == 5);
        CHECK(decoded.codePoints[0] == U'A');
        CHECK(decoded.codePoints[1] == 0x00E9);
        CHECK(decoded.codePoints[2] == 0x20AC);
        CHECK(decoded.codePoints[3] == 0x1F600);
        CHECK(decoded.codePoints[4] == U'z');
        // U+00E9 decodes to a code point the font draws as '?'.
        CHECK(same_strokes(debug_glyph(decoded.codePoints[1]), debug_glyph(U'?')));
    }

    TEST_CASE("next_utf8_code_point - a malformed sequence yields the replacement character one byte at a time") {
        SUBCASE("a stray continuation byte") {
            const decoded_text decoded = decode_all("\x80" "A");
            REQUIRE(decoded.count == 2);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
            CHECK(decoded.codePoints[1] == U'A');
        }
        SUBCASE("a sequence cut short by the end") {
            const decoded_text decoded = decode_all("\xE2\x82");
            REQUIRE(decoded.count == 2);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
            CHECK(decoded.codePoints[1] == INVALID_CODE_POINT);
        }
        SUBCASE("a sequence cut short by a byte that does not continue it") {
            const decoded_text decoded = decode_all("\xC3" "A");
            REQUIRE(decoded.count == 2);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
            CHECK(decoded.codePoints[1] == U'A');
        }
        SUBCASE("an overlong form") {
            const decoded_text decoded = decode_all("\xC0\xAF");
            REQUIRE(decoded.count == 2);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
            CHECK(decoded.codePoints[1] == INVALID_CODE_POINT);
        }
        SUBCASE("a surrogate") {
            const decoded_text decoded = decode_all("\xED\xA0\x80");
            REQUIRE(decoded.count == 3);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
        }
        SUBCASE("a value above U+10FFFF") {
            const decoded_text decoded = decode_all("\xF4\x90\x80\x80");
            REQUIRE(decoded.count == 4);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
        }
        SUBCASE("a byte that never occurs in UTF-8") {
            const decoded_text decoded = decode_all("\xFF");
            REQUIRE(decoded.count == 1);
            CHECK(decoded.codePoints[0] == INVALID_CODE_POINT);
        }
    }

    TEST_CASE("next_utf8_code_point - at the end yields the replacement character and stays at the end") {
        const std::string_view text = "A";
        usize offset = 1;
        CHECK(next_utf8_code_point(text, offset) == INVALID_CODE_POINT);
        CHECK(offset == 1);
        offset = 7;
        CHECK(next_utf8_code_point(text, offset) == INVALID_CODE_POINT);
        CHECK(offset == 1);
        usize emptyOffset = 0;
        CHECK(next_utf8_code_point(std::string_view(), emptyOffset) == INVALID_CODE_POINT);
        CHECK(emptyOffset == 0);
    }

    TEST_CASE("utf8_prefix_length - cuts before a code point it would split") {
        // "a" then U+20AC (three bytes) then "b": five bytes.
        const std::string_view text = "a\xE2\x82\xAC" "b";
        CHECK(utf8_prefix_length(text, 6) == 5);
        CHECK(utf8_prefix_length(text, 5) == 5);
        CHECK(utf8_prefix_length(text, 4) == 4);
        CHECK(utf8_prefix_length(text, 3) == 1);
        CHECK(utf8_prefix_length(text, 2) == 1);
        CHECK(utf8_prefix_length(text, 1) == 1);
        CHECK(utf8_prefix_length(text, 0) == 0);
        CHECK(utf8_prefix_length(std::string_view(), 4) == 0);
        // Malformed text with more continuation bytes than a sequence holds moves back three at most.
        const std::string_view continuations = "\x80\x80\x80\x80\x80\x80";
        CHECK(utf8_prefix_length(continuations, 5) == 2);
    }
}
