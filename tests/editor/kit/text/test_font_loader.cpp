#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/truetype_builder.h"

#include "editor_test_support.h"

#include "kit/text/bundled_font_support.h"
#include "ui/font_test_support.h"

#include "editor/kit/text/font_loader.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/theme.h"
#include "conjure/text/byte_reader.h"
#include "conjure/text/opentype_font.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// font_loader.h (private): the font files a theme names, their weights, and the check that keeps ImGui's rasteriser
// from asserting (docs/design/04_editor.md 3.15, 04b_editor_widget_kit.md 3.16.2). The atlas they build is the
// typography's (test_typography.cpp).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit::text;

namespace {
    [[nodiscard]] u32 read_u32(const std::vector<std::byte> &data, usize offset) {
        u32 value = 0;
        for (usize index = 0; index < 4; ++index) {
            value = (value << 8) | static_cast<u32>(data[offset + index]);
        }
        return value;
    }

    void write_u16(std::vector<std::byte> &data, usize offset, u32 value) {
        data[offset] = static_cast<std::byte>((value >> 8) & 0xFFu);
        data[offset + 1] = static_cast<std::byte>(value & 0xFFu);
    }

    void write_u32(std::vector<std::byte> &data, usize offset, u32 value) {
        write_u16(data, offset, value >> 16);
        write_u16(data, offset + 2, value & 0xFFFFu);
    }

    void write_tag(std::vector<std::byte> &data, usize offset, std::string_view tag) {
        for (usize index = 0; index < tag.size(); ++index) {
            data[offset + index] = static_cast<std::byte>(tag[index]);
        }
    }

    /// <summary>
    /// The offset of a table's record in the test font's directory.
    /// </summary>
    [[nodiscard]] usize table_record(const std::vector<std::byte> &font, std::string_view tag) {
        const usize count = (static_cast<usize>(font[4]) << 8) | static_cast<usize>(font[5]);
        for (usize index = 0; index < count; ++index) {
            const usize record = 12 + index * 16;
            const std::string name(reinterpret_cast<const char *>(font.data() + record), 4);
            if (name == tag) {
                return record;
            }
        }
        FAIL("the test font has no table ", tag);
        return 0;
    }

    /// <summary>
    /// The offset of a table of the test font (its record in the directory).
    /// </summary>
    [[nodiscard]] usize table_offset(const std::vector<std::byte> &font, std::string_view tag) {
        return read_u32(font, table_record(font, tag) + 8);
    }

    // Offsets inside the test font's character map (font_test_support.h): the format 4 subtable alone, and the
    // format 12 subtable after the format 4 one.
    constexpr usize FORMAT4_ALONE = 12;
    constexpr usize FORMAT12 = 52;

    /// <summary>
    /// The test font with a format 12 character map of these groups.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> format12_font(std::vector<editor_test::test_font_group> groups) {
        editor_test::test_font_options options = {};
        options.format12Groups = std::move(groups);
        return editor_test::make_test_font(options);
    }

    /// <summary>
    /// Crafted fonts the check refuses: ImGui's rasteriser would read each one out of bounds or assert on it (or,
    /// for the search fields, draw no text with it), although every table it reads first looks sound.
    /// </summary>
    struct crafted_font {
        std::string_view name = {};
        std::vector<std::byte> bytes = {};
    };

    [[nodiscard]] std::vector<crafted_font> crafted_fonts() {
        std::vector<crafted_font> fonts = {};
        const std::vector<std::byte> font = editor_test::make_test_font();
        const usize cmap = table_offset(font, "cmap");

        // U+0020 to U+00FF through the first segment: from U+007F on the glyph ids pass the count of 96.
        std::vector<std::byte> latin = font;
        write_u16(latin, cmap + FORMAT4_ALONE + 14, 0xFF);
        fonts.push_back(crafted_font{"format 4 Latin-1 past the glyph count", std::move(latin)});

        // rangeShift 4 with two segments: the rasteriser's search lands on a third segment, past the table.
        std::vector<std::byte> shifted = font;
        write_u16(shifted, cmap + FORMAT4_ALONE + 12, 4);
        fonts.push_back(crafted_font{"format 4 rangeShift past the segments", std::move(shifted)});

        // searchRange 0xFFFE: the first halving step reads 32 KiB past the end codes.
        std::vector<std::byte> searched = font;
        write_u16(searched, cmap + FORMAT4_ALONE + 8, 0xFFFE);
        fonts.push_back(crafted_font{"format 4 searchRange past the segments", std::move(searched)});

        // After a good ASCII group, U+00A0 to 0xF0000000: a negative glyph id in the rasteriser's int.
        fonts.push_back(crafted_font{
          "format 12 group past the glyph count",
          format12_font({editor_test::TEST_FONT_ASCII_GROUP, editor_test::test_font_group{0xA0, 0xA0, 0xF0000000u}}),
        });

        // An OpenType font with CFF outlines whose 'CFF ' header is well formed (major 1, header size 4).
        std::vector<std::byte> cff = font;
        write_tag(cff, 0, "OTTO");
        const usize glyf = table_record(font, "glyf");
        write_tag(cff, glyf, "CFF ");
        write_u32(cff, read_u32(font, glyf + 8), 0x01000404u);
        fonts.push_back(crafted_font{"CFF outlines", std::move(cff)});

        // A 'glyf' record at offset 0 (length 0, every glyph location 0): the rasteriser sees no 'glyf' table.
        std::vector<std::byte> unplaced = font;
        write_u32(unplaced, glyf + 8, 0);
        write_u32(unplaced, glyf + 12, 0);
        const usize loca = table_offset(font, "loca");
        for (usize glyph = 0; glyph <= editor_test::TEST_FONT_GLYPHS; ++glyph) {
            write_u16(unplaced, loca + glyph * 2, 0);
        }
        fonts.push_back(crafted_font{"a 'glyf' record at offset 0", std::move(unplaced)});
        return fonts;
    }

    /// <summary>
    /// A family the build installs next to the executables (third_party/CMakeLists.txt): its name, the stem of its
    /// files, its licence file and the holder its licence names.
    /// </summary>
    struct bundled_family {
        std::string_view family = {};
        std::string_view stem = {};
        std::string_view licence = {};
        std::string_view holder = {};
    };

    constexpr std::array<bundled_family, 3> BUNDLED_FAMILIES = {{
        {"Inter", "Inter", "LICENSE-Inter.txt", "The Inter Project Authors"},
        {"Fira Code", "FiraCode", "LICENSE-FiraCode.txt", "The Fira Code Project Authors"},
        {"JetBrains Mono", "JetBrainsMono", "LICENSE-JetBrainsMono.txt", "The JetBrains Mono Project Authors"},
    }};

    constexpr std::array<std::string_view, 3> BUNDLED_WEIGHTS = {"Regular", "Medium", "SemiBold"};

    [[nodiscard]] std::filesystem::path bundled_file(
      const std::filesystem::path &folder,
      const bundled_family &family,
      std::string_view weight
    ) {
        return editor_test::bundled_font_file(folder, family.stem, weight);
    }

    [[nodiscard]] std::string file_name(const std::filesystem::path &path) {
        const std::u8string name = path.filename().generic_u8string();
        return std::string(name.begin(), name.end());
    }
}

TEST_SUITE("editor/kit/text/font_loader") {

    TEST_CASE("font_loader - a family's file is <Family>-Regular or <Family>, compared without spaces or case") {
        CHECK(font_file_matches("FiraCode-Regular.ttf", "Fira Code"));
        CHECK(font_file_matches("JetBrainsMono-Regular.ttf", "JetBrains Mono"));
        CHECK(font_file_matches("jetbrains_mono.TTF", "JetBrains Mono"));
        CHECK(font_file_matches("JetBrains-Mono-regular.otf", "JetBrains Mono"));
        CHECK(font_file_matches("Inter-Regular.ttf", "Inter"));
        CHECK(font_file_matches("Inter.otf", "inter"));
        // Another weight, another family, another format: not the family's regular file.
        CHECK_FALSE(font_file_matches("Inter-Bold.ttf", "Inter"));
        CHECK_FALSE(font_file_matches("FiraCode-SemiBold.ttf", "Fira Code"));
        CHECK_FALSE(font_file_matches("InterVariable.ttf", "Inter"));
        CHECK_FALSE(font_file_matches("Inter-Regular.woff2", "Inter"));
        CHECK_FALSE(font_file_matches("Inter-Regular.ttf.txt", "Inter"));
        CHECK_FALSE(font_file_matches("Inter.ttf", ""));
        CHECK_FALSE(font_file_matches("-Regular.ttf", " "));
    }

    TEST_CASE("find_font_file - folders in order, -Regular before the bare family, .ttf before .otf") {
        testing::temp_directory directory = {};
        const std::filesystem::path first = directory.path() / "first";
        const std::filesystem::path second = directory.path() / "second";
        const std::filesystem::path missing = directory.path() / "missing";
        const std::vector<std::byte> bytes = editor_test::make_test_font();
        editor_test::write_bytes(second / "Inter-Regular.ttf", bytes);
        const std::array<std::filesystem::path, 3> folders = {missing, first, second};
        // The missing folder is skipped; only the second folder has the family.
        REQUIRE(find_font_file(folders, "Inter").has_value());
        CHECK(find_font_file(folders, "Inter")->filename() == "Inter-Regular.ttf");
        CHECK(find_font_file(folders, "Inter")->parent_path() == second);
        // An earlier folder wins, whatever the later one holds; inside it the bare .ttf before the bare .otf.
        editor_test::write_bytes(first / "Inter.otf", bytes);
        editor_test::write_bytes(first / "Inter.ttf", bytes);
        CHECK(find_font_file(folders, "Inter") == first / "Inter.ttf");
        editor_test::write_bytes(first / "Inter-Regular.otf", bytes);
        CHECK(find_font_file(folders, "Inter") == first / "Inter-Regular.otf");
        editor_test::write_bytes(first / "Inter-Regular.ttf", bytes);
        CHECK(find_font_file(folders, "Inter") == first / "Inter-Regular.ttf");
        CHECK_FALSE(find_font_file(folders, "JetBrains Mono").has_value());
        CHECK_FALSE(find_font_file(folders, "").has_value());
        CHECK_FALSE(find_font_file({}, "Inter").has_value());
    }

    TEST_CASE("find_font_files - every file of the family by folder, then rank, then name") {
        testing::temp_directory directory = {};
        const std::filesystem::path first = directory.path() / "first";
        const std::filesystem::path second = directory.path() / "second";
        const std::vector<std::byte> bytes = editor_test::make_test_font();
        for (const std::string_view name : {"Inter.otf", "inter.ttf", "Inter-Regular.otf", "Inter-Bold.ttf"}) {
            editor_test::write_bytes(first / std::string(name), bytes);
        }
        editor_test::write_bytes(second / "Inter-Regular.ttf", bytes);
        const std::array<std::filesystem::path, 2> folders = {first, second};
        const std::vector<std::filesystem::path> found = find_font_files(folders, "Inter");
        REQUIRE(found.size() == 4);
        CHECK(found[0] == first / "Inter-Regular.otf");
        CHECK(found[1] == first / "inter.ttf");
        CHECK(found[2] == first / "Inter.otf");
        CHECK(found[3] == second / "Inter-Regular.ttf");
        CHECK(find_font_file(folders, "Inter") == found.front());
        CHECK(find_font_files(folders, "").empty());
    }

    TEST_CASE("check_font_data - accepts the test font") {
        CONJURE_CHECK_OK(check_font_data(editor_test::make_test_font()));
    }

    TEST_CASE("check_font_data - refuses what ImGui's rasteriser would assert on") {
        const std::vector<std::byte> font = editor_test::make_test_font();
        SUBCASE("nothing") {
            CONJURE_CHECK_ERROR(check_font_data({}), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("text") {
            const std::string_view text = "not a font at all, but long enough to have a directory";
            const std::span<const std::byte> bytes = std::as_bytes(std::span(text));
            CONJURE_CHECK_ERROR(check_font_data(bytes), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("a collection") {
            std::vector<std::byte> collection = font;
            collection.at(0) = std::byte{'t'};
            collection.at(1) = std::byte{'t'};
            collection.at(2) = std::byte{'c'};
            collection.at(3) = std::byte{'f'};
            CONJURE_CHECK_ERROR(check_font_data(collection), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("cut short") {
            for (const usize length : {usize{16}, usize{200}, font.size() / 2, font.size() - 4}) {
                CAPTURE(length);
                const std::span<const std::byte> cut = std::span(font).first(length);
                CONJURE_CHECK_ERROR(check_font_data(cut), core::error_code::INVALID_ARGUMENT);
            }
        }
        SUBCASE("a damaged head") {
            std::vector<std::byte> damaged = font;
            damaged[table_offset(font, "head") + 12] = std::byte{0};
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("glyph locations outside the glyph table") {
            std::vector<std::byte> damaged = font;
            write_u16(damaged, table_offset(font, "loca") + 2 * editor_test::TEST_FONT_GLYPHS, 0xFFFF);
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("a character map of a format Conjure does not read") {
            std::vector<std::byte> damaged = font;
            write_u16(damaged, table_offset(font, "cmap") + 12, 6);
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("a character map pointing outside itself") {
            std::vector<std::byte> damaged = font;
            // The first segment's idRangeOffset (header 14, two end codes, the pad, two starts, two deltas).
            write_u16(damaged, table_offset(font, "cmap") + 12 + 14 + 4 + 2 + 4 + 4, 0x7FF0);
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("no glyph for printable ASCII") {
            std::vector<std::byte> damaged = font;
            // The first segment's idDelta maps U+0020 to U+007E onto glyph 0 and beyond the glyph count.
            write_u16(damaged, table_offset(font, "cmap") + 12 + 14 + 4 + 2 + 4, 0x1000);
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("no Unicode character map") {
            std::vector<std::byte> damaged = font;
            write_u16(damaged, table_offset(font, "cmap") + 4, 1);   // platform Macintosh
            CONJURE_CHECK_ERROR(check_font_data(damaged), core::error_code::INVALID_ARGUMENT);
        }
    }

    TEST_CASE("check_font_data - refuses an em outside the 16 to 16384 units OpenType allows") {
        // A tiny em makes every font unit many pixels, so one glyph box could outgrow any atlas.
        const std::vector<std::byte> font = editor_test::make_test_font();
        const usize unitsPerEm = table_offset(font, "head") + 18;
        for (const u32 value : {0u, 1u, 15u, 16385u, 0xFFFFu}) {
            CAPTURE(value);
            std::vector<std::byte> odd = font;
            write_u16(odd, unitsPerEm, value);
            const core::result<void> checked = check_font_data(odd);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().generic_code() == core::error_code::INVALID_ARGUMENT);
            CHECK(checked.get_error().message().find("units per em") != std::string::npos);
        }
        for (const u32 value : {16u, 16384u}) {
            CAPTURE(value);
            std::vector<std::byte> edge = font;
            write_u16(edge, unitsPerEm, value);
            CONJURE_CHECK_OK(check_font_data(edge));
        }
    }

    TEST_CASE("check_font_data - refuses a glyph too short for the header the rasteriser reads of any glyph") {
        // The last glyph (95, '~') is a box; its locations are half offsets (short format). The rasteriser reads a
        // glyph's 10-byte header (contour count and box) for any glyph that is not empty, the code ligatures'
        // alternates included, so a shorter one would be read past its end, and past the file when it ends there.
        const std::vector<std::byte> font = editor_test::make_test_font();
        const usize lastLocation = table_offset(font, "loca") + 2 * editor_test::TEST_FONT_GLYPHS;
        const u32 lastStart =
          (static_cast<u32>(font[lastLocation - 2]) << 8) | static_cast<u32>(font[lastLocation - 1]);
        for (const u32 halfLength : {1u, 4u}) {
            CAPTURE(halfLength);
            std::vector<std::byte> cut = font;
            write_u16(cut, lastLocation, lastStart + halfLength);
            const core::result<void> checked = check_font_data(cut);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().message().find("glyph 95 is") != std::string::npos);
            CHECK(checked.get_error().message().find("too short for a glyph header") != std::string::npos);
        }
        // Exactly the header, and empty, are both fine.
        for (const u32 halfLength : {0u, 5u}) {
            CAPTURE(halfLength);
            std::vector<std::byte> edge = font;
            write_u16(edge, lastLocation, lastStart + halfLength);
            CONJURE_CHECK_OK(check_font_data(edge));
        }
    }

    TEST_CASE("check_font_data - reads a format 12 character map, the last Unicode record, as the rasteriser does") {
        CONJURE_CHECK_OK(check_font_data(format12_font({editor_test::TEST_FONT_ASCII_GROUP})));
        // Groups out of order are found by the same binary search: U+00A0 and U+00A1 map to glyphs of the font.
        CONJURE_CHECK_OK(check_font_data(format12_font({
          editor_test::TEST_FONT_ASCII_GROUP,
          editor_test::test_font_group{0xA0, 0xA1, 2},
        })));
        SUBCASE("a group past the glyph count") {
            // The first glyph id the font does not have: the glyph count itself.
            const std::vector<std::byte> past = format12_font({
              editor_test::TEST_FONT_ASCII_GROUP,
              editor_test::test_font_group{0xE9, 0xE9, editor_test::TEST_FONT_GLYPHS},
            });
            const core::result<void> checked = check_font_data(past);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().generic_code() == core::error_code::INVALID_ARGUMENT);
            CHECK(checked.get_error().message().find("U+00E9") != std::string::npos);
            // A glyph id of 2^31 or more turns negative in the rasteriser's int.
            const std::vector<std::byte> negative = format12_font({
              editor_test::TEST_FONT_ASCII_GROUP,
              editor_test::test_font_group{0xA0, 0xA0, 0xF0000000u},
            });
            CONJURE_CHECK_ERROR(check_font_data(negative), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("groups cut short") {
            std::vector<std::byte> cut = format12_font({editor_test::TEST_FONT_ASCII_GROUP});
            write_u32(cut, table_offset(cut, "cmap") + FORMAT12 + 12, 1000);
            CONJURE_CHECK_ERROR(check_font_data(cut), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("no group for printable ASCII") {
            const std::vector<std::byte> latin = format12_font({editor_test::test_font_group{0xA0, 0xFF, 1}});
            CONJURE_CHECK_ERROR(check_font_data(latin), core::error_code::INVALID_ARGUMENT);
        }
    }

    TEST_CASE("check_font_data - computes every queried glyph as the rasteriser does and refuses what it cannot read") {
        for (const crafted_font &crafted : crafted_fonts()) {
            CAPTURE(crafted.name);
            CONJURE_CHECK_ERROR(check_font_data(crafted.bytes), core::error_code::INVALID_ARGUMENT);
        }
        SUBCASE("CFF outlines are refused by name") {
            std::vector<std::byte> cff = editor_test::make_test_font();
            write_tag(cff, 0, "OTTO");
            write_tag(cff, table_record(cff, "glyf"), "CFF ");
            const core::result<void> checked = check_font_data(cff);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().generic_code() == core::error_code::INVALID_ARGUMENT);
            CHECK(checked.get_error().message().find("CFF") != std::string::npos);
            CHECK(checked.get_error().message().find(".ttf") != std::string::npos);
            CHECK(checked.get_error().message().find("editor") == std::string::npos);
        }
        SUBCASE("a record at offset 0 is a missing table") {
            std::vector<std::byte> unplaced = editor_test::make_test_font();
            write_u32(unplaced, table_record(unplaced, "maxp") + 8, 0);
            const core::result<void> checked = check_font_data(unplaced);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().generic_code() == core::error_code::INVALID_ARGUMENT);
            CHECK(checked.get_error().message().find("'maxp'") != std::string::npos);
        }
        SUBCASE("TrueType outlines in an OpenType file are read") {
            // The version tag does not decide: the rasteriser reads 'glyf' whenever it exists.
            std::vector<std::byte> tagged = editor_test::make_test_font();
            write_tag(tagged, 0, "OTTO");
            CONJURE_CHECK_OK(check_font_data(tagged));
        }
    }

    /*-------------------------------------------------------------------*/
    // The bundled fonts (third_party/CMakeLists.txt installs them into <bin>/fonts, next to this executable)

    TEST_CASE("font_loader - the build installs the bundled families and their licences next to the executable") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::array<std::filesystem::path, 1> folders = {folder};
        std::error_code error = {};
        for (const bundled_family &family : BUNDLED_FAMILIES) {
            CAPTURE(family.family);
            // Regular, Medium and SemiBold, each a file the rasteriser reads; the Regular one is the family's file.
            for (const std::string_view weight : BUNDLED_WEIGHTS) {
                const std::filesystem::path file = bundled_file(folder, family, weight);
                CAPTURE(file.generic_string());
                REQUIRE(std::filesystem::is_regular_file(file, error));
                CONJURE_CHECK_OK(check_font_data(editor_test::read_file_bytes(file)));
                const bool regular = weight == "Regular";
                CHECK(font_file_matches(file_name(file), family.family) == regular);
                const font_weight value = weight == "Medium"
                  ? font_weight::MEDIUM
                  : (weight == "SemiBold" ? font_weight::SEMI_BOLD : font_weight::REGULAR);
                CHECK(weight_file_matches(file_name(file), family.family, value));
                const std::vector<std::filesystem::path> weights = find_weight_files(folder, family.family, value);
                REQUIRE_FALSE(weights.empty());
                CHECK(weights.front() == file);
            }
            CHECK(find_font_file(folders, family.family) == bundled_file(folder, family, "Regular"));
            // The family's licence beside its files: the SIL Open Font License under the family's copyright line.
            const std::string licence = editor_test::read_text_file(folder / std::string(family.licence));
            CHECK(licence.find("SIL OPEN FONT LICENSE Version 1.1") != std::string::npos);
            CHECK(licence.find(family.holder) != std::string::npos);
        }
        // The static files only: no variable font and no collection.
        CHECK_FALSE(std::filesystem::exists(folder / "InterVariable.ttf", error));
        CHECK_FALSE(std::filesystem::exists(folder / "Inter.ttc", error));
        CHECK_FALSE(std::filesystem::exists(folder / "FiraCode-VF.ttf", error));
    }

    TEST_CASE("font_loader - conjure_text's reader maps the bundled Fira Code's characters through format 4 or 12") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::filesystem::path file = editor_test::bundled_font_file(folder, "FiraCode", "Regular");
        core::result<conjure::text::opentype_font> parsed =
          conjure::text::opentype_font::parse(editor_test::read_file_bytes(file));
        CONJURE_REQUIRE_OK(parsed);
        const conjure::text::opentype_font &font = parsed.value();
        CHECK(font.glyph_count() > 1000);
        CHECK(font.metrics().unitsPerEm == 1950);
        const u16 zero = font.glyph_for(U'0');
        CHECK(zero != 0);
        CHECK(font.advance(zero) == 1200);
        CHECK(font.advance(font.glyph_for(U'-')) == 1200);
        CHECK(font.glyph_for(U'→') != 0);
        CHECK_FALSE(font.table(conjure::text::opentype_tag("GSUB")).empty());
    }

    TEST_CASE("font_loader - Fira Code's licence is the project's own LICENSE file of the 6.2 tag") {
        // third_party/CMakeLists.txt fetches it, pinned by its SHA-256, since the release archive carries none.
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::string licence = editor_test::read_text_file(folder / "LICENSE-FiraCode.txt");
        CHECK(licence.starts_with("Copyright (c) 2014, The Fira Code Project Authors"));
        CHECK(licence.find("(https://github.com/tonsky/FiraCode)") != std::string::npos);
        CHECK(licence.find("SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007") != std::string::npos);
        CHECK(licence.find("THE FONT SOFTWARE IS PROVIDED \"AS IS\"") != std::string::npos);
    }

    /*-------------------------------------------------------------------*/
    // Weights

    TEST_CASE("font_loader - a weight's file is <Family>-<Weight> beside the family's file") {
        CHECK(weight_name(font_weight::REGULAR) == "Regular");
        CHECK(weight_name(font_weight::MEDIUM) == "Medium");
        CHECK(weight_name(font_weight::SEMI_BOLD) == "SemiBold");
        CHECK(weight_file_matches("Inter-Medium.ttf", "Inter", font_weight::MEDIUM));
        CHECK(weight_file_matches("inter-semibold.OTF", "Inter", font_weight::SEMI_BOLD));
        CHECK(weight_file_matches("JetBrains_Mono-SemiBold.ttf", "JetBrains Mono", font_weight::SEMI_BOLD));
        CHECK(weight_file_matches("Inter-Regular.ttf", "Inter", font_weight::REGULAR));
        CHECK(weight_file_matches("Inter.ttf", "Inter", font_weight::REGULAR));
        CHECK_FALSE(weight_file_matches("Inter-Medium.ttf", "Inter", font_weight::SEMI_BOLD));
        CHECK_FALSE(weight_file_matches("Inter-Medium.ttf", "Inter", font_weight::REGULAR));
        CHECK_FALSE(weight_file_matches("Inter-MediumItalic.ttf", "Inter", font_weight::MEDIUM));
        CHECK_FALSE(weight_file_matches("FiraCode-Medium.ttf", "Inter", font_weight::MEDIUM));
        CHECK_FALSE(weight_file_matches("Inter-Medium.woff2", "Inter", font_weight::MEDIUM));
        CHECK_FALSE(weight_file_matches("-Medium.ttf", "", font_weight::MEDIUM));
    }

    TEST_CASE("find_weight_files - one folder, .ttf before .otf, then by name") {
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        const std::vector<std::byte> bytes = editor_test::make_test_font();
        // "In_ter" is Inter under the file name rule (underscores are dropped) and sorts before it.
        for (const std::string_view name : {"Inter-Medium.otf", "In_ter-Medium.ttf", "Inter-Medium.ttf", "Inter.ttf"}) {
            editor_test::write_bytes(fonts / std::string(name), bytes);
        }
        const std::vector<std::filesystem::path> found = find_weight_files(fonts, "Inter", font_weight::MEDIUM);
        REQUIRE(found.size() == 3);
        CHECK(found[0] == fonts / "In_ter-Medium.ttf");
        CHECK(found[1] == fonts / "Inter-Medium.ttf");
        CHECK(found[2] == fonts / "Inter-Medium.otf");
        CHECK(find_weight_files(fonts, "Inter", font_weight::SEMI_BOLD).empty());
        CHECK(find_weight_files(fonts, "Inter", font_weight::REGULAR).front() == fonts / "Inter.ttf");
        CHECK(find_weight_files(directory.path() / "missing", "Inter", font_weight::MEDIUM).empty());
        CHECK(find_weight_files(fonts, "", font_weight::MEDIUM).empty());
    }

    TEST_CASE("usable_weight_file - a refused file warns once and gives way to the next one") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        std::vector<std::byte> damaged = editor_test::make_test_font();
        damaged.resize(damaged.size() / 2);
        editor_test::write_bytes(fonts / "Inter-Medium.ttf", damaged);
        CHECK_FALSE(usable_weight_file(fonts, "Inter", font_weight::MEDIUM).has_value());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Inter-Medium.ttf"));

        log.clear();
        editor_test::write_test_font(fonts / "Inter-Medium.otf");
        const std::optional<font_file> found = usable_weight_file(fonts, "Inter", font_weight::MEDIUM);
        REQUIRE(found.has_value());
        CHECK(found->path == fonts / "Inter-Medium.otf");
        CHECK(found->family == "Inter");
        CHECK(found->data == editor_test::make_test_font());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK_FALSE(usable_weight_file(fonts, "Inter", font_weight::SEMI_BOLD).has_value());
    }

    TEST_CASE("read_font_file - reads and checks one file, one warning for each refusal") {
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        editor_test::write_test_font(fonts / "Inter-Regular.ttf");
        const std::optional<font_file> read = read_font_file(fonts / "Inter-Regular.ttf", "Inter");
        REQUIRE(read.has_value());
        CHECK(read->family == "Inter");
        CHECK(log.count(core::log_level::WARN) == 0);

        CHECK_FALSE(read_font_file(fonts / "Missing-Regular.ttf", "Missing").has_value());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Missing-Regular.ttf"));

        editor_test::write_bytes(fonts / "Text-Regular.ttf", std::vector<std::byte>(64, std::byte{'a'}));
        CHECK_FALSE(read_font_file(fonts / "Text-Regular.ttf", "Text").has_value());
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "not a TrueType"));

        const std::array<std::filesystem::path, 1> folders = {fonts};
        CHECK(usable_font_file(folders, "Inter").has_value());
        CHECK_FALSE(usable_font_file(folders, "Fira Code").has_value());
        CHECK(font_path_text(fonts / "Inter-Regular.ttf").ends_with("fonts/Inter-Regular.ttf"));
    }

    TEST_CASE("usable_font_file - a theme's .otf with CFF outlines is refused with a warning") {
        // conjure_text reads such a file for a game's text, through FreeType; ImGui's rasteriser must never see it. The
        // font maps every character the kit bakes, so its outlines are the only thing wrong with it.
        testing::ligature_font_options options = {};
        options.extraCharacters = {
            {u'\u2026', testing::glyph_id(testing::ligature_glyph::LETTER_A)},
            {u'\u2192', testing::glyph_id(testing::ligature_glyph::LETTER_A)}
        };
        testing::log_capture log = {};
        testing::temp_directory directory = {};
        const std::filesystem::path fonts = directory.path() / "fonts";
        const std::array<std::filesystem::path, 1> folders = {fonts};
        editor_test::write_bytes(fonts / "Inter-Regular.otf", testing::make_ligature_font(options));
        CHECK(usable_font_file(folders, "Inter").has_value());
        CHECK(log.count(core::log_level::WARN) == 0);

        options.cffOutlines = true;
        editor_test::write_bytes(fonts / "Inter-Regular.otf", testing::make_ligature_font(options));
        CHECK_FALSE(usable_font_file(folders, "Inter").has_value());
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Inter-Regular.otf"));
        CHECK(log.contains(core::log_level::WARN, "CFF outlines"));
    }

    TEST_CASE("check_font_data - the ellipsis and the arrow the kit bakes must map to glyphs of the font") {
        for (const char32_t character : {char32_t{0x2026}, char32_t{0x2192}}) {
            CAPTURE(static_cast<u32>(character));
            const std::vector<std::byte> past = format12_font({
              editor_test::TEST_FONT_ASCII_GROUP,
              editor_test::test_font_group{character, character, editor_test::TEST_FONT_GLYPHS},
            });
            const core::result<void> checked = check_font_data(past);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().message().find(std::format("U+{:04X}", static_cast<u32>(character))) !=
              std::string::npos);
            const std::vector<std::byte> mapped = format12_font({
              editor_test::TEST_FONT_ASCII_GROUP,
              editor_test::test_font_group{character, character, 5},
            });
            CONJURE_CHECK_OK(check_font_data(mapped));
        }
    }
}
