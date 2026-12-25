#pragma once

#include "conjure/core/types.h"

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Accents stored apart from their letter (docs/design/04b_editor_widget_kit.md 3.16.2). A text may hold "e" followed by
// U+0301 in place of the one character U+00E9: macOS stores file names so, and some living languages (Yoruba, Navajo)
// have letters without a character of their own. Fonts place such an accent with rules ImGui does not read, so drawn
// as it stands it would land on the next letter. The typography therefore draws a letter and its accents as the
// composed character when the role's font can show it, and places any accent left over by hand (placed_accent). A
// letter that already holds an accent is taken apart first (Windows' Vietnamese keyboard types an e with a
// circumflex, then the dot below), and an accent placed above an i or a j takes the dot's place. The text itself
// never changes: what is copied, compared or stored keeps its characters.
//
// The compositions are the canonical ones of the Unicode Character Database, 16.0.0: every letter of the Latin blocks
// (U+00C0 to U+024F, U+1E00 to U+1EFF) that is a letter and one accent, two accents being two steps. Private to
// conjure_editor_kit.

namespace conjure::editor::kit::text {

    /// <summary>
    /// The most accents one letter takes; further ones stand alone.
    /// </summary>
    inline constexpr usize MAX_ACCENTS = 8;

    /// <summary>
    /// The most accents one composed character holds, and with them the most a letter is drawn with.
    /// </summary>
    inline constexpr usize MAX_LETTER_ACCENTS = 2;
    inline constexpr usize MAX_CLUSTER_ACCENTS = MAX_ACCENTS + MAX_LETTER_ACCENTS;

    /// <summary>
    /// Where an accent sits on its letter.
    /// </summary>
    enum class accent_place : u8 {
        ABOVE = 0,
        BELOW,
        THROUGH         // over the letter, at the height the font draws it (a stroke)
    };

    /// <summary>
    /// An accent the typography places by hand, over the letter at byte 'letter' of the drawn text.
    /// </summary>
    struct placed_accent {
        usize letter = 0;
        char32_t accent = 0;
        accent_place place = accent_place::ABOVE;
    };

    /// <summary>
    /// A text as it is drawn: its letters composed with their accents, and the accents left to place, in text order.
    /// </summary>
    struct accented_text {
        std::string text = {};
        std::vector<placed_accent> accents = {};
        usize caret = 0;                // where the caret given to compose_accents lands in 'text'
    };

    /// <summary>
    /// A letter with the accents that follow it.
    /// </summary>
    struct accent_cluster {
        char32_t letter = 0;                                // composed as far as the font can show it
        usize placed = 0;                                   // how many of 'accents' are placed by hand
        usize missing = 0;                                  // how many of 'unknown' no font has
        std::array<char32_t, MAX_CLUSTER_ACCENTS> accents = {};
        std::array<char32_t, MAX_CLUSTER_ACCENTS> unknown = {};     // kept as characters: the font draws its '?'
    };

    /// <summary>
    /// Whether a character can be drawn, getting its glyph ready when it can.
    /// </summary>
    using drawable_function = std::function<bool(char32_t)>;

    /// <summary>
    /// True when 'text' holds a byte outside ASCII. Pure.
    /// </summary>
    [[nodiscard]] bool holds_non_ascii(std::string_view text) noexcept;

    /// <summary>
    /// True when 'text' may hold an accent stored apart from its letter (the lead bytes of U+0300 to U+037F). Pure.
    /// </summary>
    [[nodiscard]] bool holds_accents(std::string_view text) noexcept;

    /// <summary>
    /// True for an accent that follows its letter (U+0300 to U+036F).
    /// </summary>
    [[nodiscard]] constexpr bool is_accent(char32_t character) noexcept {
        return character >= 0x0300 && character <= 0x036F;
    }

    [[nodiscard]] accent_place place_of(char32_t accent) noexcept;

    /// <summary>
    /// The one character a letter and an accent are together; 0 when there is none. Pure.
    /// </summary>
    [[nodiscard]] char32_t composed_letter(char32_t letter, char32_t accent) noexcept;

    /// <summary>
    /// Reads the first character of 'text' (as ImGui decodes it) and the accents that follow it, and gives the bytes
    /// they take: at least 1 for a text that is not empty. The accents, those the first character holds itself
    /// included, compose with the letter in the order Unicode gives them, whatever their order in the text, each only
    /// when 'drawable' takes the composed letter. An i or a j loses its dot to an accent placed above it. A first
    /// character that is itself an accent, or a control character, stands alone.
    /// </summary>
    [[nodiscard]] usize next_cluster(
      std::string_view text,
      const drawable_function &drawable,
      accent_cluster &outCluster
    );

    /// <summary>
    /// Writes 'text' as it is drawn to 'out', whose memory is kept from call to call. 'caret' is a byte of 'text';
    /// one inside a letter's accents lands after the composed letter.
    /// </summary>
    void compose_accents(
      std::string_view text,
      const drawable_function &drawable,
      accented_text &out,
      usize caret = 0
    );
}
