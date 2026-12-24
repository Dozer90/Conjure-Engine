#include "font_family_data.h"
#include "font_importers.h"
#include "glyph_bake.h"
#include "glyph_rasteriser.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/font_check.h"
#include "conjure/text/log_category.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"

#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The font document's importer and the family's loader (font_importers.h; docs/design/19_ui_system.md 12.1.2, 12.1.5,
// 12.1.10, 12.1.13, 12.1.14, 12.1.16). The import reads the document, makes the fallback documents it lists the
// family's dependencies, then reads its faces, its licence and NOTICE texts and its generated glyph list as side files
// of the document, so a change of any of them re-imports the family (and one of a fallback only reloads it). It checks
// each face as a rasteriser would read it, and cooks what layout reads at run time: per face its characters, every
// glyph's advance and kerning; the regular face's line metrics; the licence record; and the faces' font programs, or,
// for a baked family (RASTER, SDF), the glyph images made from them (glyph_bake.h) and no program.
//
// A DYNAMIC family draws every character its faces have (12.1.3), so each face's whole character map is cooked: text a
// player types is in no list. A baked family draws what was baked, so it keeps the characters the document lists: those
// of its glyph sets, its ranges and its glyph list together, and bakes their glyphs and the missing glyph of each
// face. One that a face lacks draws the missing glyph. It is no import warning (12.1.2 counts such characters in
// `font.get`): a block holds format characters and rare marks few faces map, so the engine font, Inter, would warn at
// every import of every project.
//
// The font check refuses a face that maps a listed character to a glyph it does not have. For a character no list names
// such a mapping only means that the face lacks it: the cooked map holds glyphs of the face alone, a rasteriser is
// handed nothing else, and the check covers the outlines of every glyph.
//
// A named face whose file cannot be read is a warning, and its style draws with the regular face; without the regular
// face there is no family, so that one fails the import. A project's document without a glyph list imports: the list is
// generated once something draws text with the family. Its path is asked for all the same, so its first appearance
// re-imports the family. A list that is there and cannot be read is a warning.
//
// Kerning is cooked between the glyphs of listed characters below U+3000 (Latin, Greek, Cyrillic, punctuation,
// currency): the reader fills every ordered pair in one pass (opentype_font::kerning_pairs), and the work and the
// payload grow with the square of the glyphs, so FONT_IMPORTER_MAX_KERNED_GLYPHS bounds them. A face whose kerning
// would still take too long to read (MAX_KERNING_READS) draws without it, with a warning. The CJK, kana and Hangul
// sets, which are set on a fixed grid, are not kerned.

namespace conjure::text::detail {

    namespace {

        constexpr std::array<std::string_view, 1> FONT_IMPORTER_EXTENSIONS = {FONT_DOCUMENT_EXTENSION};
        constexpr char32_t FONT_IMPORTER_KERNED_BELOW = 0x3000;

        // The most glyphs of a face kerning is cooked between: about a million pairs, 6 MB. The glyph sets below U+3000
        // have fewer characters together, so ranges and a glyph list alone can reach it.
        constexpr usize FONT_IMPORTER_MAX_KERNED_GLYPHS = 1024;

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

        /*-------------------------------------------------------------------*/
        // SHA-256 (FIPS 180-4), which `origin.sha256` records the document's files by

        constexpr usize FONT_IMPORTER_SHA_BLOCK = 64;
        constexpr std::array<u32, 8> FONT_IMPORTER_SHA_START = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
        };
        constexpr std::array<u32, 64> FONT_IMPORTER_SHA_ROUNDS = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };

        void font_importer_sha_block(std::array<u32, 8> &state, std::span<const std::byte> block) noexcept {
            std::array<u32, 64> words = {};
            for (usize index = 0; index < 16; ++index) {
                words[index] = read_u32(block, index * 4);
            }
            for (usize index = 16; index < words.size(); ++index) {
                const u32 early = words[index - 15];
                const u32 late = words[index - 2];
                const u32 sigma0 = std::rotr(early, 7) ^ std::rotr(early, 18) ^ (early >> 3u);
                const u32 sigma1 = std::rotr(late, 17) ^ std::rotr(late, 19) ^ (late >> 10u);
                words[index] = words[index - 16] + sigma0 + words[index - 7] + sigma1;
            }
            // The standard's working variables a to h, in that order.
            std::array<u32, 8> work = state;
            for (usize index = 0; index < words.size(); ++index) {
                const u32 sum1 = std::rotr(work[4], 6) ^ std::rotr(work[4], 11) ^ std::rotr(work[4], 25);
                const u32 choice = (work[4] & work[5]) ^ (~work[4] & work[6]);
                const u32 first = work[7] + sum1 + choice + FONT_IMPORTER_SHA_ROUNDS[index] + words[index];
                const u32 sum0 = std::rotr(work[0], 2) ^ std::rotr(work[0], 13) ^ std::rotr(work[0], 22);
                const u32 majority = (work[0] & work[1]) ^ (work[0] & work[2]) ^ (work[1] & work[2]);
                work = {
                    first + sum0 + majority, work[0], work[1], work[2], work[3] + first, work[4], work[5], work[6]
                };
            }
            for (usize index = 0; index < state.size(); ++index) {
                state[index] += work[index];
            }
        }

        // The SHA-256 of the bytes, as 64 lower-case hexadecimal digits.
        [[nodiscard]] std::string font_importer_sha256(std::span<const std::byte> bytes) {
            std::array<u32, 8> state = FONT_IMPORTER_SHA_START;
            const usize whole = bytes.size() - bytes.size() % FONT_IMPORTER_SHA_BLOCK;
            for (usize offset = 0; offset < whole; offset += FONT_IMPORTER_SHA_BLOCK) {
                font_importer_sha_block(state, bytes.subspan(offset, FONT_IMPORTER_SHA_BLOCK));
            }
            // The rest, a 1 bit, zeros, and the length in bits as the last 8 bytes of a block.
            const std::span<const std::byte> rest = bytes.subspan(whole);
            std::array<std::byte, FONT_IMPORTER_SHA_BLOCK * 2> tail = {};
            std::copy(rest.begin(), rest.end(), tail.begin());
            tail[rest.size()] = std::byte{0x80};
            const usize tailSize = rest.size() + 9 <= FONT_IMPORTER_SHA_BLOCK ? FONT_IMPORTER_SHA_BLOCK : tail.size();
            const u64 bitCount = static_cast<u64>(bytes.size()) * 8;
            for (usize index = 0; index < 8; ++index) {
                tail[tailSize - 1 - index] = static_cast<std::byte>((bitCount >> (8 * index)) & 0xFFu);
            }
            for (usize offset = 0; offset < tailSize; offset += FONT_IMPORTER_SHA_BLOCK) {
                font_importer_sha_block(
                  state,
                  std::span<const std::byte>(tail).subspan(offset, FONT_IMPORTER_SHA_BLOCK)
                );
            }
            std::string digest = {};
            for (const u32 word : state) {
                digest += std::format("{:08x}", word);
            }
            return digest;
        }

        /*-------------------------------------------------------------------*/
        // The document's fallbacks (12.1.16)

        // The 'fallback' list's documents by id, each once. A path with no document is skipped with a warning, so the
        // font still draws, and watched, so the document's appearance imports the font again; the payload keeps the
        // first, which the export refuses.
        [[nodiscard]] core::result<void> font_importer_resolve_fallbacks(
          assets::import_context &context,
          const font_document &document,
          font_family_data &data
        ) {
            if (!document.fallback.has_value()) {
                return {};
            }
            for (const std::string &path : *document.fallback) {
                const std::optional<assets::asset_id> found = context.find_asset_by_path(path);
                if (!found.has_value()) {
                    context.add_warning(
                      std::format("fallback '{}' is not in the project, so no character is drawn with it", path)
                    );
                    context.watch_path(path);
                    if (data.head.missingFallback.empty()) {
                        data.head.missingFallback = path;
                    }
                    continue;
                }
                if (*found == context.primary_id()) {
                    return core::make_error(
                      font_error::FONT_VALUE_INVALID,
                      "{}: fallback '{}' is the document itself",
                      context.source_path(),
                      path
                    );
                }
                if (std::ranges::find(data.fallbacks, *found) == data.fallbacks.end()) {
                    data.fallbacks.push_back(*found);
                }
            }
            return {};
        }

        /*-------------------------------------------------------------------*/
        // The document's files and characters

        // A file the document names, as a side file of it. A file that is not the one `origin.sha256` recorded is a
        // warning (12.1.2): someone replaced it after it was added, so its licence and entry may no longer describe it.
        [[nodiscard]] core::result<std::vector<std::byte>> font_importer_read_file(
          assets::import_context &context,
          const font_document &document,
          std::string_view path
        ) {
            core::result<std::vector<std::byte>> bytes = context.read_side_file(path);
            if (!bytes.has_value() || !document.origin.has_value() || !document.origin->sha256.has_value()) {
                return bytes;
            }
            for (const font_origin_file &file : *document.origin->sha256) {
                if (file.path == path && !core::str::iequals(file.sha256, font_importer_sha256(bytes.value()))) {
                    context.add_warning(
                      std::format(
                        "'{}' is not the file the font was added with: its SHA-256 differs from the one "
                        "'origin' records",
                        path
                      )
                    );
                }
            }
            return bytes;
        }

        // The text of a file the licence names ('member' says which); nothing, with a warning, when it cannot be read.
        [[nodiscard]] core::result<std::optional<std::string>> font_importer_read_licence_text(
          assets::import_context &context,
          const font_document &document,
          std::string_view member,
          std::string_view path
        ) {
            const core::result<std::vector<std::byte>> bytes = font_importer_read_file(context, document, path);
            if (!bytes.has_value()) {
                // Importing and previewing work whatever the licence says; the export decides what may ship.
                context.add_warning(
                  std::format(
                    "licence.{} '{}' cannot be read, so the family does not carry its text: {}",
                    member,
                    path,
                    bytes.get_error().message()
                  )
                );
                return std::optional<std::string>();
            }
            const std::string_view text = font_importer_text_of(bytes.value());
            if (!core::str::is_valid_utf8(text)) {
                return core::make_error(
                  font_error::FONT_LICENCE_INVALID,
                  "{}: licence.{} '{}' is not UTF-8 text",
                  context.source_path(),
                  member,
                  path
                );
            }
            return std::optional<std::string>(text);
        }

        // True for a document that has a generated glyph list, or gets one once something draws text with it.
        [[nodiscard]] bool font_importer_takes_list(std::string_view sourcePath, const font_document &document) {
            return !is_engine_font_document(sourcePath) && document.effective_closure();
        }

        // The generated list beside the document; an empty one when the document takes no list, or while the project
        // has none. A list that is not one fails the import: a family without the characters it lists
        // would draw tofu with nothing to say why.
        [[nodiscard]] core::result<font_glyph_list> font_importer_read_glyph_list(
          assets::import_context &context,
          const font_document &document
        ) {
            const std::string_view sourcePath = context.source_path();
            if (!font_importer_takes_list(sourcePath, document)) {
                return font_glyph_list();
            }
            const std::string name = font_importer_document_stem(sourcePath) + std::string(FONT_GLYPH_LIST_EXTENSION);
            const core::result<std::vector<std::byte>> bytes = context.read_side_file(name);
            if (!bytes.has_value()) {
                if (!bytes.get_error().is(assets::assets_error::NOT_FOUND)) {
                    context.add_warning(
                      std::format(
                        "the glyph list '{}' cannot be read, so its characters are left out: {}",
                        name,
                        bytes.get_error().message()
                      )
                    );
                }
                return font_glyph_list();
            }
            const std::string_view folder =
              sourcePath.substr(0, sourcePath.size() - core::vfs::path_utils::filename(sourcePath).size());
            return parse_font_glyph_list(font_importer_text_of(bytes.value()), std::format("{}{}", folder, name));
        }

        // True for a code point text can hold. A surrogate is no character, and the last two code points of each plane
        // never will be; a character map may close with one of them and point nowhere (U+FFFF ends every format 4 map).
        [[nodiscard]] bool font_importer_holds_text(char32_t character) noexcept {
            const u32 value = static_cast<u32>(character);
            return (value < 0xD800u || value > 0xDFFFu) && (value & 0xFFFEu) != 0xFFFEu;
        }

        // Adds the parts of 'range' text can hold to 'out'.
        void font_importer_add_text_ranges(std::vector<code_point_range> &out, const code_point_range &range) {
            char32_t character = range.first;
            while (character <= range.last) {
                if (!font_importer_holds_text(character)) {
                    ++character;
                    continue;
                }
                // The next code point text cannot hold: the surrogates' first, or the plane's last but one.
                const char32_t planeEnd = (character & ~char32_t{0xFFFF}) | char32_t{0xFFFE};
                const char32_t stop = character < 0xD800 ? char32_t{0xD800} : planeEnd;
                const char32_t last = static_cast<char32_t>(stop - 1);
                out.push_back(code_point_range{.first = character, .last = std::min(range.last, last)});
                character = stop;
            }
        }

        // The code points of the document's sets, its ranges and its glyph list that text can hold, ascending, each
        // once.
        [[nodiscard]] std::vector<code_point_range> font_importer_ranges(
          const font_document &document,
          std::span<const char32_t> listed
        ) {
            std::vector<code_point_range> ranges = {};
            for (const font_glyph_set set : document.effective_glyph_sets()) {
                const std::span<const code_point_range> setRanges = glyph_set_ranges(set);
                ranges.insert(ranges.end(), setRanges.begin(), setRanges.end());
            }
            if (document.glyphs.has_value() && document.glyphs->ranges.has_value()) {
                ranges.insert(ranges.end(), document.glyphs->ranges->begin(), document.glyphs->ranges->end());
            }
            for (const char32_t character : listed) {
                ranges.push_back(code_point_range{.first = character, .last = character});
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
            std::vector<code_point_range> text = {};
            for (const code_point_range &range : merged) {
                font_importer_add_text_ranges(text, range);
            }
            return text;
        }

        // A document without the member asks for none: CLOSURE is the only value it has.
        [[nodiscard]] bool font_importer_prewarms_list(const font_document &document) noexcept {
            return document.render.has_value() && document.render->dynamic.has_value() &&
              document.render->dynamic->prewarm == font_prewarm::CLOSURE;
        }

        // What the family is prewarmed with: the list's characters, without those the regular face lacks (a fallback
        // draws them and has a list of its own), and its sizes, as the layout's f32, without those text is never set
        // at.
        void font_importer_list_prewarm(const font_glyph_list &listed, font_family_data &data) {
            const std::vector<std::pair<char32_t, u16>> &regular =
              data.faces[static_cast<usize>(font_face_style::REGULAR)].characters;
            for (const char32_t character : listed.characters) {
                if (std::ranges::binary_search(regular, character, {}, &std::pair<char32_t, u16>::first)) {
                    data.prewarmCharacters.push_back(character);
                }
            }
            for (const f64 size : listed.sizesPx) {
                const f32 sizePx = static_cast<f32>(size);
                const f32 above = data.prewarmSizesPx.empty() ? 0.0f : data.prewarmSizesPx.back();
                if (sizePx > above && sizePx <= MAX_TEXT_SIZE_PX) {
                    data.prewarmSizesPx.push_back(sizePx);
                }
            }
        }

        /*-------------------------------------------------------------------*/
        // The faces

        // A face's bytes, checked and parsed; FONT_FACE_INVALID naming the document, the member and the file.
        [[nodiscard]] core::result<opentype_font> font_importer_parse_face(
          const assets::import_context &context,
          std::string_view style,
          std::string_view path,
          std::vector<std::byte> bytes,
          std::span<const code_point_range> ranges
        ) {
            const auto refused = [&context, style, path](std::string_view reason) {
                return core::make_error(
                  font_error::FONT_FACE_INVALID,
                  "{}: faces.{} '{}' is not a font this build can draw: {}",
                  context.source_path(),
                  style,
                  path,
                  reason
                );
            };
            std::vector<character_range> checkRanges = {{U'\x20', U'\x7E'}};
            for (const code_point_range &range : ranges) {
                checkRanges.push_back({range.first, range.last});
            }
            const core::result<void> checked = check_font_data(
              bytes,
              checkRanges,
              font_outlines::TRUE_TYPE_OR_CFF,
              character_map_rule::OPENTYPE
            );
            if (!checked.has_value()) {
                return refused(checked.get_error().message());
            }
            core::result<opentype_font> face = opentype_font::parse(std::move(bytes), character_map_rule::OPENTYPE);
            if (!face.has_value()) {
                return refused(face.get_error().message());
            }
            return face;
        }

        // The characters a family of 'mode' draws with a face, with their glyphs, ascending (see the header comment).
        [[nodiscard]] std::vector<std::pair<char32_t, u16>> font_importer_characters(
          const opentype_font &font,
          font_render_mode mode,
          std::span<const code_point_range> listed
        ) {
            std::vector<std::pair<char32_t, u16>> characters = {};
            if (mode == font_render_mode::DYNAMIC) {
                characters = font.characters();
                std::erase_if(characters, [](const std::pair<char32_t, u16> &entry) {
                    return !font_importer_holds_text(entry.first);
                });
                return characters;
            }
            for (const code_point_range &range : listed) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    const u16 glyph = font.glyph_for(character);
                    if (glyph != 0) {
                        characters.emplace_back(character, glyph);
                    }
                }
            }
            return characters;
        }

        // The kerning between the glyphs of the listed characters below FONT_IMPORTER_KERNED_BELOW. Where there are
        // more than FONT_IMPORTER_MAX_KERNED_GLYPHS, those of the glyph sets come first and 'outLeftOut' counts the
        // rest.
        // Fails when the kerning would take too long to read.
        [[nodiscard]] core::result<std::vector<font_kerning_pair>> font_importer_kerning(
          const opentype_font &font,
          std::span<const font_glyph_set> sets,
          std::span<const code_point_range> listed,
          usize &outLeftOut
        ) {
            outLeftOut = 0;
            std::vector<font_kerning_pair> kerning = {};
            if (!font.has_kerning()) {
                return kerning;
            }
            std::vector<bool> seen(font.glyph_count(), false);
            std::vector<u16> glyphs = {};
            const auto take = [&](const code_point_range &range) {
                for (char32_t character = range.first;
                     character <= range.last && character < FONT_IMPORTER_KERNED_BELOW;
                     ++character) {
                    const u16 glyph = font.glyph_for(character);
                    if (glyph == 0 || seen[glyph]) {
                        continue;
                    }
                    seen[glyph] = true;
                    if (glyphs.size() < FONT_IMPORTER_MAX_KERNED_GLYPHS) {
                        glyphs.push_back(glyph);
                    } else {
                        ++outLeftOut;
                    }
                }
            };
            for (const font_glyph_set set : sets) {
                for (const code_point_range &range : glyph_set_ranges(set)) {
                    take(range);
                }
            }
            for (const code_point_range &range : listed) {
                take(range);
            }
            std::sort(glyphs.begin(), glyphs.end());
            CONJURE_TRY_ASSIGN(const std::vector<glyph_kerning> pairs, font.kerning_pairs(glyphs));
            kerning.reserve(pairs.size());
            for (const glyph_kerning &pair : pairs) {
                kerning.push_back({pair.left, pair.right, pair.value});
            }
            return kerning;
        }

        // The advance of every glyph.
        [[nodiscard]] std::vector<u16> font_importer_advances(const opentype_font &font) {
            std::vector<u16> advances = {};
            advances.reserve(font.glyph_count());
            for (u32 glyph = 0; glyph < font.glyph_count(); ++glyph) {
                advances.push_back(font.advance(static_cast<u16>(glyph)));
            }
            return advances;
        }

        // hhea's lineGap (offset 8); 0 when the table is too short, which parse() has already refused.
        [[nodiscard]] i16 font_importer_line_gap(const opentype_font &face) noexcept {
            return read_i16(face.table(opentype_tag("hhea")), 8);
        }

        /*-------------------------------------------------------------------*/
        // The bake of a RASTER or SDF family

        // The size a RASTER family with AUTO sizes is baked at while no list names one: body text.
        constexpr f64 FONT_IMPORTER_AUTO_SIZE_PX = 16.0;

        // The sizes a family is baked at, in quarter pixels, ascending. A DYNAMIC family draws a glyph at the nearest
        // quarter pixel, so a RASTER family's size times scale is rounded the same way and draws the same pixels. A
        // product outside the sizes text is laid out at is left out; empty when all are.
        [[nodiscard]] std::vector<u16> font_importer_buckets(
          assets::import_context &context,
          const font_document &document,
          std::span<const f64> listedSizes
        ) {
            if (document.effective_mode() == font_render_mode::SDF) {
                return {static_cast<u16>(document.effective_bake_em_px() * 4)};
            }
            const font_raster_sizes sizes = document.effective_raster_sizes();
            std::vector<f64> pixels = sizes.pixels;
            if (sizes.automatic) {
                pixels.assign(listedSizes.begin(), listedSizes.end());
            }
            if (pixels.empty()) {
                pixels.push_back(FONT_IMPORTER_AUTO_SIZE_PX);
                if (!font_importer_takes_list(context.source_path(), document)) {
                    context.add_warning(
                      std::format(
                        "'render.raster.sizes' is AUTO and this document has no glyph list to take sizes from, so the "
                        "family is baked for text of {} px; name its sizes",
                        FONT_IMPORTER_AUTO_SIZE_PX
                      )
                    );
                }
            }
            // Many products round to one size, so each is marked instead of collected.
            std::vector<bool> asked(usize{FONT_ATLAS_MAX_BUCKET_QUARTER_PX} + 1, false);
            const std::vector<f64> scales = document.effective_raster_scales();
            for (const f64 size : pixels) {
                for (const f64 scale : scales) {
                    const f64 quarters = std::round(size * scale * 4.0);
                    // Text is laid out from 1 px on. The comparison is false for a product that is not finite.
                    if (quarters >= 4.0 && quarters <= static_cast<f64>(FONT_ATLAS_MAX_BUCKET_QUARTER_PX)) {
                        asked[static_cast<usize>(quarters)] = true;
                    }
                }
            }
            std::vector<u16> buckets = {};
            for (usize quarters = 0; quarters < asked.size(); ++quarters) {
                if (asked[quarters]) {
                    buckets.push_back(static_cast<u16>(quarters));
                }
            }
            return buckets;
        }

        // The missing glyph, then the glyphs of the characters in code point order, each once.
        [[nodiscard]] std::vector<u16> font_importer_baked_glyphs(const font_face_data &face) {
            std::vector<bool> seen(face.advances.size(), false);
            std::vector<u16> glyphs = {0};
            seen[0] = true;
            for (const auto &[character, glyph] : face.characters) {
                if (!seen[glyph]) {
                    seen[glyph] = true;
                    glyphs.push_back(glyph);
                }
            }
            return glyphs;
        }

        // "U+00E9", the first character a glyph draws; "the missing glyph" for glyph 0.
        [[nodiscard]] std::string font_importer_glyph_name(const font_face_data &face, u16 glyph) {
            for (const auto &[character, drawn] : face.characters) {
                if (drawn == glyph) {
                    return std::format("U+{:04X}", static_cast<u32>(character));
                }
            }
            return "the missing glyph";
        }

        void font_importer_report_faults(
          assets::import_context &context,
          const font_face_data &face,
          std::string_view name,
          std::string_view path,
          const glyph_bake_faults &faults
        ) {
            if (!faults.refused.empty()) {
                context.add_warning(
                  std::format(
                    "{} glyph(s) of faces.{} '{}' cannot be baked, so a fallback or the missing glyph draws their "
                    "characters, the first {}: {}",
                    faults.refused.size(),
                    name,
                    path,
                    font_importer_glyph_name(face, faults.refused.front()),
                    faults.refusal
                  )
                );
            }
            if (faults.flawed != 0) {
                context.add_warning(
                  std::format(
                    "{} glyph(s) of faces.{} '{}' have contours no distance field shows correctly, the first {}; "
                    "RASTER and DYNAMIC draw them as they are",
                    faults.flawed,
                    name,
                    path,
                    font_importer_glyph_name(face, faults.firstFlawed)
                  )
                );
            }
        }

        // Takes the characters of the glyphs without an image at some size out of the face, so the font does not claim
        // to draw them and a fallback is asked.
        void font_importer_drop_refused(font_face_data &face, std::span<const u16> refused) {
            if (refused.empty()) {
                return;
            }
            std::vector<bool> dropped(face.advances.size(), false);
            for (const u16 glyph : refused) {
                dropped[glyph] = true;
            }
            std::erase_if(face.characters, [&dropped](const auto &entry) { return dropped[entry.second]; });
        }

        // Bakes the family's glyph images from its faces' font programs, and drops the programs.
        [[nodiscard]] core::result<void> font_importer_bake(
          core::jobs::job_system *jobs,
          assets::import_context &context,
          const font_document &document,
          std::span<const f64> listedSizes,
          font_family_data &data
        ) {
            const std::shared_ptr<glyph_rasteriser> rasteriser = installed_glyph_rasteriser();
            if (rasteriser == nullptr) {
                return core::make_error(
                  font_error::FONT_RASTERISER_MISSING,
                  "{}: a {} family is baked at import, and the font rasteriser (the conjure_freetype library) is not "
                  "loaded",
                  context.source_path(),
                  to_string(data.head.mode)
                );
            }
            glyph_bake_desc desc = {};
            desc.mode = data.head.mode;
            desc.hinting = data.head.hinting;
            desc.antialias = document.effective_antialias();
            desc.subpixelBelowPx = data.head.subpixelBelowPx;
            desc.spreadPx = data.head.mode == font_render_mode::SDF ? document.effective_spread_px() : 0;
            desc.pageSize = document.effective_page_size();
            desc.paddingPx = document.effective_padding_px();
            desc.maxPages = document.effective_max_pages();
            desc.bucketsQuarterPx = font_importer_buckets(context, document, listedSizes);
            if (desc.bucketsQuarterPx.empty()) {
                return core::make_error(
                  font_error::FONT_BAKE_FAILED,
                  "{}: no size of 'render.raster' times a scale is from 1 to {} px",
                  context.source_path(),
                  FONT_ATLAS_MAX_BUCKET_QUARTER_PX / 4
                );
            }
            for (usize index = 0; index < data.faces.size(); ++index) {
                if (data.faces[index].present()) {
                    glyph_bake_face &face = desc.faces.emplace_back();
                    face.style = static_cast<font_face_style>(index);
                    face.program = data.faces[index].program;
                    face.glyphs = font_importer_baked_glyphs(data.faces[index]);
                }
            }

            glyph_bake_failure failure = {};
            std::optional<glyph_bake_result> baked = bake_glyphs(*rasteriser, desc, jobs, failure);
            if (!baked.has_value()) {
                const std::string *path = document.faces.path_of(failure.style);
                return core::make_error(
                  failure.code,
                  "{}: faces.{} '{}' cannot be baked: {}",
                  context.source_path(),
                  to_string(failure.style),
                  path == nullptr ? std::string_view() : std::string_view(*path),
                  failure.message
                );
            }
            for (usize index = 0; index < data.faces.size(); ++index) {
                const font_face_style style = static_cast<font_face_style>(index);
                const std::string *path = document.faces.path_of(style);
                if (path != nullptr) {
                    font_importer_report_faults(
                      context,
                      data.faces[index],
                      to_string(style),
                      *path,
                      baked->faults[index]
                    );
                }
                font_importer_drop_refused(data.faces[index], baked->faults[index].refused);
                data.faces[index].program = {};
            }
            data.atlas = std::move(baked->atlas);
            return {};
        }
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_importer

    font_importer::font_importer(core::jobs::job_system *jobs) noexcept :
        mJobs(jobs) {}

    font_importer::~font_importer() {}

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

        core::result<font_glyph_list> read = font_importer_read_glyph_list(context, document);
        if (!read.has_value()) {
            return std::move(read).get_error();
        }
        const font_glyph_list listed = std::move(read).value();
        const std::vector<code_point_range> ranges = font_importer_ranges(document, listed.characters);
        const std::vector<font_glyph_set> sets = document.effective_glyph_sets();

        font_family_data data = {};
        data.head.mode = document.effective_mode();
        data.head.hinting = document.effective_hinting();
        data.head.subpixelBelowPx = document.effective_subpixel_below_px();
        if (document.name.has_value()) {
            data.head.familyName = *document.name;
        }
        CONJURE_TRY(font_importer_resolve_fallbacks(context, document, data));

        for (usize index = 0; index < data.faces.size(); ++index) {
            const font_face_style style = static_cast<font_face_style>(index);
            const std::string *path = document.faces.path_of(style);
            if (path == nullptr) {
                continue;
            }
            const std::string_view name = to_string(style);
            core::result<std::vector<std::byte>> bytes = font_importer_read_file(context, document, *path);
            if (!bytes.has_value() && style == font_face_style::REGULAR) {
                return core::make_error(
                  font_error::FONT_FACE_MISSING,
                  "{}: faces.{} '{}' cannot be read: {}",
                  sourcePath,
                  name,
                  *path,
                  bytes.get_error().message()
                );
            }
            if (!bytes.has_value()) {
                context.add_warning(
                  std::format(
                    "faces.{} '{}' cannot be read, so its text draws with the regular face: {}",
                    name,
                    *path,
                    bytes.get_error().message()
                  )
                );
                continue;
            }
            const core::result<opentype_font> parsedFace =
              font_importer_parse_face(context, name, *path, std::move(bytes).value(), ranges);
            if (!parsedFace.has_value()) {
                return parsedFace.get_error();
            }
            const opentype_font &font = parsedFace.value();
            if (!font.table(opentype_tag("fvar")).empty()) {
                context.add_warning(
                  std::format("faces.{} '{}' is a variable font; only its default instance is drawn", name, *path)
                );
            }
            if (style == font_face_style::REGULAR) {
                data.head.ascender = font.metrics().ascender;
                data.head.descender = font.metrics().descender;
                data.head.lineGap = font_importer_line_gap(font);
                if (data.head.familyName.empty()) {
                    data.head.familyName = read_font_family_name(font.table(opentype_tag("name")));
                }
            }
            font_face_data &face = data.faces[index];
            face.unitsPerEm = font.metrics().unitsPerEm;
            face.characters = font_importer_characters(font, data.head.mode, ranges);
            face.advances = font_importer_advances(font);
            usize leftOut = 0;
            core::result<std::vector<font_kerning_pair>> kerning = font_importer_kerning(font, sets, ranges, leftOut);
            if (kerning.has_value()) {
                face.kerning = std::move(kerning).value();
            } else {
                context.add_warning(
                  std::format(
                    "faces.{} '{}' is drawn without kerning: {}",
                    name,
                    *path,
                    kerning.get_error().message()
                  )
                );
            }
            if (kerning.has_value() && leftOut != 0) {
                context.add_warning(
                  std::format(
                    "faces.{} '{}' is kerned between {} glyphs at most, those of the glyph sets first; {} more that "
                    "the ranges and the glyph list name are set without kerning",
                    name,
                    *path,
                    FONT_IMPORTER_MAX_KERNED_GLYPHS,
                    leftOut
                  )
                );
            }
            face.program.assign(font.data().begin(), font.data().end());
        }
        if (data.head.familyName.empty()) {
            data.head.familyName = font_importer_document_stem(sourcePath);
        }
        if (data.head.mode != font_render_mode::DYNAMIC) {
            CONJURE_TRY(font_importer_bake(mJobs, context, document, listed.sizesPx, data));
        } else if (font_importer_prewarms_list(document)) {
            font_importer_list_prewarm(listed, data);
        }

        data.head.licenceType = document.effective_licence_type();
        if (document.licence.has_value()) {
            const font_licence &licence = *document.licence;
            data.head.copyright = licence.copyright.value_or(std::string());
            data.head.notice = licence.notice.value_or(std::string());
            if (licence.file.has_value()) {
                CONJURE_TRY_ASSIGN(
                  std::optional<std::string> text,
                  font_importer_read_licence_text(context, document, "file", *licence.file)
                );
                data.head.licenceText = std::move(text).value_or(std::string());
            }
            if (licence.noticeFile.has_value()) {
                CONJURE_TRY_ASSIGN(
                  std::optional<std::string> text,
                  font_importer_read_licence_text(context, document, "noticeFile", *licence.noticeFile)
                );
                data.head.noticeFileUnread = !text.has_value();
                data.head.noticeText = std::move(text).value_or(std::string());
            }
        }

        assets::imported_asset primary = {};
        primary.displayName = font_importer_document_stem(sourcePath);
        primary.type = assets::make_asset_type_id(FONT_TYPE_NAME);
        primary.dependencies = data.fallbacks;
        std::ranges::sort(primary.dependencies);
        primary.payload = encode_font_family(data);

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_family_loader

    core::result<std::shared_ptr<font_family_data>> font_family_loader::load_cpu_typed(
      const assets::load_context &context,
      std::span<const std::byte> payloadBytes
    ) const {
        core::result<font_family_data> decoded = decode_font_family(payloadBytes);
        if (!decoded.has_value()) {
            return std::move(decoded).get_error();
        }
        std::shared_ptr<font_family_data> data = std::make_shared<font_family_data>(std::move(decoded).value());
        if (data->head.mode == font_render_mode::DYNAMIC && installed_glyph_rasteriser() == nullptr) {
            // The asset system reports a failed load as a warning. This one is an error: nothing the project's fonts
            // say can mend it.
            core::error missing = core::make_error(
              font_error::FONT_RASTERISER_MISSING,
              "font {} is DYNAMIC and the font rasteriser (the conjure_freetype library) is not loaded, so its text "
              "draws as boxes",
              data->head.familyName
            );
            CONJURE_LOG_ERROR(LOG_TEXT, "{}", missing.to_string());
            return missing;
        }
        data->identity = next_font_family_identity();
        data->document = context.id;
        return data;
    }

    core::result<font_family> font_family_loader::finalise_typed(
      const assets::finalise_context &context,
      std::shared_ptr<font_family_data> &&intermediate
    ) const {
        // Depth first, keeping each document's first appearance: a fallback, then its own chain, then the next.
        std::vector<font_family> &chain = intermediate->chain;
        core::flat_hash_set<u64> held = {};
        const auto append = [&chain, &held](const font_family &family) {
            if (!family.is_tofu() && chain.size() < MAX_FONT_CHAIN && held.insert(family.identity()).second) {
                chain.push_back(family);
            }
        };
        for (const assets::asset_id &document : intermediate->fallbacks) {
            const auto handle = std::ranges::find(context.dependencies, document, &assets::asset_handle::id);
            const font_family *family =
              handle == context.dependencies.end() ? nullptr : handle->get<font_family>();
            if (family == nullptr) {
                continue;       // it failed, and the asset system said why
            }
            for (usize index = 0; index < family->chain_size(); ++index) {
                append(family->chain_family(index));
            }
        }
        return font_family(std::move(intermediate));
    }

    std::optional<font_family> font_family_loader::create_fallback_typed() const {
        return font_family::create_fallback();
    }
}
