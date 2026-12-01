#include "renderer/debug_font.h"

#include <array>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    constexpr char32_t FIRST_GLYPH = 0x20;
    constexpr char32_t LAST_GLYPH = 0x7E;
    constexpr usize GLYPH_COUNT = static_cast<usize>(LAST_GLYPH - FIRST_GLYPH) + 1;

    /// <summary>
    /// One stroke from (x0, y0) to (x1, y1) in cell units, packed as debug_glyph_segment describes.
    /// </summary>
    [[nodiscard]] consteval debug_glyph_segment segment(i32 x0, i32 y0, i32 x1, i32 y1) {
        debug_glyph_segment packed = {};
        packed.from = static_cast<u8>((x0 << 4) | (y0 + DEBUG_FONT_DESCENDER));
        packed.to = static_cast<u8>((x1 << 4) | (y1 + DEBUG_FONT_DESCENDER));
        return packed;
    }

    /*-----------------------------------------------------------------------*/
    // The glyphs, one polyline after another: x from 0 to 4, y from -2 to 6, the baseline at 0.

    // '!'
    constexpr std::array EXCLAMATION = {
      segment(2, 6, 2, 2), segment(2, 1, 2, 0),
    };
    // '"'
    constexpr std::array QUOTE = {
      segment(1, 6, 1, 4), segment(3, 6, 3, 4),
    };
    // '#'
    constexpr std::array HASH = {
      segment(1, 0, 1, 6), segment(3, 0, 3, 6), segment(0, 2, 4, 2), segment(0, 4, 4, 4),
    };
    // '$'
    constexpr std::array DOLLAR = {
      segment(4, 5, 0, 5), segment(0, 5, 0, 3), segment(0, 3, 4, 3), segment(4, 3, 4, 1), segment(4, 1, 0, 1),
      segment(2, 6, 2, 0),
    };
    // '%'
    constexpr std::array PERCENT = {
      segment(0, 0, 4, 6), segment(0, 6, 1, 6), segment(1, 6, 1, 5), segment(1, 5, 0, 5), segment(0, 5, 0, 6),
      segment(3, 1, 4, 1), segment(4, 1, 4, 0), segment(4, 0, 3, 0), segment(3, 0, 3, 1),
    };
    // '&'
    constexpr std::array AMPERSAND = {
      segment(4, 0, 1, 4), segment(1, 4, 1, 5), segment(1, 5, 2, 6), segment(2, 6, 3, 5), segment(3, 5, 0, 2),
      segment(0, 2, 0, 1), segment(0, 1, 1, 0), segment(1, 0, 2, 0), segment(2, 0, 4, 2),
    };
    // '''
    constexpr std::array APOSTROPHE = {
      segment(2, 6, 2, 4),
    };
    // '('
    constexpr std::array PAREN_OPEN = {
      segment(3, 6, 1, 4), segment(1, 4, 1, 2), segment(1, 2, 3, 0),
    };
    // ')'
    constexpr std::array PAREN_CLOSE = {
      segment(1, 6, 3, 4), segment(3, 4, 3, 2), segment(3, 2, 1, 0),
    };
    // '*'
    constexpr std::array ASTERISK = {
      segment(2, 5, 2, 1), segment(0, 4, 4, 2), segment(0, 2, 4, 4),
    };
    // '+'
    constexpr std::array PLUS = {
      segment(2, 5, 2, 1), segment(0, 3, 4, 3),
    };
    // ','
    constexpr std::array COMMA = {
      segment(2, 1, 2, 0), segment(2, 0, 1, -1),
    };
    // '-'
    constexpr std::array MINUS = {
      segment(0, 3, 4, 3),
    };
    // '.'
    constexpr std::array PERIOD = {
      segment(2, 1, 2, 0),
    };
    // '/'
    constexpr std::array SLASH = {
      segment(0, 0, 4, 6),
    };
    // '0'
    constexpr std::array DIGIT_0 = {
      segment(0, 0, 4, 0), segment(4, 0, 4, 6), segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 6),
    };
    // '1'
    constexpr std::array DIGIT_1 = {
      segment(1, 5, 2, 6), segment(2, 6, 2, 0), segment(1, 0, 3, 0),
    };
    // '2'
    constexpr std::array DIGIT_2 = {
      segment(0, 6, 4, 6), segment(4, 6, 4, 3), segment(4, 3, 0, 3), segment(0, 3, 0, 0), segment(0, 0, 4, 0),
    };
    // '3'
    constexpr std::array DIGIT_3 = {
      segment(0, 6, 4, 6), segment(4, 6, 4, 0), segment(4, 0, 0, 0), segment(1, 3, 4, 3),
    };
    // '4'
    constexpr std::array DIGIT_4 = {
      segment(0, 6, 0, 3), segment(0, 3, 4, 3), segment(4, 6, 4, 0),
    };
    // '5'
    constexpr std::array DIGIT_5 = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 4), segment(0, 4, 3, 4), segment(3, 4, 4, 3), segment(4, 3, 4, 1),
      segment(4, 1, 3, 0), segment(3, 0, 0, 0),
    };
    // '6'
    constexpr std::array DIGIT_6 = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 0), segment(4, 0, 4, 3), segment(4, 3, 0, 3),
    };
    // '7'
    constexpr std::array DIGIT_7 = {
      segment(0, 6, 4, 6), segment(4, 6, 1, 0),
    };
    // '8'
    constexpr std::array DIGIT_8 = {
      segment(0, 0, 4, 0), segment(4, 0, 4, 6), segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 3, 4, 3),
    };
    // '9'
    constexpr std::array DIGIT_9 = {
      segment(0, 0, 4, 0), segment(4, 0, 4, 6), segment(4, 6, 0, 6), segment(0, 6, 0, 3), segment(0, 3, 4, 3),
    };
    // ':'
    constexpr std::array COLON = {
      segment(2, 5, 2, 4), segment(2, 2, 2, 1),
    };
    // ';'
    constexpr std::array SEMICOLON = {
      segment(2, 5, 2, 4), segment(2, 2, 2, 0), segment(2, 0, 1, -1),
    };
    // '<'
    constexpr std::array LESS = {
      segment(4, 6, 0, 3), segment(0, 3, 4, 0),
    };
    // '='
    constexpr std::array EQUALS = {
      segment(0, 4, 4, 4), segment(0, 2, 4, 2),
    };
    // '>'
    constexpr std::array GREATER = {
      segment(0, 6, 4, 3), segment(4, 3, 0, 0),
    };
    // '?'
    constexpr std::array QUESTION = {
      segment(0, 5, 1, 6), segment(1, 6, 3, 6), segment(3, 6, 4, 5), segment(4, 5, 4, 4), segment(4, 4, 2, 3),
      segment(2, 3, 2, 2), segment(2, 1, 2, 0),
    };
    // '@'
    constexpr std::array AT = {
      segment(3, 2, 3, 4), segment(3, 4, 1, 4), segment(1, 4, 1, 2), segment(1, 2, 4, 2), segment(4, 2, 4, 6),
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 0),
    };
    // 'A'
    constexpr std::array LETTER_A = {
      segment(0, 0, 0, 4), segment(0, 4, 2, 6), segment(2, 6, 4, 4), segment(4, 4, 4, 0), segment(0, 3, 4, 3),
    };
    // 'B'
    constexpr std::array LETTER_B = {
      segment(0, 0, 0, 6), segment(0, 6, 3, 6), segment(3, 6, 4, 5), segment(4, 5, 4, 4), segment(4, 4, 3, 3),
      segment(3, 3, 0, 3), segment(3, 3, 4, 2), segment(4, 2, 4, 1), segment(4, 1, 3, 0), segment(3, 0, 0, 0),
    };
    // 'C'
    constexpr std::array LETTER_C = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 0),
    };
    // 'D'
    constexpr std::array LETTER_D = {
      segment(0, 0, 0, 6), segment(0, 6, 2, 6), segment(2, 6, 4, 4), segment(4, 4, 4, 2), segment(4, 2, 2, 0),
      segment(2, 0, 0, 0),
    };
    // 'E'
    constexpr std::array LETTER_E = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 0), segment(0, 3, 3, 3),
    };
    // 'F'
    constexpr std::array LETTER_F = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 3, 3, 3),
    };
    // 'G'
    constexpr std::array LETTER_G = {
      segment(4, 6, 0, 6), segment(0, 6, 0, 0), segment(0, 0, 4, 0), segment(4, 0, 4, 3), segment(4, 3, 2, 3),
    };
    // 'H'
    constexpr std::array LETTER_H = {
      segment(0, 0, 0, 6), segment(4, 0, 4, 6), segment(0, 3, 4, 3),
    };
    // 'I'
    constexpr std::array LETTER_I = {
      segment(1, 6, 3, 6), segment(2, 6, 2, 0), segment(1, 0, 3, 0),
    };
    // 'J'
    constexpr std::array LETTER_J = {
      segment(4, 6, 4, 1), segment(4, 1, 3, 0), segment(3, 0, 1, 0), segment(1, 0, 0, 1),
    };
    // 'K'
    constexpr std::array LETTER_K = {
      segment(0, 0, 0, 6), segment(4, 6, 0, 2), segment(1, 3, 4, 0),
    };
    // 'L'
    constexpr std::array LETTER_L = {
      segment(0, 6, 0, 0), segment(0, 0, 4, 0),
    };
    // 'M'
    constexpr std::array LETTER_M = {
      segment(0, 0, 0, 6), segment(0, 6, 2, 3), segment(2, 3, 4, 6), segment(4, 6, 4, 0),
    };
    // 'N'
    constexpr std::array LETTER_N = {
      segment(0, 0, 0, 6), segment(0, 6, 4, 0), segment(4, 0, 4, 6),
    };
    // 'O'
    constexpr std::array LETTER_O = {
      segment(0, 0, 0, 6), segment(0, 6, 4, 6), segment(4, 6, 4, 0), segment(4, 0, 0, 0),
    };
    // 'P'
    constexpr std::array LETTER_P = {
      segment(0, 0, 0, 6), segment(0, 6, 4, 6), segment(4, 6, 4, 3), segment(4, 3, 0, 3),
    };
    // 'Q'
    constexpr std::array LETTER_Q = {
      segment(0, 0, 0, 6), segment(0, 6, 4, 6), segment(4, 6, 4, 0), segment(4, 0, 0, 0), segment(2, 1, 4, -1),
    };
    // 'R'
    constexpr std::array LETTER_R = {
      segment(0, 0, 0, 6), segment(0, 6, 4, 6), segment(4, 6, 4, 3), segment(4, 3, 0, 3), segment(1, 3, 4, 0),
    };
    // 'S'
    constexpr std::array LETTER_S = {
      segment(4, 5, 3, 6), segment(3, 6, 1, 6), segment(1, 6, 0, 5), segment(0, 5, 0, 4), segment(0, 4, 1, 3),
      segment(1, 3, 3, 3), segment(3, 3, 4, 2), segment(4, 2, 4, 1), segment(4, 1, 3, 0), segment(3, 0, 1, 0),
      segment(1, 0, 0, 1),
    };
    // 'T'
    constexpr std::array LETTER_T = {
      segment(0, 6, 4, 6), segment(2, 6, 2, 0),
    };
    // 'U'
    constexpr std::array LETTER_U = {
      segment(0, 6, 0, 0), segment(0, 0, 4, 0), segment(4, 0, 4, 6),
    };
    // 'V'
    constexpr std::array LETTER_V = {
      segment(0, 6, 2, 0), segment(2, 0, 4, 6),
    };
    // 'W'
    constexpr std::array LETTER_W = {
      segment(0, 6, 1, 0), segment(1, 0, 2, 3), segment(2, 3, 3, 0), segment(3, 0, 4, 6),
    };
    // 'X'
    constexpr std::array LETTER_X = {
      segment(0, 0, 4, 6), segment(0, 6, 4, 0),
    };
    // 'Y'
    constexpr std::array LETTER_Y = {
      segment(0, 6, 2, 3), segment(2, 3, 4, 6), segment(2, 3, 2, 0),
    };
    // 'Z'
    constexpr std::array LETTER_Z = {
      segment(0, 6, 4, 6), segment(4, 6, 0, 0), segment(0, 0, 4, 0),
    };
    // '['
    constexpr std::array BRACKET_OPEN = {
      segment(3, 6, 1, 6), segment(1, 6, 1, 0), segment(1, 0, 3, 0),
    };
    // '\'
    constexpr std::array BACKSLASH = {
      segment(0, 6, 4, 0),
    };
    // ']'
    constexpr std::array BRACKET_CLOSE = {
      segment(1, 6, 3, 6), segment(3, 6, 3, 0), segment(3, 0, 1, 0),
    };
    // '^'
    constexpr std::array CARET = {
      segment(0, 4, 2, 6), segment(2, 6, 4, 4),
    };
    // '_'
    constexpr std::array UNDERSCORE = {
      segment(0, -1, 4, -1),
    };
    // '`'
    constexpr std::array GRAVE = {
      segment(1, 6, 2, 5),
    };
    // '{'
    constexpr std::array BRACE_OPEN = {
      segment(3, 6, 2, 6), segment(2, 6, 2, 4), segment(2, 4, 1, 3), segment(1, 3, 2, 2), segment(2, 2, 2, 0),
      segment(2, 0, 3, 0),
    };
    // '|'
    constexpr std::array BAR = {
      segment(2, 6, 2, -1),
    };
    // '}'
    constexpr std::array BRACE_CLOSE = {
      segment(1, 6, 2, 6), segment(2, 6, 2, 4), segment(2, 4, 3, 3), segment(3, 3, 2, 2), segment(2, 2, 2, 0),
      segment(2, 0, 1, 0),
    };
    // '~'
    constexpr std::array TILDE = {
      segment(0, 3, 1, 4), segment(1, 4, 3, 2), segment(3, 2, 4, 3),
    };

    /// <summary>
    /// The strokes of 0x20 to 0x7E in code point order. The lowercase letters reuse the uppercase strokes.
    /// </summary>
    constexpr std::array<std::span<const debug_glyph_segment>, GLYPH_COUNT> GLYPHS = {{
      std::span<const debug_glyph_segment>(), EXCLAMATION, QUOTE, HASH, DOLLAR, PERCENT, AMPERSAND, APOSTROPHE,
      PAREN_OPEN, PAREN_CLOSE, ASTERISK, PLUS, COMMA, MINUS, PERIOD, SLASH, DIGIT_0, DIGIT_1, DIGIT_2, DIGIT_3,
      DIGIT_4, DIGIT_5, DIGIT_6, DIGIT_7, DIGIT_8, DIGIT_9, COLON, SEMICOLON, LESS, EQUALS, GREATER, QUESTION, AT,
      LETTER_A, LETTER_B, LETTER_C, LETTER_D, LETTER_E, LETTER_F, LETTER_G, LETTER_H, LETTER_I, LETTER_J, LETTER_K,
      LETTER_L, LETTER_M, LETTER_N, LETTER_O, LETTER_P, LETTER_Q, LETTER_R, LETTER_S, LETTER_T, LETTER_U, LETTER_V,
      LETTER_W, LETTER_X, LETTER_Y, LETTER_Z, BRACKET_OPEN, BACKSLASH, BRACKET_CLOSE, CARET, UNDERSCORE, GRAVE,
      LETTER_A, LETTER_B, LETTER_C, LETTER_D, LETTER_E, LETTER_F, LETTER_G, LETTER_H, LETTER_I, LETTER_J, LETTER_K,
      LETTER_L, LETTER_M, LETTER_N, LETTER_O, LETTER_P, LETTER_Q, LETTER_R, LETTER_S, LETTER_T, LETTER_U, LETTER_V,
      LETTER_W, LETTER_X, LETTER_Y, LETTER_Z, BRACE_OPEN, BAR, BRACE_CLOSE, TILDE,
    }};

    [[nodiscard]] bool is_continuation(char byte) noexcept {
        return (static_cast<u8>(byte) & 0xC0u) == 0x80u;
    }
}

std::span<const debug_glyph_segment> conjure::renderer::debug_glyph(char32_t codePoint) noexcept {
    if (codePoint < FIRST_GLYPH || codePoint > LAST_GLYPH) {
        return QUESTION;
    }
    return GLYPHS[static_cast<usize>(codePoint - FIRST_GLYPH)];
}

char32_t conjure::renderer::next_utf8_code_point(std::string_view utf8, usize &offset) noexcept {
    if (offset >= utf8.size()) {
        offset = utf8.size();
        return INVALID_CODE_POINT;
    }
    const u8 lead = static_cast<u8>(utf8[offset]);
    if (lead < 0x80u) {
        ++offset;
        return static_cast<char32_t>(lead);
    }

    // The sequence length, the payload bits of the lead byte and the smallest value that needs this length (a
    // smaller one is an overlong form).
    usize length = 0;
    char32_t codePoint = 0;
    char32_t smallest = 0;
    if ((lead & 0xE0u) == 0xC0u) {
        length = 2;
        codePoint = static_cast<char32_t>(lead & 0x1Fu);
        smallest = 0x80;
    } else if ((lead & 0xF0u) == 0xE0u) {
        length = 3;
        codePoint = static_cast<char32_t>(lead & 0x0Fu);
        smallest = 0x800;
    } else if ((lead & 0xF8u) == 0xF0u) {
        length = 4;
        codePoint = static_cast<char32_t>(lead & 0x07u);
        smallest = 0x10000;
    } else {
        ++offset;
        return INVALID_CODE_POINT;
    }
    if (utf8.size() - offset < length) {
        ++offset;
        return INVALID_CODE_POINT;
    }
    for (usize index = 1; index < length; ++index) {
        const char byte = utf8[offset + index];
        if (!is_continuation(byte)) {
            ++offset;
            return INVALID_CODE_POINT;
        }
        codePoint = static_cast<char32_t>((codePoint << 6) | (static_cast<u8>(byte) & 0x3Fu));
    }
    const bool surrogate = codePoint >= 0xD800 && codePoint <= 0xDFFF;
    if (codePoint < smallest || codePoint > 0x10FFFF || surrogate) {
        ++offset;
        return INVALID_CODE_POINT;
    }
    offset += length;
    return codePoint;
}

usize conjure::renderer::utf8_prefix_length(std::string_view utf8, usize maxBytes) noexcept {
    if (utf8.size() <= maxBytes) {
        return utf8.size();
    }
    // utf8[length] is the first byte left out: while it continues a sequence, the cut is inside that sequence.
    usize length = maxBytes;
    for (u32 step = 0; step < 3 && length > 0 && is_continuation(utf8[length]); ++step) {
        --length;
    }
    return length;
}
