#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/truetype_builder.h"

#include "conjure/text/font_check.h"

#include "conjure/core/error.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"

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

    void write_u32(std::vector<std::byte> &data, std::size_t offset, std::size_t value) {
        REQUIRE(offset + 4 <= data.size());
        for (std::size_t index = 0; index < 4; ++index) {
            data[offset + index] = static_cast<std::byte>((value >> (24u - 8u * index)) & 0xFFu);
        }
    }

    // The flags of a component's record (OpenType glyf).
    constexpr u32 ARGUMENTS_ARE_WORDS = 0x0001;
    constexpr u32 ARGUMENTS_ARE_XY_VALUES = 0x0002;
    constexpr u32 HAS_SCALE = 0x0008;
    constexpr u32 HAS_MORE = 0x0020;
    constexpr u32 HAS_TWO_SCALES = 0x0040;
    constexpr u32 HAS_MATRIX = 0x0080;

    struct component {
        std::size_t glyph = 0;
        u32 flags = ARGUMENTS_ARE_XY_VALUES;
    };

    /// <summary>
    /// The bytes of a composite glyph of these components, HAS_MORE on all but the last. Arguments and scales are bytes
    /// of 0xFF, so that a reader that takes too few or too many of them finds no component after them.
    /// </summary>
    std::vector<std::byte> composite(const std::vector<component> &components) {
        std::vector<std::byte> bytes(10, std::byte{0});
        bytes[0] = std::byte{0xFF};                     // numberOfContours: -1
        bytes[1] = std::byte{0xFF};
        for (std::size_t index = 0; index < components.size(); ++index) {
            const component &part = components[index];
            const u32 flags = part.flags | (index + 1 < components.size() ? HAS_MORE : 0u);
            std::size_t rest = (flags & ARGUMENTS_ARE_WORDS) != 0 ? 4u : 2u;
            rest += (flags & HAS_SCALE) != 0 ? 2u : 0u;
            rest += (flags & HAS_TWO_SCALES) != 0 ? 4u : 0u;
            rest += (flags & HAS_MATRIX) != 0 ? 8u : 0u;
            bytes.push_back(static_cast<std::byte>(flags >> 8u));
            bytes.push_back(static_cast<std::byte>(flags & 0xFFu));
            bytes.push_back(static_cast<std::byte>(part.glyph >> 8u));
            bytes.push_back(static_cast<std::byte>(part.glyph & 0xFFu));
            bytes.insert(bytes.end(), rest, std::byte{0xFF});
        }
        return bytes;
    }

    // The first glyph that font_of_glyphs() adds.
    constexpr std::size_t ADDED = testing::glyph_id(testing::ligature_glyph::COUNT);

    /// <summary>
    /// The test font with these glyphs after its own: a copy of 'glyf' with them at its end follows the other tables.
    /// </summary>
    std::vector<std::byte> font_of_glyphs(const std::vector<std::vector<std::byte>> &added) {
        testing::ligature_font_options options = {};
        options.extraGlyphs = static_cast<u16>(added.size());
        std::vector<std::byte> font = testing::make_ligature_font(options);
        const std::size_t loca = table_offset(font, "loca");
        const std::size_t glyf = table_offset(font, "glyf");
        const auto location = [&font, loca](std::size_t glyph) {
            std::size_t value = 0;
            for (std::size_t index = 0; index < 4; ++index) {
                value = (value << 8u) | static_cast<std::size_t>(font[loca + glyph * 4 + index]);
            }
            return value;
        };
        // The builder's extra glyphs are empty, so its outlines end where the first of them does.
        REQUIRE(location(ADDED) == location(ADDED + added.size()));
        const std::size_t outlines = location(ADDED);
        std::vector<std::byte> table(
          font.begin() + static_cast<std::ptrdiff_t>(glyf),
          font.begin() + static_cast<std::ptrdiff_t>(glyf + outlines)
        );
        for (std::size_t index = 0; index < added.size(); ++index) {
            table.insert(table.end(), added[index].begin(), added[index].end());
            write_u32(font, loca + (ADDED + index + 1) * 4, table.size());
        }
        const std::size_t moved = font.size();
        REQUIRE(moved >= FONT_HEADER_SIZE);
        font.insert(font.end(), table.begin(), table.end());
        const std::size_t tableCount = (static_cast<std::size_t>(font[4]) << 8) | static_cast<std::size_t>(font[5]);
        for (std::size_t index = 0; index < tableCount; ++index) {
            const std::size_t record = FONT_HEADER_SIZE + index * TABLE_RECORD_SIZE;
            if (std::string_view(reinterpret_cast<const char *>(font.data() + record), 4) == "glyf") {
                write_u32(font, record + 8, moved);
                write_u32(font, record + 12, table.size());
            }
        }
        return font;
    }

    /// <summary>
    /// 'levels' composite glyphs of 'copies' components each: every one names the next, the last one an empty glyph.
    /// </summary>
    std::vector<std::vector<std::byte>> nested_composites(std::size_t levels, std::size_t copies) {
        std::vector<std::vector<std::byte>> glyphs = {};
        for (std::size_t level = 0; level < levels; ++level) {
            glyphs.push_back(composite(std::vector<component>(copies, component{.glyph = ADDED + level + 1})));
        }
        glyphs.emplace_back();
        return glyphs;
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

    TEST_CASE("check_font_data - refuses a font whose composite glyphs multiply") {
        // Thirty glyphs of two components, each naming the next: 2^30 loads of an empty glyph from a few kilobytes.
        const std::vector<std::byte> bomb = font_of_glyphs(nested_composites(30, 2));
        CHECK(bomb.size() < 8192);
        CHECK(refusal(bomb, ASCII).find("nested more than 16 deep") != std::string::npos);

        // Within the depth it is the number of components that counts: 2^17 - 2 of them on sixteen levels, 2^16 - 2 on
        // fifteen, to which one more glyph adds what is missing to the limit, and then one past it.
        CHECK(
          refusal(font_of_glyphs(nested_composites(16, 2)), ASCII)
          == "its composite glyph " + std::to_string(ADDED) + " expands to more than 65536 components"
        );
        std::vector<std::vector<std::byte>> most = nested_composites(15, 2);
        CHECK(check_font_data(font_of_glyphs(most), ASCII).has_value());
        const std::size_t empty = ADDED + 15;
        most.push_back(composite({component{ADDED}, component{empty}}));
        CHECK(check_font_data(font_of_glyphs(most), ASCII).has_value());
        most.back() = composite({component{ADDED}, component{empty}, component{empty}});
        CHECK(
          refusal(font_of_glyphs(most), ASCII)
          == "its composite glyph " + std::to_string(ADDED + 16) + " expands to more than 65536 components"
        );
    }

    TEST_CASE("check_font_data - composite glyphs nest sixteen deep, whichever of them comes first") {
        CHECK(check_font_data(font_of_glyphs(nested_composites(16, 1)), ASCII).has_value());
        CHECK(
          refusal(font_of_glyphs(nested_composites(17, 1)), ASCII).find("nested more than 16 deep") != std::string::npos
        );
        // A chain through a whole font: following it to its end would need more stack than a thread has.
        CHECK(
          refusal(font_of_glyphs(nested_composites(60000, 1)), ASCII).find("nested more than 16 deep")
          != std::string::npos
        );
        // The deepest first, so that each glyph finds the ones below it checked already.
        std::vector<std::vector<std::byte>> rising(1);
        for (std::size_t level = 0; level < 16; ++level) {
            rising.push_back(composite({component{ADDED + level}}));
        }
        CHECK(check_font_data(font_of_glyphs(rising), ASCII).has_value());
        rising.push_back(composite({component{ADDED + 16}}));
        CHECK(refusal(font_of_glyphs(rising), ASCII).find("nested more than 16 deep") != std::string::npos);
    }

    TEST_CASE("check_font_data - finds a composite glyph that contains itself after components of every form") {
        const std::string itself = "its composite glyph " + std::to_string(ADDED) + " contains itself";
        for (const u32 arguments : {0u, ARGUMENTS_ARE_WORDS, ARGUMENTS_ARE_XY_VALUES}) {
            for (const u32 scale : {0u, HAS_SCALE, HAS_TWO_SCALES, HAS_MATRIX}) {
                CAPTURE(arguments);
                CAPTURE(scale);
                const component first = {.glyph = 2, .flags = arguments | scale};
                CHECK(refusal(font_of_glyphs({composite({first, component{ADDED}})}), ASCII) == itself);
                CHECK(check_font_data(font_of_glyphs({composite({first, component{3}})}), ASCII).has_value());
            }
        }
        // Through another glyph too.
        CHECK(
          refusal(
            font_of_glyphs({composite({component{ADDED + 1}}), composite({component{2}, component{ADDED}})}),
            ASCII
          )
          == itself
        );
    }

    TEST_CASE("check_font_data - a component list ends inside its glyph, and may name a glyph the font lacks") {
        std::vector<std::byte> cut = composite({component{2}, component{3}});
        cut.pop_back();
        CHECK(
          refusal(font_of_glyphs({cut}), ASCII)
          == "the components of its composite glyph " + std::to_string(ADDED) + " are cut short"
        );
        cut.resize(10);
        CHECK(refusal(font_of_glyphs({cut}), ASCII).find("are cut short") != std::string::npos);
        CHECK(check_font_data(font_of_glyphs({composite({component{0xFFFF}})}), ASCII).has_value());
    }

    TEST_CASE("check_font_data - accepts the engine font, most of whose glyphs are composites") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        for (const std::string_view face : {"Regular", "Bold", "Italic", "BoldItalic"}) {
            CAPTURE(face);
            const core::result<std::vector<std::byte>> font =
              content.read_file("fonts/inter/Inter-" + std::string(face) + ".ttf");
            REQUIRE(font.has_value());
            CHECK(check_font_data(font.value(), ASCII).has_value());
        }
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
