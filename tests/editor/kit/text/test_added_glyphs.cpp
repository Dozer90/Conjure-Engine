#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "kit/text/bundled_font_support.h"
#include "ui/font_test_support.h"

#include "editor/kit/text/added_glyphs.h"
#include "editor/kit/text/latin_characters.h"
#include "editor/kit/text/ligature_atlas.h"
#include "editor/kit/typography.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/text/opentype_font.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// added_glyphs.h and latin_characters.h (private): the characters a role's font gets when a text first uses them
// (docs/design/04b_editor_widget_kit.md 3.16.2). Every everyday Latin letter, sign and shape draws in every role, in
// the pixels ImGui's own build would have made; the code roles keep their cells; the texture grows between frames and
// never past the GPU's limit; a rebuild starts over.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;
using conjure::editor::kit::text::added_glyphs;
using conjure::editor::ui::imgui_frame_scope;

namespace {
    /// <summary>
    /// Characters every role must draw, and what needs them.
    /// </summary>
    struct everyday_range {
        char32_t first = 0;
        char32_t last = 0;
        std::string_view use = {};
    };

    // Where the list comes from. The letters of the languages of Europe, Turkish, the Baltic languages and Vietnamese
    // were compared with the 8-bit character sets made for them (Windows 1250, 1252, 1254, 1257 and 1258, ISO 8859
    // parts 1 to 4, 9, 10 and 13 to 16, the DOS and Mac sets): none is missing. The rows marked "from memory" were not
    // compared with any source: the languages of Africa, Pinyin, Welsh, Sami, Navajo, Livonian and Romani.
    constexpr everyday_range EVERYDAY[] = {
        {0x0020, 0x007E, "English"},
        {0x00A0, 0x00AC, "Latin-1: signs"},
        {0x00AE, 0x00FF, "Latin-1: Western Europe"},
        {0x0100, 0x017F, "Central and Northern Europe, the Baltic, Turkish, Maltese, Esperanto"},
        {0x0181, 0x0181, "languages of Africa, capitals (from memory)"},
        {0x0186, 0x018A, "languages of Africa, capitals (from memory)"},
        {0x018E, 0x0194, "languages of Africa, capitals; the florin sign (from memory)"},
        {0x0196, 0x0199, "languages of Africa (from memory)"},
        {0x019D, 0x019D, "languages of Africa (from memory)"},
        {0x01A0, 0x01A1, "Vietnamese"},
        {0x01A4, 0x01A5, "languages of Africa (from memory)"},
        {0x01A9, 0x01A9, "languages of Africa (from memory)"},
        {0x01AC, 0x01AE, "languages of Africa (from memory)"},
        {0x01AF, 0x01B0, "Vietnamese"},
        {0x01B1, 0x01B4, "languages of Africa (from memory)"},
        {0x01B7, 0x01B7, "Skolt Sami (from memory)"},
        {0x01C0, 0x01C3, "Khoekhoe, the clicks (from memory)"},
        {0x01C5, 0x01CC, "Croatian digraphs but for U+01C4, which no bundled font has"},
        {0x01CD, 0x01DC, "Pinyin (from memory)"},
        {0x01DD, 0x01DD, "languages of Africa (from memory)"},
        {0x01E4, 0x01EB, "Skolt Sami, Navajo (from memory)"},
        {0x01EE, 0x01EF, "Skolt Sami (from memory)"},
        {0x01F4, 0x01F5, "Macedonian in Latin script (from memory)"},
        {0x01F8, 0x01F9, "Pinyin (from memory)"},
        {0x01FA, 0x01FF, "Danish"},
        {0x0218, 0x021B, "Romanian"},
        {0x021E, 0x021F, "Romani (from memory)"},
        {0x022A, 0x0233, "Livonian (from memory)"},
        {0x0244, 0x0245, "languages of Africa (from memory)"},
        {0x0253, 0x0254, "languages of Africa (from memory)"},
        {0x0256, 0x0257, "languages of Africa (from memory)"},
        {0x0259, 0x0259, "Azerbaijani; languages of Africa"},
        {0x025B, 0x025B, "languages of Africa (from memory)"},
        {0x0260, 0x0260, "languages of Africa (from memory)"},
        {0x0263, 0x0263, "languages of Africa (from memory)"},
        {0x0268, 0x0269, "languages of Africa (from memory)"},
        {0x0272, 0x0272, "languages of Africa (from memory)"},
        {0x0275, 0x0275, "languages of Africa (from memory)"},
        {0x0283, 0x0283, "languages of Africa (from memory)"},
        {0x0288, 0x028C, "languages of Africa (from memory)"},
        {0x0292, 0x0292, "Skolt Sami (from memory)"},
        {0x0294, 0x0294, "the glottal stop (from memory)"},
        {0x02BB, 0x02BC, "the Hawaiian okina, the apostrophe letter"},
        {0x02C6, 0x02C7, "accents that stand alone"},
        {0x02C9, 0x02C9, "accents that stand alone"},
        {0x02D8, 0x02DD, "accents that stand alone"},
        {0x0300, 0x0304, "accents apart from their letter"},
        {0x0306, 0x030C, "accents apart from their letter"},
        {0x0323, 0x0323, "accents apart from their letter"},
        {0x0327, 0x0328, "accents apart from their letter"},
        {0x0394, 0x0394, "a difference"},
        {0x03A3, 0x03A3, "a sum"},
        {0x03A9, 0x03A9, "ohm"},
        {0x03BC, 0x03BC, "micro"},
        {0x03C0, 0x03C0, "pi"},
        {0x1E02, 0x1E03, "Irish, old spelling (from memory)"},
        {0x1E0A, 0x1E0D, "Irish, Tamazight (from memory)"},
        {0x1E10, 0x1E13, "Livonian, Venda (from memory)"},
        {0x1E1E, 0x1E21, "Irish, old spelling (from memory)"},
        {0x1E24, 0x1E25, "Tamazight (from memory)"},
        {0x1E28, 0x1E29, "transliterated Arabic (from memory)"},
        {0x1E32, 0x1E33, "languages of Africa (from memory)"},
        {0x1E36, 0x1E37, "languages of Africa (from memory)"},
        {0x1E3C, 0x1E47, "Venda, Igbo, Irish (from memory)"},
        {0x1E4A, 0x1E4B, "Venda (from memory)"},
        {0x1E56, 0x1E57, "Irish, old spelling (from memory)"},
        {0x1E5A, 0x1E5B, "Tamazight (from memory)"},
        {0x1E60, 0x1E63, "Irish, Yoruba (from memory)"},
        {0x1E6A, 0x1E6D, "Irish, Tamazight (from memory)"},
        {0x1E70, 0x1E71, "Venda (from memory)"},
        {0x1E80, 0x1E85, "Welsh (from memory)"},
        {0x1E8C, 0x1E8D, "Kurdish (from memory)"},
        {0x1E92, 0x1E93, "Tamazight (from memory)"},
        {0x1E9E, 0x1E9E, "German, the capital sharp s"},
        {0x1EA0, 0x1EF9, "Vietnamese"},
        {0x2000, 0x200A, "spaces of every width"},
        {0x2010, 0x2027, "hyphens, dashes, quotation marks, bullets"},
        {0x202F, 0x202F, "French, the narrow space before ; : ! ?"},
        {0x2030, 0x2055, "per mille, primes, brackets, marks"},
        {0x2057, 0x2057, "quadruple prime"},
        {0x205F, 0x205F, "the mathematical space"},
        {0x2070, 0x2071, "superscripts"},
        {0x2074, 0x208E, "superscripts, subscripts"},
        {0x2090, 0x209C, "subscripts"},
        {0x20A0, 0x20AF, "currencies"},
        {0x20B1, 0x20B5, "currencies"},
        {0x20B8, 0x20BA, "currencies"},
        {0x20BC, 0x20C0, "currencies"},
        {0x2103, 0x2103, "degree Celsius"},
        {0x2109, 0x2109, "degree Fahrenheit"},
        {0x2113, 0x2113, "litre"},
        {0x2116, 0x2117, "the numero sign, a recording's rights"},
        {0x2120, 0x2122, "service mark, telephone, trade mark"},
        {0x2126, 0x2126, "ohm"},
        {0x212A, 0x212B, "kelvin, angstrom"},
        {0x212E, 0x212E, "estimated"},
        {0x2150, 0x215F, "fractions"},
        {0x2189, 0x2189, "fractions"},
        {0x2190, 0x2199, "arrows"},
        {0x2202, 0x2202, "mathematics"},
        {0x2206, 0x2206, "mathematics"},
        {0x220F, 0x220F, "mathematics"},
        {0x2211, 0x2212, "mathematics"},
        {0x2215, 0x2215, "mathematics"},
        {0x2219, 0x221A, "mathematics"},
        {0x221E, 0x221E, "mathematics"},
        {0x222B, 0x222B, "mathematics"},
        {0x2248, 0x2248, "mathematics"},
        {0x2260, 0x2260, "mathematics"},
        {0x2264, 0x2265, "mathematics"},
        {0x2300, 0x2300, "diameter"},
        {0x2302, 0x2306, "keys"},
        {0x2310, 0x2310, "signs of the DOS sets"},
        {0x2318, 0x2318, "keys"},
        {0x2320, 0x2321, "mathematics"},
        {0x2324, 0x2328, "keys"},
        {0x232B, 0x232B, "keys"},
        {0x2380, 0x2380, "keys"},
        {0x2387, 0x2388, "keys"},
        {0x238B, 0x238B, "keys"},
        {0x239B, 0x23AD, "tall brackets"},
        {0x23CE, 0x23CF, "keys"},
        {0x2400, 0x2426, "control characters in logs"},
        {0x2460, 0x2468, "steps, one to nine"},
        {0x24B6, 0x24CF, "circled letters"},
        {0x24EA, 0x24EA, "circled zero"},
        {0x25A0, 0x25A1, "shapes"},
        {0x25AA, 0x25AA, "shapes"},
        {0x25B2, 0x25B2, "shapes"},
        {0x25B6, 0x25B6, "shapes"},
        {0x25BC, 0x25BC, "shapes"},
        {0x25C0, 0x25C0, "shapes"},
        {0x25C6, 0x25C6, "shapes"},
        {0x25CA, 0x25CB, "shapes"},
        {0x25CF, 0x25CF, "shapes"},
        {0x2605, 0x2606, "stars"},
        {0x2713, 0x2713, "check mark"},
        {0x2717, 0x2717, "cross mark"},
    };

    [[nodiscard]] theme latin_theme() {
        const theme *builtIn = find_builtin_theme("Midnight");
        REQUIRE(builtIn != nullptr);
        return *builtIn;
    }

    [[nodiscard]] std::string utf8_of(char32_t character) {
        char bytes[5] = {};
        return std::string(ImTextCharToUtf8(bytes, static_cast<unsigned int>(character)));
    }

    /// <summary>
    /// Every everyday character once, as one text.
    /// </summary>
    [[nodiscard]] std::string everyday_text() {
        std::string text = {};
        for (const everyday_range &range : EVERYDAY) {
            for (char32_t character = range.first; character <= range.last; ++character) {
                text += utf8_of(character);
            }
        }
        return text;
    }

    [[nodiscard]] const ImFontGlyph *glyph_in(ImFont &font, char32_t character) {
        return font.FindGlyphNoFallback(static_cast<ImWchar>(character));
    }

    /// <summary>
    /// A glyph's alpha texels, row by row, after its width.
    /// </summary>
    [[nodiscard]] std::vector<int> texels_of(const ImFontAtlas &atlas, const ImFontGlyph &glyph) {
        const int left = static_cast<int>(std::lround(glyph.U0 * static_cast<f32>(atlas.TexWidth)));
        const int right = static_cast<int>(std::lround(glyph.U1 * static_cast<f32>(atlas.TexWidth)));
        const int top = static_cast<int>(std::lround(glyph.V0 * static_cast<f32>(atlas.TexHeight)));
        const int bottom = static_cast<int>(std::lround(glyph.V1 * static_cast<f32>(atlas.TexHeight)));
        std::vector<int> texels = {right - left};
        for (int y = top; y < bottom; ++y) {
            for (int x = left; x < right; ++x) {
                texels.push_back(atlas.TexPixelsAlpha8[y * atlas.TexWidth + x]);
            }
        }
        return texels;
    }

    /// <summary>
    /// Cuts a font's GPOS table short in its header, as a damaged file would.
    /// </summary>
    void damage_kerning(std::vector<std::byte> &font) {
        const auto number = [&font](usize offset, usize bytes) {
            usize value = 0;
            for (usize index = 0; index < bytes; ++index) {
                value = value << 8 | std::to_integer<usize>(font.at(offset + index));
            }
            return value;
        };
        const usize tables = number(4, 2);
        for (usize table = 0; table < tables; ++table) {
            const usize record = 12 + table * 16;
            constexpr usize GPOS = 0x47504F53;
            if (number(record, 4) == GPOS) {
                for (usize index = 0; index < 4; ++index) {
                    font.at(record + 12 + index) = index == 3 ? std::byte{8} : std::byte{0};
                }
                return;
            }
        }
        FAIL("the font has no GPOS table");
    }

    /// <summary>
    /// Bundled Inter at 32 px in an atlas of its own, 256 texels wide, with added_glyphs over it.
    /// </summary>
    struct small_atlas {
        std::vector<std::byte> bytes = editor_test::read_file_bytes(
          editor_test::bundled_font_file(editor_test::bundled_font_folder(), "Inter", "Regular")
        );
        ImFontAtlas atlas = {};
        ImFont *font = nullptr;
        added_glyphs added = {};

        explicit small_atlas(u32 maxTextureSize) {
            constexpr ImWchar RANGES[] = {0x0020, 0x00FF, 0};
            ImFontConfig config = {};
            config.FontDataOwnedByAtlas = false;
            font = atlas.AddFontFromMemoryTTF(bytes.data(), static_cast<int>(bytes.size()), 32.0f, &config, RANGES);
            REQUIRE(font != nullptr);
            atlas.TexDesiredWidth = 256;
            const kit::text::atlas_packing packing = kit::text::predict_packing(atlas, {});
            REQUIRE(packing.known);
            REQUIRE(atlas.Build());
            added.begin(atlas, packing.height, maxTextureSize);
            const std::array<usize, 1> faces = {added.add_face("Inter-Regular.ttf", bytes)};
            added.add_font(*font, faces, kit::text::glyph_cells::PROPORTIONAL);
        }
    };
}

TEST_SUITE("editor/kit/text/added_glyphs") {
    TEST_CASE("added_on_demand - takes whole blocks, never an invisible character or another script") {
        for (const everyday_range &range : EVERYDAY) {
            for (char32_t character = range.first; character <= range.last; ++character) {
                const u32 number = static_cast<u32>(character);
                CAPTURE(number);
                CHECK((character < 0x80 || kit::text::added_on_demand(character)));
            }
        }
        constexpr std::array<char32_t, 10> LEFT_OUT = {
          0x00AD, 0x200B, 0x200E, 0x202E, 0x2028, 0x2060, 0x2066, 0x0416, 0x4E2D, 0xE000,
        };
        for (const char32_t character : LEFT_OUT) {
            CHECK_FALSE(kit::text::added_on_demand(character));
        }
        for (usize index = 1; index < kit::text::ADDED_BLOCKS.size(); ++index) {
            CHECK(kit::text::ADDED_BLOCKS[index - 1].last < kit::text::ADDED_BLOCKS[index].first);
        }
    }

    TEST_CASE("typography - every everyday Latin character draws in every type role, in the code roles one cell wide") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        CHECK(type.added().size() == 0);
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            const type_role role = static_cast<type_role>(index);
            CAPTURE(to_string(role));
            ImFont &font = *type.font(role);
            const bool mono = spec_of(role).face == type_face::MONO;
            const f32 cell = type.cell_width(role);
            for (const everyday_range &range : EVERYDAY) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    type.prepare(role, utf8_of(character));
                    const ImFontGlyph *glyph = glyph_in(font, character);
                    const u32 number = static_cast<u32>(character);
                    CAPTURE(number);
                    CAPTURE(range.use);
                    REQUIRE(glyph != nullptr);
                    const bool space = character == 0x0020 || character == 0x00A0 || character == 0x202F ||
                      character == 0x205F || (character >= 0x2000 && character <= 0x200A);
                    CHECK((glyph->Visible != 0) == !space);
                    if (character >= 0x0300 && character <= 0x036F) {
                        CHECK(glyph->AdvanceX == 0.0f);
                    } else if (mono) {
                        CHECK(glyph->AdvanceX == doctest::Approx(cell));
                    } else {
                        CHECK(glyph->AdvanceX > 0.0f);
                    }
                }
                (void) type.make_room();
            }
            if (mono) {
                // Inter's one-character "D and z" is wider than a cell: it is narrowed, not left to reach the next one.
                const ImFontGlyph *digraph = glyph_in(font, 0x01C5);
                REQUIRE(digraph != nullptr);
                CHECK(digraph->X0 > -1.0f);
                CHECK(digraph->X1 < cell + 1.0f);
            }
        }
        CHECK_FALSE(type.added().full());
    }

    TEST_CASE("typography - a character no bundled font has, an invisible one and another script keep the ? glyph") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        ImFont &font = *type.font(type_role::BODY);
        const u64 revision = type.texture_revision();
        // U+01C4, U+0331, U+2308 and U+2469 have no glyph in Inter or Fira Code, U+2714 neither; then a zero-width
        // space, a direction mark, Cyrillic, Chinese and a private-use character.
        constexpr std::array<char32_t, 10> MISSING = {
          0x01C4, 0x0331, 0x2308, 0x2469, 0x2714, 0x200B, 0x202E, 0x0416, 0x4E2D, 0xE123,
        };
        for (const char32_t character : MISSING) {
            const u32 number = static_cast<u32>(character);
            CAPTURE(number);
            type.prepare(type_role::BODY, utf8_of(character));
            CHECK(glyph_in(font, character) == nullptr);
        }
        CHECK(type.texture_revision() == revision);
        CHECK(type.added().size() == 0);
    }

    TEST_CASE("added_glyphs - an added glyph is the glyph ImGui's build would have baked, texel for texel") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        constexpr ImWchar WIDER[] = {0x0020, 0x024F, 0x1E00, 0x1EFF, 0x2010, 0x2026, 0x20A0, 0x20BF, 0};
        for (const auto &[scale, density] : {std::pair(1.0f, 1.0f), std::pair(1.5f, 1.0f), std::pair(1.0f, 2.0f)}) {
            CAPTURE(scale);
            CAPTURE(density);
            imgui_frame_scope scope{};
            typography type = {};
            CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), scale, folders, density));
            const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            for (const type_role role : {type_role::BODY, type_role::HEADING, type_role::MONO}) {
                CAPTURE(to_string(role));
                ImFont &font = *type.font(role);
                // The role's own configuration with the characters in its ranges.
                ImFontConfig config = *font.Sources;
                config.DstFont = nullptr;
                config.FontDataOwnedByAtlas = false;
                config.GlyphRanges = WIDER;
                ImFontAtlas baked = {};
                ImFont *reference = baked.AddFont(&config);
                // AddFont cuts the size to whole pixels; the kit gives its roles the exact one back.
                baked.Sources.back().SizePixels = config.SizePixels;
                REQUIRE(baked.Build());
                usize compared = 0;
                for (const ImFontGlyph &expected : reference->Glyphs) {
                    const char32_t character = expected.Codepoint;
                    if (character < 0x0100) {
                        continue;
                    }
                    const u32 number = static_cast<u32>(character);
                    CAPTURE(number);
                    type.prepare(role, utf8_of(character));
                    const ImFontGlyph *glyph = glyph_in(font, character);
                    REQUIRE(glyph != nullptr);
                    CHECK(glyph->AdvanceX == expected.AdvanceX);
                    CHECK(glyph->X0 == expected.X0);
                    CHECK(glyph->Y0 == expected.Y0);
                    CHECK(glyph->X1 == expected.X1);
                    CHECK(glyph->Y1 == expected.Y1);
                    CHECK(glyph->Visible == expected.Visible);
                    CHECK(texels_of(atlas, *glyph) == texels_of(baked, expected));
                    ++compared;
                    (void) type.make_room();
                }
                // Every character of WIDER past Latin-1 that the file has: Inter 640, Fira Code 167.
                CHECK(compared == (role == type_role::MONO ? usize{167} : usize{640}));
            }
        }
    }

    TEST_CASE("added_glyphs - without a face that has them, spaces keep their width and U+2011 is a hyphen") {
        testing::temp_directory directory = {};
        // Printable ASCII alone, every advance 0.6 of the em, for the UI and the code roles.
        editor_test::write_test_font(directory.path() / "Inter-Regular.ttf");
        const std::array<std::filesystem::path, 1> folders = {directory.path()};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        ImFont &body = *type.font(type_role::BODY);
        const f32 em = spec_of(type_role::BODY).size;
        CHECK(type.measure(type_role::BODY, "\u202F").x == doctest::Approx(em * 0.2f));
        CHECK(type.measure(type_role::BODY, "\u2009").x == doctest::Approx(em * 0.2f));
        CHECK(type.measure(type_role::BODY, "\u2003").x == doctest::Approx(em));
        CHECK(type.measure(type_role::BODY, "\u2007").x == doctest::Approx(type.measure(type_role::BODY, "0").x));
        for (const char32_t character : {U'\u202F', U'\u2009', U'\u2007'}) {
            const ImFontGlyph *glyph = glyph_in(body, character);
            REQUIRE(glyph != nullptr);
            CHECK(glyph->Visible == 0);
        }
        type.prepare(type_role::BODY, "\u2011");
        const ImFontGlyph *hyphen = glyph_in(body, 0x2011);
        const ImFontGlyph *plain = glyph_in(body, U'-');
        REQUIRE(hyphen != nullptr);
        REQUIRE(plain != nullptr);
        CHECK(hyphen->Visible == 1);
        CHECK(hyphen->AdvanceX == doctest::Approx(plain->AdvanceX));
        CHECK(texels_of(*ImGui::GetIO().Fonts, *hyphen) == texels_of(*ImGui::GetIO().Fonts, *plain));
        // In a code role every one of them is a cell.
        const f32 cell = type.cell_width(type_role::MONO);
        for (const std::string_view text : {"\u202F", "\u2009", "\u2007", "\u2003", "\u2011"}) {
            CHECK(type.measure(type_role::MONO, text).x == doctest::Approx(cell));
        }
    }

    TEST_CASE("typography - a chosen font with damaged kerning still gets every added letter from its own file") {
        // The editor never kerns, so the font check takes such a file and its baked letters draw.
        testing::temp_directory directory = {};
        const std::filesystem::path bundled = editor_test::bundled_font_folder();
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            const std::filesystem::path source = editor_test::bundled_font_file(bundled, "Inter", weight);
            std::vector<std::byte> bytes = editor_test::read_file_bytes(source);
            damage_kerning(bytes);
            CHECK_FALSE(conjure::text::opentype_font::parse(bytes).has_value());
            std::ofstream file(directory.path() / source.filename(), std::ios::binary);
            file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            REQUIRE(file.good());
        }
        const std::array<std::filesystem::path, 1> folders = {directory.path()};
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        type.prepare(type_role::BODY, "\u0141\u017A\u1EC7");
        for (const char32_t character : {U'\u0141', U'\u017A', U'\u1EC7'}) {
            CHECK(glyph_in(*type.font(type_role::BODY), character) != nullptr);
        }
        CHECK_FALSE(log.contains(core::log_level::WARN, "gives no letters"));
    }

    TEST_CASE("added_glyphs - a face that cannot be read is named once in the log, and the others still serve") {
        small_atlas bench(4096);
        testing::log_capture log = {};
        const std::vector<std::byte> rubbish(64, std::byte{0x20});
        const std::filesystem::path code =
          editor_test::bundled_font_file(editor_test::bundled_font_folder(), "FiraCode", "Regular");
        const std::vector<std::byte> bytes = editor_test::read_file_bytes(code);
        ImFont &font = *bench.font;
        // Started over: the bench registered the font with Inter alone.
        bench.added.begin(bench.atlas, bench.atlas.TexHeight, 4096);
        const std::array<usize, 3> faces = {
          bench.added.add_face("Inter-Regular.ttf", bench.bytes),
          bench.added.add_face("Rubbish.ttf", rubbish),
          bench.added.add_face("FiraCode-Regular.ttf", bytes),
        };
        bench.added.add_font(font, faces, kit::text::glyph_cells::PROPORTIONAL);
        (void) bench.added.make_room();
        // Inter lacks both, Fira Code has them.
        CHECK(bench.added.ready(font, 0x2300));
        CHECK(bench.added.ready(font, 0x2310));
        CHECK(log.count(core::log_level::WARN) == 1);
        CHECK(log.contains(core::log_level::WARN, "Rubbish.ttf"));
    }

    TEST_CASE("typography - a new scale drops the added glyphs, and they come back as in a fresh start") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        const std::string sample = "\u0141\u00F3d\u017A, H\u00E0 N\u1ED9i, \u20BF \u2264 \u2713";
        const auto fill = [&](const typography &type) {
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                (void) type.measure(static_cast<type_role>(index), sample);
            }
        };
        const auto texture = [] {
            const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            const usize texels = static_cast<usize>(atlas.TexWidth) * static_cast<usize>(atlas.TexHeight);
            return std::vector<unsigned char>(atlas.TexPixelsAlpha8, atlas.TexPixelsAlpha8 + texels);
        };
        std::vector<unsigned char> fresh = {};
        f32 freshWidth = 0.0f;
        {
            imgui_frame_scope scope{};
            typography type = {};
            CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.5f, folders));
            fill(type);
            fresh = texture();
            freshWidth = type.measure(type_role::BODY, sample).x;
        }
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        fill(type);
        const usize added = type.added().size();
        CHECK(added > 0);
        const u64 revision = type.texture_revision();
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.5f, folders));
        CHECK(type.added().size() == 0);
        CHECK(glyph_in(*type.font(type_role::BODY), 0x0141) == nullptr);
        CHECK(type.texture_revision() >= revision);
        fill(type);
        CHECK(type.added().size() == added);
        CHECK(type.measure(type_role::BODY, sample).x == freshWidth);
        CHECK(texture() == fresh);
    }

    TEST_CASE("added_glyphs - the texture doubles when room runs short, and every glyph keeps its texels") {
        small_atlas bench(4096);
        const int height = bench.atlas.TexHeight;
        const std::vector<int> before = texels_of(bench.atlas, *glyph_in(*bench.font, U'g'));
        const ImVec2 white = bench.atlas.TexUvWhitePixel;
        CHECK(bench.added.ready(*bench.font, 0x0141));
        const std::vector<int> addedBefore = texels_of(bench.atlas, *glyph_in(*bench.font, 0x0141));
        const u64 revision = bench.added.revision();
        // A frame has been drawn: the colour texels the renderer uploads exist before the texture grows.
        unsigned char *colours = nullptr;
        int width = 0;
        int rows = 0;
        bench.atlas.GetTexDataAsRGBA32(&colours, &width, &rows);
        REQUIRE(rows == height);
        // 224 glyphs leave no room for MIN_FREE_GLYPHS more.
        CHECK(bench.added.make_room());
        CHECK(bench.atlas.TexHeight >= height * 2);
        CHECK(bench.added.free_glyphs() >= kit::text::MIN_FREE_GLYPHS);
        CHECK(bench.added.revision() > revision);
        CHECK_FALSE(bench.added.make_room());
        const f32 growth = static_cast<f32>(bench.atlas.TexHeight) / static_cast<f32>(height);
        CHECK(bench.atlas.TexUvWhitePixel.x == white.x);
        CHECK(bench.atlas.TexUvWhitePixel.y * growth == white.y);
        CHECK(texels_of(bench.atlas, *glyph_in(*bench.font, U'g')) == before);
        CHECK(texels_of(bench.atlas, *glyph_in(*bench.font, 0x0141)) == addedBefore);
        // The new rows take glyphs, and the colour texels are the ones ImGui converts: white everywhere, or the edges
        // of the glyphs beside an empty texel would darken.
        CHECK(bench.added.ready(*bench.font, 0x1EA4));
        bench.atlas.GetTexDataAsRGBA32(&colours, &width, &rows);
        CHECK(rows == bench.atlas.TexHeight);
        usize different = 0;
        for (usize texel = 0; texel < static_cast<usize>(width) * static_cast<usize>(rows); ++texel) {
            const unsigned char *colour = colours + texel * 4;
            const bool isWhite = colour[0] == 255 && colour[1] == 255 && colour[2] == 255;
            if (!isWhite || colour[3] != bench.atlas.TexPixelsAlpha8[texel]) {
                ++different;
            }
        }
        CHECK(different == 0);
    }

    TEST_CASE("added_glyphs - a texture at the GPU's limit fills up, then a new character keeps the ? glyph") {
        small_atlas bench(0);
        const int height = bench.atlas.TexHeight;
        const char32_t fallback = bench.font->FallbackGlyph->Codepoint;
        CHECK_FALSE(bench.added.make_room());
        CHECK_FALSE(bench.added.full());
        usize refused = 0;
        for (char32_t character = 0x0100; character <= 0x1EFF; ++character) {
            const bool latin = character <= 0x024F || character >= 0x1E00;
            if (latin && !bench.added.ready(*bench.font, character)) {
                ++refused;
            }
        }
        CHECK(refused > 0);
        CHECK(bench.added.size() > 0);
        CHECK_FALSE(bench.added.make_room());
        CHECK(bench.added.full());
        CHECK(bench.atlas.TexHeight == height);
        // The glyph table moved in memory many times: the fallback still points into it.
        const ImFontGlyph *first = bench.font->Glyphs.Data;
        CHECK(bench.font->FallbackGlyph >= first);
        CHECK(bench.font->FallbackGlyph < first + bench.font->Glyphs.Size);
        CHECK(static_cast<char32_t>(bench.font->FallbackGlyph->Codepoint) == fallback);
        CHECK(bench.font->FindGlyph(static_cast<ImWchar>(0x4E2D)) == bench.font->FallbackGlyph);
    }

    TEST_CASE("typography - a full texture at the GPU's limit warns once and never grows past it") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        constexpr u32 LIMIT = 2048;
        testing::log_capture log = {};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 3.0f, folders, 1.0f, LIMIT));
        REQUIRE_FALSE(type.report().fellBack);
        const usize warnings = log.count(core::log_level::WARN);
        const std::string everyday = everyday_text();
        for (usize round = 0; round < 2; ++round) {
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                type.prepare(static_cast<type_role>(index), everyday);
                (void) type.make_room();
            }
        }
        CHECK(type.added().full());
        CHECK(ImGui::GetIO().Fonts->TexHeight <= static_cast<int>(LIMIT));
        CHECK(log.count(core::log_level::WARN) == warnings + 1);
        CHECK(log.contains(core::log_level::WARN, "the font texture is full"));
    }

    TEST_CASE("typography - inside a frame the texture keeps its size, and a glyph is added all the same") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        const int height = atlas.TexHeight;
        scope.begin_frame();
        const std::string everyday = everyday_text();
        for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
            type.prepare(static_cast<type_role>(index), everyday);
        }
        CHECK(type.added().size() > 0);
        CHECK_FALSE(type.make_room());
        type.add_stock_characters();
        CHECK(glyph_in(*atlas.Fonts[0], 0x0141) == nullptr);
        CHECK(atlas.TexHeight == height);
        scope.end_frame();
    }

    TEST_CASE("typography - add_stock_characters gives the stock widgets' fonts every added character, once") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        imgui_frame_scope scope{};
        typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(latin_theme(), 1.0f, folders));
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        type.add_stock_characters();
        for (int index = 0; index < 2; ++index) {
            CAPTURE(index);
            for (const everyday_range &range : EVERYDAY) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    const u32 number = static_cast<u32>(character);
                    CAPTURE(number);
                    CHECK(glyph_in(*atlas.Fonts[index], character) != nullptr);
                }
            }
        }
        // The roles take theirs on demand still.
        CHECK(glyph_in(*type.font(type_role::BODY), 0x0141) == nullptr);
        const usize added = type.added().size();
        const u64 revision = type.texture_revision();
        type.add_stock_characters();
        CHECK(type.added().size() == added);
        CHECK(type.texture_revision() == revision);
    }

    TEST_CASE("added_glyphs - a glyph added on another thread asserts and adds nothing") {
        small_atlas bench(4096);
        const testing::expect_assert guard = {};
        bool added = true;
        core::jobs::dedicated_thread worker("glyph-off-main", [&](std::stop_token) {
            added = bench.added.ready(*bench.font, 0x0141);
        });
        worker.join();
        CHECK(guard.count() == testing::expected_asserts(1));
        CHECK_FALSE(added);
        CHECK(glyph_in(*bench.font, 0x0141) == nullptr);
        // A glyph that is there is only read.
        CHECK(bench.added.ready(*bench.font, U'a'));
    }

    TEST_CASE("added_glyphs - before begin() and for a font it does not know it does nothing") {
        small_atlas bench(4096);
        added_glyphs idle = {};
        idle.prepare(*bench.font, "\u0141");
        CHECK_FALSE(idle.ready(*bench.font, 0x0141));
        CHECK(idle.ready(*bench.font, U'a'));
        CHECK_FALSE(idle.make_room());
        CHECK(idle.free_glyphs() == 0);
        CHECK(idle.revision() == 0);
        bench.added.reset();
        CHECK_FALSE(bench.added.ready(*bench.font, 0x0141));
    }
}
