#pragma once

#include "conjure/core/api.h"
#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The font document (docs/design/19_ui_system.md 12.1.2): `<name>.font.json`, one per family, the settings document a
// game maker edits and the font importer reads. This header holds its model, the strict parser and the canonical
// writer; the importer, the cooked family and the glyph sources live elsewhere in conjure_text. It also reads the
// generated glyph list beside a document, `<name>.glyphs.json` (12.1.13).
//
// The schema is strict: an unknown member fails, and so does a `render.mode` with no renderer (MSDF, which is
// FONT_MODE_NOT_SUPPORTED), never a silent fallback to DYNAMIC. Every failure is a font_diagnostic carrying the file,
// the member's JSON pointer and the line of its key, so a game maker finds the member in the file.
//
// The canonical writer keeps the members a document holds, and only those, in one fixed order (doc 19 18.2): objects
// one member per line with two-space indentation, arrays of plain values on one line, LF line ends and a final line
// end. Optional members carry no default in the model (std::optional), so a document that leaves a member out is
// written back without it, and an inactive render block (`render.raster` while the mode is DYNAMIC) is kept as it
// was, so switching modes back restores its settings. The effective_* helpers give each setting with its default.

namespace conjure::text {

    /// <summary>
    /// Failures of a font document, of the font importer that reads it and bakes its glyphs, and of the rasteriser's
    /// installation (doc 19 12.1.2, 12.1.3, 12.1.14, 12.1.15).
    /// </summary>
    enum class font_error : u16 {
        NONE = 0,
        FONT_JSON_INVALID,          // the text is not JSON (or not UTF-8)
        FONT_FORMAT_INVALID,        // "format" is missing or is not "conjure.font"
        UNSUPPORTED_VERSION,        // "version" is newer than FONT_DOCUMENT_VERSION
        FONT_MEMBER_UNKNOWN,        // a member the schema does not define
        FONT_MEMBER_DUPLICATE,      // a member that appears twice in one object
        FONT_MEMBER_MISSING,        // a required member is absent ("version", "faces.regular", "origin.from")
        FONT_VALUE_INVALID,         // a member of the wrong JSON type, or a value outside its range or names
        FONT_PATH_INVALID,          // a file path that is empty, absolute, holds '..', '\' or a control character
        FONT_MODE_NOT_SUPPORTED,    // "render.mode" names a mode this build cannot render
        FONT_FACE_MISSING,          // the importer cannot read a face file the document names
        FONT_FACE_INVALID,          // a face file is not a font a rasteriser can read (the font check refuses it)
        FONT_LICENCE_INVALID,       // the licence or NOTICE file the document names is not UTF-8 text
        FONT_RASTERISER_MISMATCH,   // a rasteriser component of another build: its identity differs from the engine's
        FONT_RASTERISER_MISSING,    // no rasteriser component to import a RASTER or SDF family or load a DYNAMIC one
        FONT_BAKE_FAILED,           // a RASTER or SDF family's glyphs do not fit the atlas pages the document allows
        COUNT
    };

    /// <summary>
    /// The stable upper-case name of a code ("FONT_MODE_NOT_SUPPORTED"); "" for values outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view font_error_name(font_error code) noexcept;
}

CONJURE_DECLARE_ERROR_CATEGORY(conjure::text::font_error, "text.font", conjure::text::font_error_name);

namespace conjure::text {

    /// <summary>
    /// The document's "format" and the newest "version" this build reads.
    /// </summary>
    inline constexpr std::string_view FONT_DOCUMENT_FORMAT = "conjure.font";
    inline constexpr u32 FONT_DOCUMENT_VERSION = 1;

    /// <summary>
    /// The file name ending of a font document.
    /// </summary>
    inline constexpr std::string_view FONT_DOCUMENT_EXTENSION = ".font.json";

    /// <summary>
    /// The engine font (Inter), which every project can use with no import.
    /// </summary>
    inline constexpr std::string_view ENGINE_FONT_DOCUMENT = "engine://fonts/inter/inter.font.json";

    /// <summary>
    /// The generated glyph list's "format", the newest "version" this build reads, and its file name ending: the list
    /// of `inter.font.json` is `inter.glyphs.json`, beside it.
    /// </summary>
    inline constexpr std::string_view FONT_GLYPH_LIST_FORMAT = "conjure.font_glyphs";
    inline constexpr u32 FONT_GLYPH_LIST_VERSION = 1;
    inline constexpr std::string_view FONT_GLYPH_LIST_EXTENSION = ".glyphs.json";

    /// <summary>
    /// The defaults of the optional settings (doc 19 12.1.2).
    /// </summary>
    inline constexpr u32 DEFAULT_SUBPIXEL_BELOW_PX = 24;
    inline constexpr u32 DEFAULT_SDF_BAKE_EM_PX = 48;
    inline constexpr u32 DEFAULT_SDF_SPREAD_PX = 6;
    inline constexpr u32 DEFAULT_ATLAS_PAGE_SIZE = 1024;
    inline constexpr u32 DEFAULT_ATLAS_PADDING_PX = 1;
    inline constexpr u32 DEFAULT_ATLAS_MAX_PAGES = 16;
    // The scales of windows 720, 900, 1080, 1440 and 2160 pixels high, over the reference height of 1080: the scales of
    // the UI while project.json's "ui.reference_size" and "ui.scale_policy" are their defaults. A project with others
    // names its own. A new project's window is 900 high.
    inline constexpr std::array<f64, 5> DEFAULT_RASTER_SCALES = {0.667, 0.833, 1.0, 1.333, 2.0};

    /// <summary>
    /// The ranges the schema allows for the numeric settings (doc 19 12.1.2; the spread is the range FreeType's sdf
    /// module accepts). A larger subpixel threshold than MAX_SUBPIXEL_BELOW_PX is refused as a typo.
    /// </summary>
    inline constexpr u32 MAX_SUBPIXEL_BELOW_PX = 4096;
    inline constexpr u32 MIN_SDF_SPREAD_PX = 2;
    inline constexpr u32 MAX_SDF_SPREAD_PX = 32;
    inline constexpr u32 MIN_ATLAS_PAGE_SIZE = 256;
    inline constexpr u32 MAX_ATLAS_PAGE_SIZE = 4096;
    inline constexpr u32 MAX_ATLAS_PADDING_PX = 8;

    /// <summary>
    /// The largest code point `glyphs.ranges` and a glyph list may name (Unicode's last).
    /// </summary>
    inline constexpr u32 MAX_FONT_CODE_POINT = 0x10FFFF;

    /// <summary>
    /// The most numbers `render.raster.sizes`, `render.raster.scales` and each pixel list of a glyph list may hold: a
    /// family is baked at every size times every scale.
    /// </summary>
    inline constexpr usize MAX_FONT_SIZE_COUNT = 256;

    /// <summary>
    /// The most failures one parse reports, so that a long list of bad items cannot fill the memory.
    /// </summary>
    inline constexpr usize MAX_FONT_DIAGNOSTICS = 100;

    /// <summary>
    /// The largest SDF bake em: a glyph baked at a larger em could not fit the largest atlas page.
    /// </summary>
    inline constexpr u32 MAX_SDF_BAKE_EM_PX = MAX_ATLAS_PAGE_SIZE;

    /// <summary>
    /// How a family's glyph images are made (doc 19 12.1.3): while the game runs, or at import, which leaves the font
    /// file and its rasteriser out of an exported game.
    /// </summary>
    enum class font_render_mode : u8 {
        DYNAMIC = 0,        // rasterised at first use, at the size drawn
        RASTER,             // baked coverage, at the document's sizes and scales
        SDF                 // one baked distance field a glyph, drawn at any size
    };

    /// <summary>
    /// The faces of a family, in the order of the document's `faces` members.
    /// </summary>
    enum class font_face_style : u8 {
        REGULAR = 0,
        BOLD,
        ITALIC,
        BOLD_ITALIC,
        COUNT
    };

    /// <summary>
    /// What a DYNAMIC family rasterises ahead of its first use: CLOSURE, the characters of its glyph list.
    /// </summary>
    enum class font_prewarm : u8 {
        CLOSURE = 0
    };

    /// <summary>
    /// Where a document's files came from: added in this project, copied from the editor's font library, or shipped
    /// with the engine.
    /// </summary>
    enum class font_origin_source : u8 {
        PROJECT = 0,
        LIBRARY,
        ENGINE
    };

    /// <summary>
    /// Hinting of the coverage modes: LIGHT snaps outlines vertically only, so images agree with unhinted advances.
    /// </summary>
    enum class font_hinting : u8 {
        LIGHT = 0,
        NONE
    };

    /// <summary>
    /// The named blocks of `glyphs.sets` (doc 19 12.1.2).
    /// </summary>
    enum class font_glyph_set : u8 {
        BASIC_LATIN = 0,        // U+0020-007E
        LATIN_1,                // U+0020-007E and U+00A0-00FF
        LATIN_EXTENDED_A,       // U+0100-017F
        GREEK,                  // U+0370-03FF
        CYRILLIC,               // U+0400-04FF
        GENERAL_PUNCTUATION,    // U+2000-206F
        CURRENCY,               // U+20A0-20CF
        CJK_SYMBOLS,            // U+3000-303F
        HIRAGANA,               // U+3040-309F
        KATAKANA,               // U+30A0-30FF
        CJK_UNIFIED,            // U+4E00-9FFF
        HANGUL,                 // U+AC00-D7AF
        COUNT
    };

    /// <summary>
    /// The licence types a document declares (doc 19 12.1.10), by their SPDX identifiers where one exists. The
    /// engine does not interpret licences; the type selects what the export lists and whether it may ship the font.
    /// </summary>
    enum class font_licence_type : u8 {
        UNDECLARED = 0,
        OFL_1_1,                // "OFL-1.1"
        APACHE_2_0,             // "Apache-2.0"
        MIT,                    // "MIT"
        UBUNTU_FONT_1_0,        // "Ubuntu-font-1.0"
        CC0_1_0,                // "CC0-1.0"
        COMMERCIAL_EMBED,
        COMMERCIAL_BAKED,
        COMMERCIAL_DESKTOP,
        COUNT
    };

    /// <summary>
    /// An inclusive range of code points.
    /// </summary>
    struct code_point_range {
        char32_t first = 0;
        char32_t last = 0;

        [[nodiscard]] bool operator==(const code_point_range &) const = default;
    };

    /// <summary>
    /// The names the document uses: "DYNAMIC", "LIGHT", "LATIN_1", "OFL-1.1", "boldItalic", "CLOSURE", "LIBRARY".
    /// "" for values outside an enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(font_render_mode mode) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_hinting hinting) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_glyph_set set) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_licence_type type) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_face_style style) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_prewarm prewarm) noexcept;
    [[nodiscard]] CONJURE_API std::string_view to_string(font_origin_source source) noexcept;

    /// <summary>
    /// A licence type as the export's notices show it ("SIL Open Font License 1.1"); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view display_name(font_licence_type type) noexcept;

    /// <summary>
    /// The code points of a glyph set, ascending and disjoint; empty outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const code_point_range> glyph_set_ranges(font_glyph_set set) noexcept;

    /// <summary>
    /// `faces`: the font files of the family, paths relative to the document. A style the document leaves out, or whose
    /// file cannot be read, draws with `regular`.
    /// </summary>
    struct CONJURE_API font_faces {
        std::string regular = {};
        std::optional<std::string> bold = {};
        std::optional<std::string> italic = {};
        std::optional<std::string> boldItalic = {};

        [[nodiscard]] bool operator==(const font_faces &) const = default;

        /// <summary>
        /// The file the document names for a style; null when it names none.
        /// </summary>
        [[nodiscard]] const std::string *path_of(font_face_style style) const noexcept;
    };

    /// <summary>
    /// `licence`: what the export lists for the family and whether it may ship it (doc 19 12.1.10).
    /// </summary>
    struct font_licence {
        std::optional<font_licence_type> type = {};     // absent: UNDECLARED
        std::optional<std::string> file = {};           // the licence text, a path like a face's
        std::optional<std::string> copyright = {};      // one line
        std::optional<std::string> notice = {};         // free text printed with the family's entry
        std::optional<std::string> noticeFile = {};     // a NOTICE file the licence asks to reproduce, a path too

        [[nodiscard]] bool operator==(const font_licence &) const = default;
    };

    /// <summary>
    /// One file `origin.sha256` records: its path, as the document names it, and its SHA-256 (64 hexadecimal digits).
    /// </summary>
    struct font_origin_file {
        std::string path = {};
        std::string sha256 = {};

        [[nodiscard]] bool operator==(const font_origin_file &) const = default;
    };

    /// <summary>
    /// `origin`: where the family's files came from, written by the editor. The import warns about a file that no
    /// longer matches its SHA-256; nothing else reads it.
    /// </summary>
    struct font_origin {
        font_origin_source from = font_origin_source::PROJECT;
        std::optional<std::string> entry = {};          // the font library's entry; with LIBRARY, and only then
        std::optional<std::vector<font_origin_file>> sha256 = {};   // no path twice

        [[nodiscard]] bool operator==(const font_origin &) const = default;
    };

    /// <summary>
    /// `render.dynamic`: read when the mode is DYNAMIC.
    /// </summary>
    struct font_dynamic_settings {
        std::optional<font_prewarm> prewarm = {};

        [[nodiscard]] bool operator==(const font_dynamic_settings &) const = default;
    };

    /// <summary>
    /// `render.raster.sizes`: "AUTO" (the sizes the project uses) or a list of positive pixel sizes at scale 1.
    /// </summary>
    struct font_raster_sizes {
        bool automatic = true;
        std::vector<f64> pixels = {};       // empty when automatic, MAX_FONT_SIZE_COUNT at most

        [[nodiscard]] bool operator==(const font_raster_sizes &) const = default;
    };

    /// <summary>
    /// `render.raster`: read when the mode is RASTER; validated and kept otherwise.
    /// </summary>
    struct font_raster_settings {
        std::optional<font_raster_sizes> sizes = {};
        std::optional<std::vector<f64>> scales = {};    // positive, not empty, MAX_FONT_SIZE_COUNT at most
        std::optional<bool> antialias = {};

        [[nodiscard]] bool operator==(const font_raster_settings &) const = default;
    };

    /// <summary>
    /// `render.sdf`: read when the mode is SDF; validated and kept otherwise.
    /// </summary>
    struct font_sdf_settings {
        std::optional<u32> bakeEmPx = {};               // 1 to MAX_SDF_BAKE_EM_PX
        std::optional<u32> spreadPx = {};               // MIN_SDF_SPREAD_PX to MAX_SDF_SPREAD_PX

        [[nodiscard]] bool operator==(const font_sdf_settings &) const = default;
    };

    /// <summary>
    /// `render`: the mode and its settings.
    /// </summary>
    struct font_render_settings {
        std::optional<font_render_mode> mode = {};
        std::optional<font_hinting> hinting = {};
        std::optional<u32> subpixelBelowPx = {};        // 0 to MAX_SUBPIXEL_BELOW_PX
        std::optional<font_dynamic_settings> dynamic = {};
        std::optional<font_raster_settings> raster = {};
        std::optional<font_sdf_settings> sdf = {};

        [[nodiscard]] bool operator==(const font_render_settings &) const = default;
    };

    /// <summary>
    /// `glyphs`: the characters the family is expected to draw: the sets, the ranges and, unless `closure` is false,
    /// the characters of the generated glyph list beside the document. A baked family (RASTER, SDF) has no others; a
    /// DYNAMIC family draws every character its faces have, and these are the ones it kerns.
    /// </summary>
    struct font_glyphs {
        std::optional<std::vector<font_glyph_set>> sets = {};       // no set twice
        std::optional<std::vector<code_point_range>> ranges = {};   // each up to MAX_FONT_CODE_POINT; may overlap
        std::optional<bool> closure = {};                           // refused in an engine document

        [[nodiscard]] bool operator==(const font_glyphs &) const = default;
    };

    /// <summary>
    /// `atlas`: page layout of the baked modes (SDF, RASTER); validated and kept for a DYNAMIC family, which draws
    /// from the run-time pool instead.
    /// </summary>
    struct font_atlas {
        std::optional<u32> pageSize = {};               // a power of two, MIN_ATLAS_PAGE_SIZE to MAX_ATLAS_PAGE_SIZE
        std::optional<u32> paddingPx = {};              // 0 to MAX_ATLAS_PADDING_PX
        std::optional<u32> maxPages = {};               // positive

        [[nodiscard]] bool operator==(const font_atlas &) const = default;
    };

    /// <summary>
    /// A font document as parsed: the members it holds, in its current format version.
    /// </summary>
    struct CONJURE_API font_document {
        std::optional<std::string> name = {};           // absent: the importer takes the font's own family name
        font_faces faces = {};
        std::optional<font_licence> licence = {};
        std::optional<font_origin> origin = {};
        std::optional<font_render_settings> render = {};
        std::optional<font_glyphs> glyphs = {};
        std::optional<font_atlas> atlas = {};
        // Font documents by asset path, in the order they are asked for a character this family lacks; none twice, and
        // never this document.
        std::optional<std::vector<std::string>> fallback = {};
        std::optional<std::string> notes = {};

        [[nodiscard]] bool operator==(const font_document &) const = default;

        /// <summary>
        /// The settings with their defaults applied (DYNAMIC, LIGHT, DEFAULT_SUBPIXEL_BELOW_PX, LATIN_1 and
        /// GENERAL_PUNCTUATION, UNDECLARED, and the glyph list included, which holds for a project's document only:
        /// an engine document has no list). An SDF family's hinting is always NONE.
        /// </summary>
        [[nodiscard]] font_render_mode effective_mode() const noexcept;
        [[nodiscard]] font_hinting effective_hinting() const noexcept;
        [[nodiscard]] u32 effective_subpixel_below_px() const noexcept;
        [[nodiscard]] std::vector<font_glyph_set> effective_glyph_sets() const;
        [[nodiscard]] font_licence_type effective_licence_type() const noexcept;
        [[nodiscard]] bool effective_closure() const noexcept;

        /// <summary>
        /// The bake settings with their defaults applied: `render.raster` (AUTO, DEFAULT_RASTER_SCALES, antialiased),
        /// `render.sdf` and `atlas`.
        /// </summary>
        [[nodiscard]] font_raster_sizes effective_raster_sizes() const;
        [[nodiscard]] std::vector<f64> effective_raster_scales() const;
        [[nodiscard]] bool effective_antialias() const noexcept;
        [[nodiscard]] u32 effective_bake_em_px() const noexcept;
        [[nodiscard]] u32 effective_spread_px() const noexcept;
        [[nodiscard]] u32 effective_page_size() const noexcept;
        [[nodiscard]] u32 effective_padding_px() const noexcept;
        [[nodiscard]] u32 effective_max_pages() const noexcept;
    };

    /// <summary>
    /// A generated glyph list (doc 19 12.1.13): what the project's texts draw with one family, for the font importer.
    /// </summary>
    struct font_glyph_list {
        std::vector<char32_t> characters = {};          // ascending, each once
        std::vector<f64> sizesPx = {};                  // the pixel sizes they are drawn at, ascending; may be empty
        std::vector<f64> outlinesPx = {};               // the outline widths they are drawn with, likewise

        [[nodiscard]] bool operator==(const font_glyph_list &) const = default;
    };

    /// <summary>
    /// True for a document of the engine's own content, by its asset path ("engine://..."). No project's characters
    /// belong in it, so it has no glyph list and its `glyphs.closure` is refused.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_engine_font_document(std::string_view file) noexcept;

    /// <summary>
    /// One failure of a document: the code, the file as the caller named it, the JSON pointer of the member ("" for
    /// the document itself, "/render/mode" for a member) and the 1-based line of its key (of the parent's key for a
    /// missing member, of the failure for text that is not JSON), with one sentence saying what is wrong.
    /// </summary>
    struct font_diagnostic {
        font_error code = font_error::NONE;
        std::string file = {};
        std::string pointer = {};
        u32 line = 0;
        std::string message = {};
    };

    /// <summary>
    /// The diagnostic as one line of text: "<file>:<line>: <pointer>: <message>" (the pointer is "/" for the
    /// document itself).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string format_diagnostic(const font_diagnostic &diagnostic);

    /// <summary>
    /// Parses a font document. 'file' names it in diagnostics, and an engine document (is_engine_font_document) may not
    /// hold `glyphs.closure`. "format" and "version" are checked first: when either
    /// fails, that is the one failure reported (a newer version may hold members this build does not know). Otherwise
    /// every member is checked, so every failure of a well-formed JSON text is reported, MAX_FONT_DIAGNOSTICS of them
    /// at most: a last diagnostic with the code NONE then says how many more there are. Text that is not JSON (or not
    /// UTF-8) gives one FONT_JSON_INVALID. The diagnostics are ordered by line (failures on one line in the order they
    /// were checked). On failure the error carries the first diagnostic's code and every diagnostic, one
    /// format_diagnostic() line each, and 'outDiagnostics' receives them as records (it is cleared first, and left
    /// empty on success).
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<font_document> parse_font_document(
      std::string_view text,
      std::string_view file,
      std::vector<font_diagnostic> &outDiagnostics
    );

    /// <summary>
    /// parse_font_document() without the diagnostic records.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<font_document> parse_font_document(
      std::string_view text,
      std::string_view file
    );

    /// <summary>
    /// Parses a glyph list, as strictly as a font document: "format", "version" and "characters" are required, the
    /// code points and the "sizesPx" and "outlinesPx" ascend, and the error holds every diagnostic, one
    /// format_diagnostic() line each.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<font_glyph_list> parse_font_glyph_list(
      std::string_view text,
      std::string_view file
    );

    /// <summary>
    /// The canonical text of a document (see the header comment): the format and the current version, then the
    /// members it holds in the schema's order. Parsing it gives the document back, and writing a parsed canonical
    /// text gives the same bytes.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string write_font_document(const font_document &document);
}
