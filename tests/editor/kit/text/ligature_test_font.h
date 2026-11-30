#pragma once

#include "conjure/core/types.h"

#include <cstddef>
#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

// A hand-built font with code ligatures for the kit's typography tests (docs/design/04b_editor_widget_kit.md 3.16.10):
// the GSUB reader, the advance check and the ligature atlas need fonts whose every rule a test knows, so the tests
// build them, written from the public OpenType specification (as the phase 0 spike's builder was). The font has the
// tables ImGui's rasteriser and the kit's font loader read (cmap, glyf, head, hhea, hmtx, loca, maxp) plus GDEF and
// GSUB: a few characters, each a box one cell (600 units of 1000) wide, a spacer, three ligature glyphs that keep the
// cell advance but reach one cell to the left (a negative bearing), a glyph two cells wide and a combining mark.
//
// The standard calt (make_standard_calt) replays the spike's cases: "->" through a format 3 rule and an extension
// lookup, "-->" blocked by a format 1 ignore rule, "!=" through format 2 classes, "==" through a range coverage while
// ignoring marks, and optionally "a!" into the two-cell glyph, which the advance check refuses. The builders of single
// substitution and chained context subtables are exposed so tests compose their own tables, damaged ones included.

namespace editor_test {

    /// <summary>
    /// The glyphs of the ligature test font.
    /// </summary>
    enum class ligature_glyph : conjure::u16 {
        NOTDEF = 0,
        SPACE,
        EXCLAM,                 // '!'
        HYPHEN,                 // '-'
        EQUAL,                  // '='
        GREATER,                // '>'
        LESS,                   // '<'
        LETTER_A,               // 'a'
        DIGIT_ZERO,             // '0'
        LETTER_X,               // 'x'
        PERIOD,                 // '.' (three of them stand in for the ellipsis the font lacks)
        LIG,                    // the spacer: no outline, one cell
        HYPHEN_GREATER_LIGA,    // "->"
        EQUAL_EQUAL_LIGA,       // "=="
        EXCLAM_EQUAL_LIGA,      // "!="
        BAD_WIDE,               // two cells wide: the advance check's negative case
        MARK,                   // U+0301, GDEF class 3 (the kit does not bake it)
        COUNT
    };

    /// <summary>
    /// A glyph id of the ligature test font.
    /// </summary>
    [[nodiscard]] constexpr conjure::u16 glyph_id(ligature_glyph glyph) noexcept {
        return static_cast<conjure::u16>(glyph);
    }

    /// <summary>
    /// The font's units per em and cell advance; its ascender is 800 and its descender -200, so its ImGui size per em
    /// is exactly 1.
    /// </summary>
    inline constexpr conjure::u16 LIGATURE_FONT_UNITS_PER_EM = 1000;
    inline constexpr conjure::u16 LIGATURE_FONT_CELL = 600;

    /// <summary>
    /// A lookup record of a chained rule: the input position and the lookup it calls there.
    /// </summary>
    struct test_record {
        conjure::u16 sequence = 0;
        conjure::u16 lookup = 0;
    };

    /// <summary>
    /// One rule of a chained format 1 or 2 rule set: glyph ids (format 1) or class values (format 2).
    /// </summary>
    struct test_chain_rule {
        std::vector<conjure::u16> backtrack = {};       // closest first
        std::vector<conjure::u16> input = {};           // after the first input glyph
        std::vector<conjure::u16> lookahead = {};
        std::vector<test_record> records = {};
    };

    /// <summary>
    /// A range of a format 2 class definition.
    /// </summary>
    struct test_class_range {
        conjure::u16 first = 0;
        conjure::u16 last = 0;
        conjure::u16 value = 0;
    };

    /// <summary>
    /// A class definition of format 1 (classes from 'first' on) or format 2 (ranges).
    /// </summary>
    struct test_class_definition {
        conjure::u16 format = 1;
        conjure::u16 first = 0;
        std::vector<conjure::u16> classes = {};         // format 1
        std::vector<test_class_range> ranges = {};      // format 2
    };

    /// <summary>
    /// One lookup of a test GSUB table: its type, flag and subtables (each laid out on its own, offsets relative to
    /// its start). With 'viaExtension' every subtable is wrapped in an extension (type 7) subtable of the lookup's
    /// type; 'markFilteringSet' adds the field the UseMarkFilteringSet flag requires.
    /// </summary>
    struct test_lookup {
        conjure::u16 type = 1;
        conjure::u16 flag = 0;
        std::vector<std::vector<std::byte>> subtables = {};
        bool viaExtension = false;
        conjure::u16 markFilteringSet = 0;
    };

    /// <summary>
    /// A test GSUB table: its lookups and the one feature (under one script, default language system) that lists some.
    /// </summary>
    struct test_gsub {
        std::vector<test_lookup> lookups = {};
        std::vector<conjure::u16> featureLookups = {};
        std::string_view script = "DFLT";
        std::string_view feature = "calt";
        conjure::u16 majorVersion = 1;
    };

    /// <summary>
    /// Coverage tables: a list of glyphs (format 1) or ranges of first, last (format 2, coverage indices in order).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> coverage_format1(const std::vector<conjure::u16> &glyphs);
    [[nodiscard]] std::vector<std::byte> coverage_format2(
      const std::vector<std::pair<conjure::u16, conjure::u16>> &ranges
    );

    /// <summary>
    /// Single substitution subtables: format 1 adds 'delta' to every covered glyph; format 2 lists the substitutes in
    /// coverage order ('rangeCoverage': the coverage is one format 2 range from the first to the last glyph).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> single_format1(const std::vector<conjure::u16> &coverage, conjure::u16 delta);
    [[nodiscard]] std::vector<std::byte> single_format2(
      const std::vector<conjure::u16> &coverage,
      const std::vector<conjure::u16> &substitutes,
      bool rangeCoverage
    );

    /// <summary>
    /// A single substitution subtable of format 1 whose coverage is one range (format 2) from 'first' to 'last'.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> single_format1_range(
      conjure::u16 first,
      conjure::u16 last,
      conjure::u16 delta
    );

    /// <summary>
    /// Chained context subtables: format 1 (one rule set per covered glyph, an empty set a null offset), format 2 (one
    /// rule set per input class) and format 3 (coverages per position).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> chain_format1(
      const std::vector<conjure::u16> &coverage,
      const std::vector<std::vector<test_chain_rule>> &sets
    );
    [[nodiscard]] std::vector<std::byte> chain_format2(
      const std::vector<conjure::u16> &coverage,
      const test_class_definition &backtrackClasses,
      const test_class_definition &inputClasses,
      const test_class_definition &lookaheadClasses,
      const std::vector<std::vector<test_chain_rule>> &sets
    );
    [[nodiscard]] std::vector<std::byte> chain_format3(
      const std::vector<std::vector<conjure::u16>> &backtrack,
      const std::vector<std::vector<conjure::u16>> &input,
      const std::vector<std::vector<conjure::u16>> &lookahead,
      const std::vector<test_record> &records
    );

    /// <summary>
    /// A ligature substitution subtable (type 4) turning '-' '>' into the "->" glyph: a lookup type the kit skips.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> ligature_subtable();

    /// <summary>
    /// The bytes of a GSUB table.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_gsub(const test_gsub &table);

    /// <summary>
    /// The bytes of the font's GDEF table: version 1.0 with glyph classes (the mark is class 3, every other glyph
    /// class 1).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_gdef();

    /// <summary>
    /// What make_standard_calt adds to the spike's cases.
    /// </summary>
    struct standard_calt_options {
        bool wideAlternate = false;         // "a!" turns 'a' into the two-cell glyph (the advance check refuses it)
        bool unsupportedLookup = false;     // a ligature lookup (type 4), which the kit skips, joins the feature
    };

    /// <summary>
    /// The standard calt of the header comment as a test GSUB table: lookups 0 to 2 (and 7, 9) are the feature's,
    /// 3 to 6 (and 8) the single substitutions its records call.
    /// </summary>
    [[nodiscard]] test_gsub make_standard_calt(const standard_calt_options &options = {});

    /// <summary>
    /// How make_ligature_font builds the font.
    /// </summary>
    struct ligature_font_options {
        bool withGsub = true;
        std::vector<std::byte> gsub = {};       // empty: build_gsub(make_standard_calt(calt))
        standard_calt_options calt = {};
        bool withGdef = true;
        // Extra glyphs past the named ones (one cell, no outline): room for tests that need many alternates.
        conjure::u16 extraGlyphs = 0;
        // The extra glyphs get the box outline of the mapped characters, so their alternates need atlas rectangles.
        bool extraGlyphsInked = false;
        // Not 0: '~' maps to this glyph (an extra one), so a test can start a chain of substitutions anywhere.
        conjure::u16 tildeGlyph = 0;
        // Not 0: '=' maps through the character map's glyphIdArray, its segment's idDelta this value (which
        // stb_truetype does not add to a glyphIdArray entry).
        conjure::u16 equalGlyphArrayDelta = 0;
        // The format 4 subtable's searchRange, entrySelector and rangeShift are 0 (the rasteriser's search then
        // only ever lands on the first segment, ' ').
        bool zeroSearchFields = false;
    };

    /// <summary>
    /// The characters the font maps: ' ', '!', '-', '.', '=', '>', '<', 'a', '0' and 'x' (and U+0301 to the mark, and
    /// '~' when tildeGlyph is set).
    /// </summary>
    inline constexpr std::string_view LIGATURE_FONT_CHARACTERS = " !-.=><a0x";

    /// <summary>
    /// The bytes of the ligature test font.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> make_ligature_font(const ligature_font_options &options = {});

    /// <summary>
    /// Rewrites the box in a glyph's header (xMin, yMin, xMax, yMax, font units) of a font make_ligature_font built;
    /// the outline stays. The rasteriser sizes a glyph's bitmap from that box.
    /// </summary>
    void set_glyph_box(
      std::vector<std::byte> &font,
      conjure::u16 glyph,
      conjure::i32 left,
      conjure::i32 bottom,
      conjure::i32 right,
      conjure::i32 top
    );

    /// <summary>
    /// A GSUB table whose single substitutions chain eight mapped characters ('!' to 'x', glyphs 2 to 9) through
    /// 'generations' sets of fresh glyphs (generation k is glyphs COUNT + 8k to COUNT + 8k + 7): the closure holds
    /// 8 x generations alternates. Use with extraGlyphs of at least 8 x generations.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_chained_generations_gsub(conjure::u16 generations);
}
