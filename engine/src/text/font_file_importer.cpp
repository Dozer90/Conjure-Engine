#include "font_importers.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/font_check.h"
#include "conjure/text/font_document.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <array>
#include <cstring>
#include <string>
#include <utility>

// The font file's importer (font_importers.h; docs/design/19_ui_system.md 12.1.14) and the 'name' table reader the
// font document's importer shares. A font file is never packed: the documents that name it read it as a side file. Its
// import runs the font check (font_check.h), so a file no rasteriser may read is refused as soon as it is added, and
// keeps a few facts as canonical JSON: the family name, the glyph count, the em and vertical metrics, whether it kerns,
// and per glyph set how many of its characters have a glyph.

namespace conjure::text::detail {

    namespace {

        constexpr std::array<std::string_view, 1> FONT_FILE_IMPORTER_EXTENSIONS = {".ttf"};

        constexpr u16 FONT_FILE_NAME_TYPOGRAPHIC_FAMILY = 16;
        constexpr u16 FONT_FILE_NAME_FAMILY = 1;
        constexpr u16 FONT_FILE_NAME_PLATFORM_UNICODE = 0;
        constexpr u16 FONT_FILE_NAME_PLATFORM_MACINTOSH = 1;
        constexpr u16 FONT_FILE_NAME_PLATFORM_WINDOWS = 3;
        constexpr u16 FONT_FILE_NAME_WINDOWS_US_ENGLISH = 0x0409;
        constexpr usize FONT_FILE_NAME_RECORD_SIZE = 12;

        // How good a name record is for the family name; 0 for one the reader cannot decode.
        [[nodiscard]] u32 font_file_name_rank(u16 platform, u16 encoding, u16 language) noexcept {
            if (platform == FONT_FILE_NAME_PLATFORM_WINDOWS && (encoding == 1 || encoding == 10)) {
                return language == FONT_FILE_NAME_WINDOWS_US_ENGLISH ? 4 : 3;
            }
            if (platform == FONT_FILE_NAME_PLATFORM_UNICODE) {
                return 2;
            }
            if (platform == FONT_FILE_NAME_PLATFORM_MACINTOSH && encoding == 0 && language == 0) {
                return 1;
            }
            return 0;
        }

        [[nodiscard]] std::string font_file_name_decode(std::span<const std::byte> bytes, u16 platform) {
            std::string decoded = {};
            if (platform == FONT_FILE_NAME_PLATFORM_MACINTOSH) {
                // Macintosh Roman: ASCII is itself; the rest has no use in a family name worth a table.
                for (const std::byte value : bytes) {
                    const u8 character = static_cast<u8>(value);
                    decoded.push_back(character < 0x80u ? static_cast<char>(character) : '?');
                }
            } else {
                std::u16string utf16 = {};
                for (usize offset = 0; offset + 1 < bytes.size(); offset += 2) {
                    utf16.push_back(static_cast<char16_t>(read_u16(bytes, offset)));
                }
                decoded = core::str::from_utf16(utf16);
            }
            for (char &character : decoded) {
                if (static_cast<u8>(character) < 0x20u || character == '\x7F') {
                    character = ' ';
                }
            }
            return decoded;
        }

        [[nodiscard]] std::string font_file_name_find(std::span<const std::byte> table, u16 nameId) {
            const u16 count = read_u16(table, 2);
            const u16 storage = read_u16(table, 4);
            u32 bestRank = 0;
            std::string best = {};
            for (u32 index = 0; index < count; ++index) {
                const u64 record = 6 + FONT_FILE_NAME_RECORD_SIZE * static_cast<u64>(index);
                if (!in_range(table, record, FONT_FILE_NAME_RECORD_SIZE)) {
                    break;
                }
                const u16 platform = read_u16(table, record);
                const u16 encoding = read_u16(table, record + 2);
                const u16 language = read_u16(table, record + 4);
                const u16 id = read_u16(table, record + 6);
                const u16 length = read_u16(table, record + 8);
                const u64 offset = static_cast<u64>(storage) + read_u16(table, record + 10);
                const u32 rank = font_file_name_rank(platform, encoding, language);
                if (id != nameId || rank <= bestRank || length == 0 || !in_range(table, offset, length)) {
                    continue;
                }
                const std::span<const std::byte> bytes = table.subspan(static_cast<usize>(offset), length);
                std::string decoded = font_file_name_decode(bytes, platform);
                if (!decoded.empty()) {
                    bestRank = rank;
                    best = std::move(decoded);
                }
            }
            return best;
        }
    }

    std::string read_font_family_name(std::span<const std::byte> nameTable) {
        std::string name = font_file_name_find(nameTable, FONT_FILE_NAME_TYPOGRAPHIC_FAMILY);
        if (name.empty()) {
            name = font_file_name_find(nameTable, FONT_FILE_NAME_FAMILY);
        }
        return name;
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_file_importer

    std::string_view font_file_importer::id() const noexcept {
        return FONT_FILE_IMPORTER_ID;
    }

    u32 font_file_importer::version() const noexcept {
        return FONT_FILE_IMPORTER_VERSION;
    }

    std::span<const std::string_view> font_file_importer::extensions() const noexcept {
        return FONT_FILE_IMPORTER_EXTENSIONS;
    }

    core::result<assets::import_output> font_file_importer::import(assets::import_context &context) const {
        const std::string_view sourcePath = context.source_path();
        constexpr std::array<character_range, 1> printable = {character_range{U'\x20', U'\x7E'}};
        const core::result<void> checked = check_font_data(context.source_bytes(), printable);
        if (!checked.has_value()) {
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "{}: not a font this build can draw: {}",
              sourcePath,
              checked.get_error().message()
            );
        }
        core::result<opentype_font> parsed = opentype_font::parse(
          std::vector<std::byte>(context.source_bytes().begin(), context.source_bytes().end())
        );
        if (!parsed.has_value()) {
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "{}: not a font this build can draw: {}",
              sourcePath,
              parsed.get_error().message()
            );
        }
        const opentype_font &font = parsed.value();

        core::json::document facts = core::json::document::object();
        facts.set("family", read_font_family_name(font.table(opentype_tag("name"))));
        facts.set("glyphCount", static_cast<u32>(font.glyph_count()));
        facts.set("unitsPerEm", static_cast<u32>(font.metrics().unitsPerEm));
        facts.set("ascender", static_cast<i32>(font.metrics().ascender));
        facts.set("descender", static_cast<i32>(font.metrics().descender));
        facts.set("kerning", font.has_kerning());
        core::json::document coverage = core::json::document::object();
        for (u32 set = 0; set < static_cast<u32>(font_glyph_set::COUNT); ++set) {
            const font_glyph_set glyphSet = static_cast<font_glyph_set>(set);
            u32 covered = 0;
            for (const code_point_range &range : glyph_set_ranges(glyphSet)) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    covered += font.glyph_for(character) != 0 ? 1u : 0u;
                }
            }
            coverage.set(to_string(glyphSet), covered);
        }
        facts.set("coverage", coverage);
        const std::string text = facts.to_canonical_string();

        assets::imported_asset primary = {};
        primary.displayName = std::string(core::vfs::path_utils::stem(sourcePath));
        primary.type = assets::make_asset_type_id(FONT_FILE_TYPE_NAME);
        primary.payload.resize(text.size());
        std::memcpy(primary.payload.data(), text.data(), text.size());

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }
}
