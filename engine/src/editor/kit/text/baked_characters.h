#pragma once

#include "conjure/core/types.h"
#include "conjure/text/font_check.h"

#include <array>

// The characters the kit bakes into every type role (docs/design/04b_editor_widget_kit.md 3.16.2): Basic Latin and
// Latin-1 (U+0020 to U+00FF, ImGui's default range), the ellipsis U+2026 that clipped text ends in, and the arrow
// U+2192. The font loader checks the glyph of each before ImGui's rasteriser sees a file, and the code ligatures map
// exactly these to glyphs. Private to conjure_editor_kit.

namespace conjure::editor::kit::text {

    /// <summary>
    /// An inclusive range of characters (conjure_text's, so the baked ranges are what the font check checks).
    /// </summary>
    using character_range = conjure::text::character_range;

    /// <summary>
    /// The baked characters, ascending.
    /// </summary>
    inline constexpr std::array<character_range, 3> BAKED_CHARACTERS = {{
        {0x0020, 0x00FF},
        {0x2026, 0x2026},
        {0x2192, 0x2192},
    }};

    /// <summary>
    /// How many characters BAKED_CHARACTERS holds.
    /// </summary>
    inline constexpr usize BAKED_CHARACTER_COUNT = 226;

    /// <summary>
    /// The ellipsis a clipped text ends in.
    /// </summary>
    inline constexpr char32_t ELLIPSIS_CHARACTER = 0x2026;

    /// <summary>
    /// The position of a character among BAKED_CHARACTERS, or BAKED_CHARACTER_COUNT when the kit does not bake it.
    /// </summary>
    [[nodiscard]] constexpr usize baked_character_slot(char32_t character) noexcept {
        usize slot = 0;
        for (const character_range &range : BAKED_CHARACTERS) {
            if (character >= range.first && character <= range.last) {
                return slot + static_cast<usize>(character - range.first);
            }
            slot += static_cast<usize>(range.last - range.first) + 1;
        }
        return BAKED_CHARACTER_COUNT;
    }

    static_assert(baked_character_slot(0x2192) + 1 == BAKED_CHARACTER_COUNT, "BAKED_CHARACTER_COUNT counts the ranges");
}
