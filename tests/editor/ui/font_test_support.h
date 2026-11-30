#pragma once

#include "conjure/core/types.h"

#include <cstddef>
#include <filesystem>
#include <vector>

// A tiny TrueType font for the font loader's tests (docs/design/04_editor.md 3.15): the rules need fonts a test
// controls (the bundled fonts the build installs next to the executable are real ones), so the tests make one. It has
// the tables ImGui's rasteriser reads (cmap, glyf, head, hhea, hmtx, loca, maxp): glyph 0 (.notdef) and the space
// are empty, every other printable ASCII character is a box 600 units high, mapped by a format 4 character map, or by
// a format 12 one after it. The box's width and the advance are parameters, so a test can tell two fonts apart by the
// glyphs they drew. Enough for ImGui to build an atlas from it; nothing for a person to read.

namespace editor_test {

    /// <summary>
    /// The glyph count of the test font: .notdef and the 95 printable ASCII characters.
    /// </summary>
    inline constexpr conjure::u16 TEST_FONT_GLYPHS = 96;

    /// <summary>
    /// The default box width and advance of the test font's glyphs, in font units (1000 to the em).
    /// </summary>
    inline constexpr conjure::u16 TEST_FONT_BOX_WIDTH = 400;
    inline constexpr conjure::u16 TEST_FONT_ADVANCE = 600;

    /// <summary>
    /// One group of a format 12 character map: the characters 'first' to 'last' map to 'startGlyph' onwards.
    /// </summary>
    struct test_font_group {
        conjure::u32 first = 0;
        conjure::u32 last = 0;
        conjure::u32 startGlyph = 0;
    };

    /// <summary>
    /// The group that maps printable ASCII as the format 4 map does: U+0020 to U+007E to glyphs 1 to 95.
    /// </summary>
    inline constexpr test_font_group TEST_FONT_ASCII_GROUP = {0x20, 0x7E, 1};

    /// <summary>
    /// How make_test_font builds the font.
    /// </summary>
    struct test_font_options {
        conjure::u16 boxWidth = TEST_FONT_BOX_WIDTH;
        conjure::u16 advance = TEST_FONT_ADVANCE;
        // Empty: the character map holds one Windows Unicode BMP subtable of format 4, at offset 12 of the table.
        // Otherwise that subtable comes first (at offset 20) and a Windows Unicode full-repertoire subtable of format
        // 12 with these groups follows it (at offset 52): the last Unicode record, the one the rasteriser selects.
        std::vector<test_font_group> format12Groups = {};
    };

    /// <summary>
    /// The bytes of the test font, its boxes 'boxWidth' units wide (from x = 100) and 'advance' apart.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> make_test_font(
      conjure::u16 boxWidth = TEST_FONT_BOX_WIDTH,
      conjure::u16 advance = TEST_FONT_ADVANCE
    );

    /// <summary>
    /// The bytes of the test font built with these options.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> make_test_font(const test_font_options &options);

    /// <summary>
    /// Writes the test font to 'file' (its folder is created; the path must lie inside a test's temp_directory).
    /// </summary>
    void write_test_font(
      const std::filesystem::path &file,
      conjure::u16 boxWidth = TEST_FONT_BOX_WIDTH,
      conjure::u16 advance = TEST_FONT_ADVANCE
    );

    /// <summary>
    /// Writes the test font built with these options to 'file', as write_test_font does.
    /// </summary>
    void write_test_font(const std::filesystem::path &file, const test_font_options &options);

    /// <summary>
    /// Writes 'bytes' to 'file' as they are (a damaged font, a text file named .ttf), creating its folder.
    /// </summary>
    void write_bytes(const std::filesystem::path &file, const std::vector<std::byte> &bytes);
}
