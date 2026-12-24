#pragma once

#include "conjure/text/font_document.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <compare>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The cooked payload of a font document (asset type "conjure.text.font"; docs/design/19_ui_system.md 12.1.5,
// 12.1.10): what text_layout.h's font_family shares. The importer writes it, the loader reads it, the export inspector
// reads its head. Every number is little-endian, written field by field:
//
//   "CJFF", u32 FONT_PAYLOAD_VERSION
//   u8 mode, u8 hinting, u8 licence type, u8 NOTICE file unread (0 or 1), u32 subpixelBelowPx
//   i16 ascender, i16 descender, i16 lineGap, u16 0                     (the regular face's hhea, font units)
//   string familyName, string copyright, string notice, string licenceText, string noticeText, string missingFallback
//                                                                       (u32 byte count + UTF-8 bytes each)
//   -- the head ends here --
//   u32 n, n x (u64 high, u64 low)                                      the 'fallback' documents' ids, in list order
//   u32 face count, then each face:
//     u8 style, u8 0, u16 unitsPerEm                                    ascending styles, the regular face first
//     u32 n, n x (u32 code point, u16 glyph)                            ascending code points, glyph not 0
//     u32 n, n x u16 advance                                            by glyph id, every glyph of the face
//     u32 n, n x (u16 left, u16 right, i16 value)                       ascending (left, right), value not 0
//     u32 n, n bytes                                                    the face's font program; none when baked
//   -- a DYNAMIC family goes on with what it is prewarmed with, both empty without 'render.dynamic.prewarm' --
//   u32 n, n x u32 code point                                           ascending
//   u32 n, n x u32 pixel size at scale 1, the bits of an f32            ascending, above 0, up to MAX_TEXT_SIZE_PX
//   -- a baked one (RASTER, SDF) goes on with its atlas --
//   u16 pageSize, u8 spreadPx (0 for RASTER), u8 antialias (0 or 1)
//   u16 n, n x u16 bucket size in quarter pixels                        ascending; for SDF one, the bake's em
//   u32 n, n x glyph image                                              ascending (face, bucket, phase, glyph)
//     u8 face, u8 phase, u16 bucket index, u16 glyph,
//     u16 page, u16 x, u16 y, u16 width, u16 height, i16 bearingX, i16 bearingY       (all 0 for no ink)
//   u16 n, n x pageSize x pageSize bytes                                the pages, R8, rows top first
//
// Metrics are read from these tables only; a font program is there for the rasteriser (12.1.5). Each face keeps its own
// character map and em, since the files of one family may cover different characters and even use different ems.

namespace conjure::text::detail {

    inline constexpr u32 FONT_PAYLOAD_VERSION = 3;

    /// <summary>
    /// The most families a chain holds after its own: a laid-out glyph names its family in 16 bits, the global fallback
    /// included.
    /// </summary>
    inline constexpr usize MAX_FONT_CHAIN = 0xFFFE;

    /// <summary>
    /// The payload's head: everything but the faces.
    /// </summary>
    struct font_family_head {
        font_render_mode mode = font_render_mode::DYNAMIC;
        font_hinting hinting = font_hinting::LIGHT;
        font_licence_type licenceType = font_licence_type::UNDECLARED;
        u32 subpixelBelowPx = DEFAULT_SUBPIXEL_BELOW_PX;
        i16 ascender = 0;
        i16 descender = 0;
        i16 lineGap = 0;
        std::string familyName = {};
        std::string copyright = {};
        std::string notice = {};
        std::string licenceText = {};
        std::string noticeText = {};        // the file 'licence.noticeFile' names, read at import
        // The document names a NOTICE file and the import could not read it; 'noticeText' is then empty, as it is for
        // a document that names none.
        bool noticeFileUnread = false;
        std::string missingFallback = {};   // the first 'fallback' path the import found no document at; "" for none

        [[nodiscard]] bool operator==(const font_family_head &) const = default;
    };

    /// <summary>
    /// A kerning pair, font units.
    /// </summary>
    struct font_kerning_pair {
        u16 left = 0;
        u16 right = 0;
        i16 value = 0;

        [[nodiscard]] bool operator==(const font_kerning_pair &) const = default;
    };

    /// <summary>
    /// The tables and the font program of one face. A font has at least one glyph, so a face with no advances is one
    /// the family does not have.
    /// </summary>
    struct font_face_data {
        u16 unitsPerEm = 0;
        std::vector<std::pair<char32_t, u16>> characters = {};
        std::vector<u16> advances = {};
        std::vector<font_kerning_pair> kerning = {};
        std::vector<std::byte> program = {};

        [[nodiscard]] bool present() const noexcept {
            return !advances.empty();
        }
    };

    /// <summary>
    /// The largest size in pixels layout sets text at, and so the largest a bucket has, in quarter pixels.
    /// </summary>
    inline constexpr f32 MAX_TEXT_SIZE_PX = 4096.0f;
    inline constexpr u32 FONT_ATLAS_MAX_BUCKET_QUARTER_PX = 4096 * 4;

    /// <summary>
    /// What a baked glyph image is found by: the face (its style), the bucket's index, the subpixel phase and the
    /// glyph.
    /// </summary>
    struct font_atlas_key {
        u8 face = 0;
        u16 bucket = 0;
        u8 phase = 0;
        u16 glyph = 0;

        [[nodiscard]] auto operator<=>(const font_atlas_key &) const = default;
    };

    /// <summary>
    /// A baked glyph's place in the pages; all zero for a glyph without ink. A glyph the rasteriser refused has none.
    /// </summary>
    struct font_atlas_image {
        font_atlas_key key = {};
        glyph_placement placement = {};
    };

    /// <summary>
    /// What a RASTER or SDF family draws: its glyph images in square R8 pages. A RASTER family has a bucket for each
    /// size it is baked at, an SDF family one: the em of its distance fields.
    /// </summary>
    struct font_atlas_data {
        u32 pageSize = 0;
        u32 spreadPx = 0;                           // SDF: the distance 128 steps of the field stand for
        bool antialias = true;                      // RASTER: false has only the values 0 and 255
        std::vector<u16> bucketsQuarterPx = {};
        std::vector<font_atlas_image> images = {};
        std::vector<u8> pixels = {};                // page after page

        [[nodiscard]] usize page_bytes() const noexcept {
            return static_cast<usize>(pageSize) * pageSize;
        }

        [[nodiscard]] usize page_count() const noexcept {
            return pageSize == 0 ? 0 : pixels.size() / page_bytes();
        }

        /// <summary>
        /// The placement of a glyph image; null when none was baked.
        /// </summary>
        [[nodiscard]] const glyph_placement *find(const font_atlas_key &key) const noexcept;
    };

    /// <summary>
    /// How many subpixel phases a bucket is baked at: GLYPH_SUBPIXEL_PHASES for antialiased coverage below the
    /// family's subpixel threshold, as a DYNAMIC family rasterises it, and 1 for everything else.
    /// </summary>
    [[nodiscard]] u32 font_atlas_phases(
      font_render_mode mode,
      bool antialias,
      u32 bucketQuarterPx,
      u32 subpixelBelowPx
    ) noexcept;

    /// <summary>
    /// A decoded payload. The loader stamps 'identity' (next_font_family_identity) and 'document' and fills 'chain';
    /// none of the three is part of the bytes.
    /// </summary>
    struct font_family_data {
        u64 identity = 0;
        assets::asset_id document = {};
        font_family_head head = {};
        std::array<font_face_data, static_cast<usize>(font_face_style::COUNT)> faces = {};     // by style
        font_atlas_data atlas = {};                 // of a RASTER or SDF family; no page for a DYNAMIC one
        std::vector<char32_t> prewarmCharacters = {};       // of a DYNAMIC family: its glyph list, when it says so
        std::vector<f32> prewarmSizesPx = {};
        std::vector<assets::asset_id> fallbacks = {};       // the documents of the 'fallback' list, in its order
        // The rest of the effective chain (12.1.16), which the loader computes from 'fallbacks'.
        std::vector<font_family> chain = {};

        /// <summary>
        /// The face text of a style draws with: its own, else the regular face.
        /// </summary>
        [[nodiscard]] const font_face_data &face(font_face_style style) const noexcept {
            const usize index = static_cast<usize>(style);
            return index < faces.size() && faces[index].present() ? faces[index] : faces[0];
        }
    };

    /// <summary>
    /// A number no payload of this process had before (1, 2, ...); any thread.
    /// </summary>
    [[nodiscard]] u64 next_font_family_identity() noexcept;

    /// <summary>
    /// The payload bytes of a family (its identity is not written).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> encode_font_family(const font_family_data &data);

    /// <summary>
    /// Reads a whole payload; PARSE_FAILURE naming what is wrong for bytes encode_font_family did not write (wrong
    /// magic or version, a value outside its enumeration, no regular face, faces, tables or a prewarm list out of
    /// order, a glyph past the advance table, a glyph image outside its page, text that is not UTF-8, bytes left over).
    /// </summary>
    [[nodiscard]] core::result<font_family_data> decode_font_family(std::span<const std::byte> payload);

    /// <summary>
    /// Reads only the head (the export inspector's read); errors as decode_font_family.
    /// </summary>
    [[nodiscard]] core::result<font_family_head> decode_font_family_head(std::span<const std::byte> payload);
}
