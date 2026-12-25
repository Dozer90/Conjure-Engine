#pragma once

#include "conjure/core/types.h"

#include <array>
#include <string_view>

// The characters the kit adds to a role's font when a text first uses them (docs/design/04b_editor_widget_kit.md
// 3.16.2, text/added_glyphs.h): what European, African and Vietnamese languages in Latin script, everyday signs and
// log output need beyond the characters every role bakes (text/baked_characters.h). A character costs nothing until a
// text holds it, so the table takes whole Unicode blocks; one that no bundled font has still draws as '?'. Characters
// outside the table (Chinese, Cyrillic) need a font of their own and are never looked up. Private to
// conjure_editor_kit.

namespace conjure::editor::kit::text {

    /// <summary>
    /// An inclusive range of characters the kit adds on demand, and why.
    /// </summary>
    struct added_block {
        char32_t first = 0;
        char32_t last = 0;
        std::string_view reason = {};
    };

    /// <summary>
    /// The characters the kit adds on demand, ascending.
    /// </summary>
    inline constexpr std::array<added_block, 18> ADDED_BLOCKS = {{
        {0x00A0, 0x00FF, "Latin-1, which every role bakes: only what a chosen font lacks comes from another"},
        {0x0100, 0x024F, "European languages, Turkish, Croatian, Romanian, Pinyin, African capitals, Vietnamese"},
        {0x0250, 0x02FF, "African small letters, the Hawaiian okina, accents that stand alone"},
        {0x0300, 0x036F, "accents stored apart from their letter, as macOS stores file names"},
        {0x0394, 0x0394, "Delta, a difference"},
        {0x03A3, 0x03A3, "Sigma, a sum"},
        {0x03A9, 0x03A9, "Omega, the ohm"},
        {0x03BC, 0x03BC, "mu, the prefix micro"},
        {0x03C0, 0x03C0, "pi"},
        {0x1E00, 0x1EFF, "Vietnamese, Welsh, Yoruba, Igbo, Tamazight, the German capital sharp s"},
        {0x2000, 0x206F, "spaces, dashes, quotation marks and other punctuation"},
        {0x2070, 0x209F, "superscripts and subscripts"},
        {0x20A0, 0x20CF, "currencies"},
        {0x2100, 0x218F, "signs made of letters, fractions, Roman numerals"},
        {0x2190, 0x22FF, "arrows and mathematics"},
        {0x2300, 0x24FF, "keys, control characters, circled numbers"},
        {0x2500, 0x25FF, "table lines and shapes in logs"},
        {0x2600, 0x27BF, "check marks, stars and other signs"},
    }};

    /// <summary>
    /// Characters inside ADDED_BLOCKS without a picture of their own, which keep the '?' of a missing character: drawn
    /// as nothing, they would hide in a name, and the direction marks could make it read as another one.
    /// </summary>
    inline constexpr std::array<added_block, 5> INVISIBLE_CHARACTERS = {{
        {0x00AD, 0x00AD, "soft hyphen"},
        {0x034F, 0x034F, "grapheme joiner"},
        {0x200B, 0x200F, "zero-width space and joiners, direction marks"},
        {0x2028, 0x202E, "line and paragraph separators, direction embeddings"},
        {0x2060, 0x206F, "word joiner, invisible operators, direction isolates"},
    }};

    /// <summary>
    /// True for a character the kit adds to a font that lacks it.
    /// </summary>
    [[nodiscard]] constexpr bool added_on_demand(char32_t character) noexcept {
        const auto holds = [character](const added_block &block) {
            return character >= block.first && character <= block.last;
        };
        for (const added_block &block : ADDED_BLOCKS) {
            if (!holds(block)) {
                continue;
            }
            for (const added_block &invisible : INVISIBLE_CHARACTERS) {
                if (holds(invisible)) {
                    return false;
                }
            }
            return true;
        }
        return false;
    }

    /// <summary>
    /// The hyphens a font without the non-breaking hyphen U+2011 draws in its place, the best first.
    /// </summary>
    inline constexpr char32_t NON_BREAKING_HYPHEN = 0x2011;
    inline constexpr std::array<char32_t, 2> HYPHENS = {0x2010, 0x002D};

    /// <summary>
    /// How wide a space is when no font has it: as another character of the font, or a share of the em.
    /// </summary>
    struct space_width {
        char32_t character = 0;
        char32_t like = 0;          // as wide as this character; 0: 'ems' of the em
        f32 ems = 0.0f;
    };

    /// <summary>
    /// The spaces of ADDED_BLOCKS, by the widths Unicode gives them.
    /// </summary>
    inline constexpr std::array<space_width, 14> SPACE_WIDTHS = {{
        {0x00A0, U' ', 0.0f},           // no-break space
        {0x2000, 0, 0.5f},              // en quad
        {0x2001, 0, 1.0f},              // em quad
        {0x2002, 0, 0.5f},              // en space
        {0x2003, 0, 1.0f},              // em space
        {0x2004, 0, 1.0f / 3.0f},       // three-per-em space
        {0x2005, 0, 0.25f},             // four-per-em space
        {0x2006, 0, 1.0f / 6.0f},       // six-per-em space
        {0x2007, U'0', 0.0f},           // figure space
        {0x2008, U'.', 0.0f},           // punctuation space
        {0x2009, 0, 0.2f},              // thin space
        {0x200A, 0, 0.1f},              // hair space
        {0x202F, 0, 0.2f},              // narrow no-break space: French, before ; : ! ?
        {0x205F, 0, 4.0f / 18.0f},      // medium mathematical space
    }};

    static_assert(added_on_demand(0x1EA4) && added_on_demand(0x202F) && added_on_demand(0x2011));
    static_assert(!added_on_demand(0x00AD) && !added_on_demand(0x202E) && !added_on_demand(0x4E2D));
}
