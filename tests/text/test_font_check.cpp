#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/truetype_builder.h"

#include "conjure/text/font_check.h"

#include "conjure/core/error.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// font_check.h (docs/design/19_ui_system.md 3.1; moved from the editor kit's font loader, 04b 3.16.2): the check a
// font passes before a rasteriser reads it, for the characters the caller names, on hand-built fonts
// (truetype_builder.h). The kit's cases for the characters it bakes, on its own test fonts, stay in the editor's
// tests (test_font_loader.cpp), since the kit's check_font_data binds those characters.

using namespace conjure;
using namespace conjure::text;

namespace {
    // The printable ASCII the test font maps, and a range it maps nothing in.
    constexpr std::array<character_range, 1> ASCII = {{{0x20, 0x7E}}};
    constexpr std::array<character_range, 1> UNMAPPED = {{{0x62, 0x66}}};     // 'b' to 'f'

    // The font's header and each record of its table directory, which the helpers below read in place. Each one
    // first requires that the bytes are there: a font too short fails the case instead of reading past the end, and
    // gcc -O2 (-Wnull-dereference) then sees no path that reads an empty font.
    constexpr std::size_t FONT_HEADER_SIZE = 12;
    constexpr std::size_t TABLE_RECORD_SIZE = 16;

    /// <summary>
    /// The error message of a refused check, failing the case when the check passes.
    /// </summary>
    std::string refusal(std::span<const std::byte> data, std::span<const character_range> characters) {
        const core::result<void> checked = check_font_data(data, characters);
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.get_error().is(core::error_code::INVALID_ARGUMENT));
        return std::string(checked.get_error().message());
    }

    void write_tag(std::vector<std::byte> &data, std::size_t offset, std::string_view tag) {
        for (std::size_t index = 0; index < tag.size(); ++index) {
            data[offset + index] = static_cast<std::byte>(tag[index]);
        }
    }

    /// <summary>
    /// Renames a table in the font's directory (the tags compared as bytes).
    /// </summary>
    void rename_table(std::vector<std::byte> &font, std::string_view from, std::string_view to) {
        REQUIRE(font.size() >= FONT_HEADER_SIZE);
        const std::size_t count = (static_cast<std::size_t>(font[4]) << 8) | static_cast<std::size_t>(font[5]);
        for (std::size_t index = 0; index < count; ++index) {
            const std::size_t record = FONT_HEADER_SIZE + index * TABLE_RECORD_SIZE;
            REQUIRE(record + TABLE_RECORD_SIZE <= font.size());
            if (std::string_view(reinterpret_cast<const char *>(font.data() + record), 4) == from) {
                write_tag(font, record, to);
                return;
            }
        }
        FAIL("the test font has no table ", from);
    }

    /// <summary>
    /// The offset of a table in the font (the tags compared as bytes).
    /// </summary>
    std::size_t table_offset(const std::vector<std::byte> &font, std::string_view tag) {
        REQUIRE(font.size() >= FONT_HEADER_SIZE);
        const std::size_t count = (static_cast<std::size_t>(font[4]) << 8) | static_cast<std::size_t>(font[5]);
        for (std::size_t index = 0; index < count; ++index) {
            const std::size_t record = FONT_HEADER_SIZE + index * TABLE_RECORD_SIZE;
            REQUIRE(record + TABLE_RECORD_SIZE <= font.size());
            if (std::string_view(reinterpret_cast<const char *>(font.data() + record), 4) == tag) {
                std::size_t offset = 0;
                for (std::size_t byte = 8; byte < 12; ++byte) {
                    offset = (offset << 8) | static_cast<std::size_t>(font[record + byte]);
                }
                return offset;
            }
        }
        FAIL("the test font has no table ", tag);
        return 0;
    }
}

TEST_SUITE("text/font_check") {
    TEST_CASE("check_font_data - accepts the hand-built fonts for the characters they map") {
        CHECK(check_font_data(testing::make_ligature_font(), ASCII).has_value());
        testing::ligature_font_options options = {};
        options.outlineGlyphs = true;
        options.kernPairs = testing::standard_kern_pairs(options);
        CHECK(check_font_data(testing::make_ligature_font(options), ASCII).has_value());
        // A range the font maps nothing in passes beside one it does: unmapped characters give glyph 0.
        const std::array<character_range, 2> both = {{{0x20, 0x7E}, {0x2190, 0x21FF}}};
        CHECK(check_font_data(testing::make_ligature_font(), both).has_value());
    }

    TEST_CASE("check_font_data - the characters named decide the glyphs it computes") {
        const std::vector<std::byte> font = testing::make_ligature_font();
        CHECK(refusal(font, UNMAPPED) == "it has no glyph for any printable ASCII character");
        CHECK(refusal(font, {}) == "it has no glyph for any printable ASCII character");
        const std::array<character_range, 1> letterA = {{{U'a', U'a'}}};
        CHECK(check_font_data(font, letterA).has_value());

        // '~' mapped to a glyph the font does not have: refused only when '~' is among the characters checked.
        testing::ligature_font_options options = {};
        options.tildeGlyph = 200;
        const std::vector<std::byte> tilde = testing::make_ligature_font(options);
        const std::string message = refusal(tilde, ASCII);
        CHECK(message.find("U+007E glyph 200") != std::string::npos);
        const std::array<character_range, 1> belowTilde = {{{0x20, 0x7D}}};
        CHECK(check_font_data(tilde, belowTilde).has_value());
    }

    TEST_CASE("check_font_data - a font that passes is checked without allocating") {
        // The module's memory budget (tools/portability/memory_budgets.json): the check reads the caller's bytes in
        // place and allocates only the message of a refusal.
        const std::vector<std::byte> font = testing::make_ligature_font();
        testing::allocation_scope allocations = {};
        const core::result<void> checked = check_font_data(font, ASCII);
        const u64 allocated = allocations.allocation_count();
        CHECK(checked.has_value());
        CHECK(allocated == 0);
    }

    TEST_CASE("check_font_data - refuses what is not a single font with TrueType outlines") {
        const std::vector<std::byte> font = testing::make_ligature_font();
        CHECK(refusal({}, ASCII) == "it is too short to be a font");

        std::vector<std::byte> collection = font;
        write_tag(collection, 0, "ttcf");
        CHECK(refusal(collection, ASCII).starts_with("font collections (.ttc) are not supported"));

        std::vector<std::byte> unknown = font;
        write_tag(unknown, 0, "wOFF");
        CHECK(refusal(unknown, ASCII) == "it is not a TrueType or OpenType font");

        std::vector<std::byte> cff = font;
        rename_table(cff, "glyf", "CFF ");
        CHECK(
          refusal(cff, ASCII)
          == "it has CFF outlines (OpenType .otf), which Conjure does not read; use the family's .ttf file"
        );

        // A character map of a format outside 4 and 12 names the formats it reads.
        std::vector<std::byte> format6 = font;
        const std::size_t subtable = table_offset(format6, "cmap") + 12;
        format6[subtable] = std::byte{0};
        format6[subtable + 1] = std::byte{6};
        CHECK(refusal(format6, ASCII) == "its Unicode character map has format 6; Conjure reads formats 4 and 12");

        std::vector<std::byte> noMap = font;
        rename_table(noMap, "cmap", "xmap");
        CHECK(refusal(noMap, ASCII) == "it has no 'cmap' table");

        std::vector<std::byte> cut(font.begin(), font.begin() + static_cast<std::ptrdiff_t>(font.size() / 2));
        CHECK_FALSE(check_font_data(cut, ASCII).has_value());
    }
}
