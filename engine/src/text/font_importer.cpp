#include "font_family_data.h"
#include "font_importers.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/font_check.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <utility>
#include <vector>

// The font document's importer and the family's loader (font_importers.h; docs/design/19_ui_system.md 12.1.5,
// 12.1.10, 12.1.14). The import reads the document, then its regular face and its licence text as side files of the
// document, checks the face as a rasteriser would read it, and cooks what layout reads at run time: the characters of
// the document's glyph sets that the face maps, every glyph's advance, the kerning between those characters' glyphs
// and the line metrics, with the face's font program and the licence record. A character of the sets that the face
// lacks is left out and draws the missing glyph. It is no import warning (12.1.2 counts such characters in `font.get`):
// a block holds format characters and rare marks few faces map, so the engine font, Inter, would warn at every import
// of every project.
//
// Kerning is cooked between the glyphs of characters below U+3000 (Latin, Greek, Cyrillic, punctuation, currency): the
// reader fills every ordered pair in one pass (opentype_font::kerning_pairs), and the work still grows with the square
// of the glyphs. A face whose kerning would take too long to read (MAX_KERNING_READS) draws without it, with a warning.
// The CJK, kana and Hangul sets, which are set on a fixed grid, are not kerned.

namespace conjure::text::detail {

    namespace {

        constexpr std::array<std::string_view, 1> FONT_IMPORTER_EXTENSIONS = {FONT_DOCUMENT_EXTENSION};
        constexpr char32_t FONT_IMPORTER_KERNED_BELOW = 0x3000;

        [[nodiscard]] std::string_view font_importer_text_of(std::span<const std::byte> bytes) noexcept {
            return std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }

        // "assets://fonts/inter.font.json" -> "inter".
        [[nodiscard]] std::string font_importer_document_stem(std::string_view sourcePath) {
            std::string_view name = core::vfs::path_utils::filename(sourcePath);
            if (name.size() > FONT_DOCUMENT_EXTENSION.size() && core::str::iends_with(name, FONT_DOCUMENT_EXTENSION)) {
                name.remove_suffix(FONT_DOCUMENT_EXTENSION.size());
            }
            return std::string(name);
        }

        // The code points of the sets, ascending, each once.
        [[nodiscard]] std::vector<code_point_range> font_importer_set_ranges(const std::vector<font_glyph_set> &sets) {
            std::vector<code_point_range> ranges = {};
            for (const font_glyph_set set : sets) {
                const std::span<const code_point_range> setRanges = glyph_set_ranges(set);
                ranges.insert(ranges.end(), setRanges.begin(), setRanges.end());
            }
            std::sort(ranges.begin(), ranges.end(), [](const code_point_range &left, const code_point_range &right) {
                return left.first < right.first;
            });
            std::vector<code_point_range> merged = {};
            for (const code_point_range &range : ranges) {
                if (!merged.empty() && range.first <= merged.back().last + 1) {
                    merged.back().last = std::max(merged.back().last, range.last);
                } else {
                    merged.push_back(range);
                }
            }
            return merged;
        }

        // hhea's lineGap (offset 8); 0 when the table is too short, which parse() has already refused.
        [[nodiscard]] i16 font_importer_line_gap(const opentype_font &face) noexcept {
            return read_i16(face.table(opentype_tag("hhea")), 8);
        }
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_importer

    std::string_view font_importer::id() const noexcept {
        return FONT_IMPORTER_ID;
    }

    u32 font_importer::version() const noexcept {
        return FONT_IMPORTER_VERSION;
    }

    std::span<const std::string_view> font_importer::extensions() const noexcept {
        return FONT_IMPORTER_EXTENSIONS;
    }

    core::result<assets::import_output> font_importer::import(assets::import_context &context) const {
        const std::string_view sourcePath = context.source_path();
        core::result<font_document> parsed = parse_font_document(
          font_importer_text_of(context.source_bytes()),
          sourcePath
        );
        if (!parsed.has_value()) {
            return std::move(parsed).get_error();
        }
        const font_document document = std::move(parsed).value();

        const std::string &facePath = document.faces.regular;
        core::result<std::vector<std::byte>> faceBytes = context.read_side_file(facePath);
        if (!faceBytes.has_value()) {
            return core::make_error(
              font_error::FONT_FACE_MISSING,
              "{}: faces.regular '{}' cannot be read: {}",
              sourcePath,
              facePath,
              faceBytes.get_error().message()
            );
        }
        const std::vector<font_glyph_set> sets = document.effective_glyph_sets();
        const std::vector<code_point_range> setRanges = font_importer_set_ranges(sets);
        std::vector<character_range> checkRanges = {{U'\x20', U'\x7E'}};
        for (const code_point_range &range : setRanges) {
            checkRanges.push_back({range.first, range.last});
        }
        const core::result<void> checked = check_font_data(faceBytes.value(), checkRanges);
        if (!checked.has_value()) {
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "{}: faces.regular '{}' is not a font this build can draw: {}",
              sourcePath,
              facePath,
              checked.get_error().message()
            );
        }
        core::result<opentype_font> face = opentype_font::parse(std::move(faceBytes).value());
        if (!face.has_value()) {
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "{}: faces.regular '{}' is not a font this build can draw: {}",
              sourcePath,
              facePath,
              face.get_error().message()
            );
        }
        const opentype_font &font = face.value();

        font_family_data data = {};
        data.head.mode = document.effective_mode();
        data.head.hinting = document.effective_hinting();
        data.head.subpixelBelowPx = document.effective_subpixel_below_px();
        data.head.unitsPerEm = font.metrics().unitsPerEm;
        data.head.ascender = font.metrics().ascender;
        data.head.descender = font.metrics().descender;
        data.head.lineGap = font_importer_line_gap(font);

        if (document.name.has_value()) {
            data.head.familyName = *document.name;
        } else {
            data.head.familyName = read_font_family_name(font.table(opentype_tag("name")));
        }
        if (data.head.familyName.empty()) {
            data.head.familyName = font_importer_document_stem(sourcePath);
        }
        data.head.licenceType = document.effective_licence_type();
        if (document.licence.has_value()) {
            data.head.copyright = document.licence->copyright.value_or(std::string());
            data.head.notice = document.licence->notice.value_or(std::string());
            if (document.licence->file.has_value()) {
                const std::string &licencePath = *document.licence->file;
                core::result<std::vector<std::byte>> licenceBytes = context.read_side_file(licencePath);
                if (!licenceBytes.has_value()) {
                    // Importing and previewing work whatever the licence says; the export decides what may ship.
                    context.add_warning(
                      std::format(
                        "licence.file '{}' cannot be read, so the family carries no licence text: {}",
                        licencePath,
                        licenceBytes.get_error().message()
                      )
                    );
                } else {
                    const std::string_view licenceText = font_importer_text_of(licenceBytes.value());
                    if (!core::str::is_valid_utf8(licenceText)) {
                        return core::make_error(
                          font_error::FONT_LICENCE_INVALID,
                          "{}: licence.file '{}' is not UTF-8 text",
                          sourcePath,
                          licencePath
                        );
                    }
                    data.head.licenceText = std::string(licenceText);
                }
            }
        }

        std::vector<u16> kernedGlyphs = {};
        for (const code_point_range &range : setRanges) {
            for (char32_t character = range.first; character <= range.last; ++character) {
                const u16 glyph = font.glyph_for(character);
                if (glyph == 0) {
                    continue;
                }
                data.characters.emplace_back(character, glyph);
                if (character < FONT_IMPORTER_KERNED_BELOW) {
                    kernedGlyphs.push_back(glyph);
                }
            }
        }
        data.advances.reserve(font.glyph_count());
        for (u32 glyph = 0; glyph < font.glyph_count(); ++glyph) {
            data.advances.push_back(font.advance(static_cast<u16>(glyph)));
        }
        if (font.has_kerning()) {
            std::sort(kernedGlyphs.begin(), kernedGlyphs.end());
            kernedGlyphs.erase(std::unique(kernedGlyphs.begin(), kernedGlyphs.end()), kernedGlyphs.end());
            const core::result<std::vector<glyph_kerning>> pairs = font.kerning_pairs(kernedGlyphs);
            if (pairs.has_value()) {
                data.kerning.reserve(pairs.value().size());
                for (const glyph_kerning &pair : pairs.value()) {
                    data.kerning.push_back({pair.left, pair.right, pair.value});
                }
            } else {
                context.add_warning(
                  std::format(
                    "faces.regular '{}' is drawn without kerning: {}",
                    facePath,
                    pairs.get_error().message()
                  )
                );
            }
        }
        data.program.assign(font.data().begin(), font.data().end());

        assets::imported_asset primary = {};
        primary.displayName = font_importer_document_stem(sourcePath);
        primary.type = assets::make_asset_type_id(FONT_TYPE_NAME);
        primary.payload = encode_font_family(data);

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_family_loader

    core::result<font_family> font_family_loader::load_cpu_typed(
      const assets::load_context &context,
      std::span<const std::byte> payloadBytes
    ) const {
        static_cast<void>(context);
        core::result<font_family_data> decoded = decode_font_family(payloadBytes);
        if (!decoded.has_value()) {
            return std::move(decoded).get_error();
        }
        std::shared_ptr<font_family_data> data = std::make_shared<font_family_data>(std::move(decoded).value());
        data->identity = next_font_family_identity();
        return font_family(std::move(data));
    }

    core::result<font_family> font_family_loader::finalise_typed(
      const assets::finalise_context &context,
      font_family &&intermediate
    ) const {
        static_cast<void>(context);
        return std::move(intermediate);
    }

    std::optional<font_family> font_family_loader::create_fallback_typed() const {
        return font_family::create_fallback();
    }
}
