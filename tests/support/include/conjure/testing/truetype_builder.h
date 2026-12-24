#pragma once

#include "conjure/core/types.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A hand-built TrueType font for tests in every tree (docs/design/19_ui_system.md 21.1), moved from the kit's
// typography tests into conjure_test_support so that conjure_text's tests need no downloaded font: the GSUB reader,
// the advance check, the ligature atlas and the OpenType reader need fonts whose every rule a test knows, so the tests
// build them, written from the public OpenType specification (as the phase 0 spike's builder was). The font has the
// tables ImGui's rasteriser and the kit's font loader read (cmap, glyf, head, hhea, hmtx, loca, maxp) plus GDEF and
// GSUB: a few characters, each a box one cell (600 units of 1000) wide, a spacer, three ligature glyphs that keep the
// cell advance but reach one cell to the left (a negative bearing), a glyph two cells wide and a combining mark.
//
// Eight additions are opt-in, so the default font keeps its bytes: outline glyphs
// (ligature_font_options::outlineGlyphs: 'o', a ring of two contours with quadratic off-curve points whose inner
// contour is a hole, and 'v', a triangle), a 'kern' table (ligature_font_options::kernPairs, version 0 with one
// format 0 subtable), a GPOS table (ligature_font_options::gpos, built by build_gpos from pair adjustment
// subtables, pair_format1 and pair_format2), more mapped characters (ligature_font_options::extraCharacters), a
// 'name' table (ligature_font_options::nameRecords, format 0), any other table a test writes itself
// (ligature_font_options::extraTables), glyphs of very many points or contours
// (ligature_font_options::stressGlyphs), and CFF outlines in place of the TrueType ones (an OpenType .otf,
// ligature_font_options::cffOutlines), CID-keyed if asked (ligature_font_options::cffCidKeyed).
//
// The standard calt (make_standard_calt) replays the spike's cases: "->" through a format 3 rule and an extension
// lookup, "-->" blocked by a format 1 ignore rule, "!=" through format 2 classes, "==" through a range coverage while
// ignoring marks, and optionally "a!" into the two-cell glyph, which the advance check refuses. The builders of single
// substitution and chained context subtables are exposed so tests compose their own tables, damaged ones included.

namespace conjure::testing {

    /// <summary>
    /// The glyphs of the ligature test font.
    /// </summary>
    enum class ligature_glyph : u16 {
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
    [[nodiscard]] constexpr u16 glyph_id(ligature_glyph glyph) noexcept {
        return static_cast<u16>(glyph);
    }

    /// <summary>
    /// The font's units per em and cell advance; its ascender is 800 and its descender -200, so its ImGui size per em
    /// is exactly 1.
    /// </summary>
    inline constexpr u16 LIGATURE_FONT_UNITS_PER_EM = 1000;
    inline constexpr u16 LIGATURE_FONT_CELL = 600;

    /// <summary>
    /// A lookup record of a chained rule: the input position and the lookup it calls there.
    /// </summary>
    struct test_record {
        u16 sequence = 0;
        u16 lookup = 0;
    };

    /// <summary>
    /// One rule of a chained format 1 or 2 rule set: glyph ids (format 1) or class values (format 2).
    /// </summary>
    struct test_chain_rule {
        std::vector<u16> backtrack = {};       // closest first
        std::vector<u16> input = {};           // after the first input glyph
        std::vector<u16> lookahead = {};
        std::vector<test_record> records = {};
    };

    /// <summary>
    /// A range of a format 2 class definition.
    /// </summary>
    struct test_class_range {
        u16 first = 0;
        u16 last = 0;
        u16 value = 0;
    };

    /// <summary>
    /// A class definition of format 1 (classes from 'first' on) or format 2 (ranges).
    /// </summary>
    struct test_class_definition {
        u16 format = 1;
        u16 first = 0;
        std::vector<u16> classes = {};         // format 1
        std::vector<test_class_range> ranges = {};      // format 2
    };

    /// <summary>
    /// One lookup of a test GSUB table: its type, flag and subtables (each laid out on its own, offsets relative to
    /// its start). With 'viaExtension' every subtable is wrapped in an extension (type 7) subtable of the lookup's
    /// type; 'markFilteringSet' adds the field the UseMarkFilteringSet flag requires.
    /// </summary>
    struct test_lookup {
        u16 type = 1;
        u16 flag = 0;
        std::vector<std::vector<std::byte>> subtables = {};
        bool viaExtension = false;
        u16 markFilteringSet = 0;
    };

    /// <summary>
    /// A test GSUB table: its lookups and the one feature (under one script, default language system) that lists some.
    /// A 'secondScript' adds a second script whose default language system enables a second feature of its own
    /// (GPOS kerning reads one script before another); empty, the table has one script and one feature.
    /// </summary>
    struct test_gsub {
        std::vector<test_lookup> lookups = {};
        std::vector<u16> featureLookups = {};
        std::string_view script = "DFLT";
        std::string_view feature = "calt";
        u16 majorVersion = 1;
        std::string_view secondScript = {};
        std::string_view secondFeature = "kern";
        std::vector<u16> secondFeatureLookups = {};
    };

    /// <summary>
    /// Coverage tables: a list of glyphs (format 1) or ranges of first, last (format 2, coverage indices in order).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> coverage_format1(const std::vector<u16> &glyphs);
    [[nodiscard]] std::vector<std::byte> coverage_format2(
      const std::vector<std::pair<u16, u16>> &ranges
    );

    /// <summary>
    /// Single substitution subtables: format 1 adds 'delta' to every covered glyph; format 2 lists the substitutes in
    /// coverage order ('rangeCoverage': the coverage is one format 2 range from the first to the last glyph).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> single_format1(const std::vector<u16> &coverage, u16 delta);
    [[nodiscard]] std::vector<std::byte> single_format2(
      const std::vector<u16> &coverage,
      const std::vector<u16> &substitutes,
      bool rangeCoverage
    );

    /// <summary>
    /// A single substitution subtable of format 1 whose coverage is one range (format 2) from 'first' to 'last'.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> single_format1_range(
      u16 first,
      u16 last,
      u16 delta
    );

    /// <summary>
    /// Chained context subtables: format 1 (one rule set per covered glyph, an empty set a null offset), format 2 (one
    /// rule set per input class) and format 3 (coverages per position).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> chain_format1(
      const std::vector<u16> &coverage,
      const std::vector<std::vector<test_chain_rule>> &sets
    );
    [[nodiscard]] std::vector<std::byte> chain_format2(
      const std::vector<u16> &coverage,
      const test_class_definition &backtrackClasses,
      const test_class_definition &inputClasses,
      const test_class_definition &lookaheadClasses,
      const std::vector<std::vector<test_chain_rule>> &sets
    );
    [[nodiscard]] std::vector<std::byte> chain_format3(
      const std::vector<std::vector<u16>> &backtrack,
      const std::vector<std::vector<u16>> &input,
      const std::vector<std::vector<u16>> &lookahead,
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
    /// One kerning pair (of a 'kern' table or a GPOS pair adjustment): the adjustment, in font units, between the
    /// left and the right glyph.
    /// </summary>
    struct kern_pair {
        u16 left = 0;
        u16 right = 0;
        i16 value = 0;
    };

    /// <summary>
    /// The bytes of a GPOS table laid out as build_gsub lays out GSUB (one script, or two, each with its default
    /// language system and feature; the lookups); an extension subtable is type 9. Set the feature to "kern" for
    /// kerning.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_gpos(const test_gsub &table);

    /// <summary>
    /// The value format bits of a pair adjustment's value records (OpenType ValueFormat).
    /// </summary>
    inline constexpr u16 VALUE_X_PLACEMENT = 0x0001;
    inline constexpr u16 VALUE_Y_PLACEMENT = 0x0002;
    inline constexpr u16 VALUE_X_ADVANCE = 0x0004;
    inline constexpr u16 VALUE_Y_ADVANCE = 0x0008;

    /// <summary>
    /// The value every field of a pair adjustment's value records holds except the first record's XAdvance, so a
    /// reader that reads the wrong field sees it.
    /// </summary>
    inline constexpr i16 PAIR_OTHER_FIELD_VALUE = 1111;

    /// <summary>
    /// A pair adjustment subtable of format 1 (GPOS lookup type 2): a pair set per left glyph (coverage format 1, in
    /// glyph order), each pair's first value record holding the pair's value as its XAdvance (a 'valueFormat1' without
    /// VALUE_X_ADVANCE gives records that carry no value); every other field of either record holds
    /// PAIR_OTHER_FIELD_VALUE.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> pair_format1(
      const std::vector<kern_pair> &pairs,
      u16 valueFormat1 = VALUE_X_ADVANCE,
      u16 valueFormat2 = 0
    );

    /// <summary>
    /// A pair adjustment subtable of format 2: the left glyphs it covers, two class definitions and one XAdvance per
    /// class pair, row by row (first class, then second; class1Count x class2Count values, the counts one more than
    /// the highest class each definition gives). Other value record fields as in pair_format1.
    /// </summary>
    struct test_pair_classes {
        std::vector<u16> coverage = {};
        test_class_definition first = {};
        test_class_definition second = {};
        u16 class1Count = 1;
        u16 class2Count = 1;
        std::vector<i16> xAdvances = {};
        u16 valueFormat1 = VALUE_X_ADVANCE;
        u16 valueFormat2 = 0;
    };

    [[nodiscard]] std::vector<std::byte> pair_format2(const test_pair_classes &classes);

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
    /// The outline glyphs ligature_font_options::outlineGlyphs adds after the named and extra glyphs, in this order.
    /// </summary>
    enum class outline_glyph : u16 {
        RING = 0,               // 'o': an outer and an inner contour, quadratic curves; the inner one is a hole
        TRIANGLE,               // 'v': one contour of three on-curve points
        COUNT
    };

    /// <summary>
    /// The glyphs ligature_font_options::overlapGlyphs adds after the outline glyphs, in this order: shapes a distance
    /// field of all the outline's edges, or one of each contour joined, gets wrong. Every contour is clockwise but the
    /// ring's hole.
    /// </summary>
    enum class overlap_glyph : u16 {
        CROSS = 0,              // '+': two bars that cross; one field of all the edges has seams inside it
        DOT_IN_RING,            // '@': the ring with a square in its hole; joined fields lose the square
        CROSS_IN_RING,          // '#': the ring with two crossing bars in its hole; neither is right
        COUNT
    };

    /// <summary>
    /// The glyphs ligature_font_options::stressGlyphs adds after the overlap glyphs, in this order: outlines 15 em wide
    /// and high that a hostile font would hold, to test what bounds a rasteriser's work. FreeType itself draws no glyph
    /// of more than 16 em.
    /// </summary>
    enum class stress_glyph : u16 {
        ZIGZAG = 0,             // '$': one contour of 14,000 points, every line from the bottom to the top or back
        BOXES,                  // '%': 4,000 boxes, each over a part of its neighbours, clockwise
        COUNT
    };

    /// <summary>
    /// A record of a test 'name' table: its platform, encoding, language and name ids and its text, stored as UTF-16
    /// big-endian, or as one byte per code unit on the Macintosh platform (1).
    /// </summary>
    struct test_name_record {
        u16 platform = 3;
        u16 encoding = 1;
        u16 language = 0x0409;
        u16 nameId = 1;
        std::u16string text = {};
    };

    /// <summary>
    /// How make_ligature_font builds the font.
    /// </summary>
    struct ligature_font_options {
        bool withGsub = true;
        std::vector<std::byte> gsub = {};       // empty: build_gsub(make_standard_calt(calt))
        standard_calt_options calt = {};
        bool withGdef = true;
        // Extra glyphs past the named ones (one cell, no outline): room for tests that need many alternates.
        u16 extraGlyphs = 0;
        // The extra glyphs get the box outline of the mapped characters, so their alternates need atlas rectangles.
        bool extraGlyphsInked = false;
        // Not 0, with extraGlyphsInked: how wide the extra glyphs' boxes are, in font units.
        u16 extraGlyphWidth = 0;
        // Not 0: '~' maps to this glyph (an extra one), so a test can start a chain of substitutions anywhere.
        u16 tildeGlyph = 0;
        // Not 0: '=' maps through the character map's glyphIdArray, its segment's idDelta this value (which
        // OpenType adds to a glyphIdArray entry and stb_truetype does not).
        u16 equalGlyphArrayDelta = 0;
        // The format 4 subtable's searchRange, entrySelector and rangeShift are 0 (stb_truetype's search then
        // only ever lands on the first segment, ' ').
        bool zeroSearchFields = false;
        // The outline glyphs of outline_glyph, mapped from 'o' and 'v' (outline_glyph_id gives their ids).
        bool outlineGlyphs = false;
        // The glyphs of overlap_glyph, mapped from '+', '@' and '#' (overlap_glyph_id gives their ids).
        bool overlapGlyphs = false;
        // The glyphs of stress_glyph, mapped from '$' and '%' (stress_glyph_id gives their ids).
        bool stressGlyphs = false;
        // With stressGlyphs: this many composite glyphs of a few bytes each, all of them the zigzag at a twentieth of
        // its size, so one em wide and high. They follow the stress glyphs and are mapped from U+4E00 on.
        u16 stressComposites = 0;
        // Not empty: a 'kern' table of these pairs (sorted by the table as the format requires).
        std::vector<kern_pair> kernPairs = {};
        // Not empty: the font's GPOS table, these bytes (build_gpos).
        std::vector<std::byte> gpos = {};
        // More characters of the Basic Multilingual Plane the character map gives these glyphs (none the font maps
        // already).
        std::vector<std::pair<char16_t, u16>> extraCharacters = {};
        // Not empty: a 'name' table of these records, in this order.
        std::vector<test_name_record> nameRecords = {};
        // More tables, each a four-character tag the font does not have already and its bytes.
        std::vector<std::pair<std::string, std::vector<std::byte>>> extraTables = {};
        // The font is an OpenType .otf: a 'CFF ' table with the same boxes in place of 'glyf' and 'loca'. Not with
        // outlineGlyphs, overlapGlyphs or stressGlyphs, and for 229 glyphs at most (the predefined charset it names has
        // no more).
        bool cffOutlines = false;
        // With cffOutlines: the 'CFF ' table is CID-keyed, as those of large CJK families are. Its top dictionary has
        // the registry first and numbers of every form, two font dictionaries share the glyphs, and the second half of
        // the glyphs draw through subroutines that only the second dictionary has.
        bool cffCidKeyed = false;
    };

    /// <summary>
    /// The characters the font maps: ' ', '!', '-', '.', '=', '>', '<', 'a', '0' and 'x' (and U+0301 to the mark, '~'
    /// when tildeGlyph is set, 'o' and 'v' with outlineGlyphs, '+', '@' and '#' with overlapGlyphs, and '$' and '%'
    /// with stressGlyphs).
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
      u16 glyph,
      i32 left,
      i32 bottom,
      i32 right,
      i32 top
    );

    /// <summary>
    /// A GSUB table whose single substitutions chain eight mapped characters ('!' to 'x', glyphs 2 to 9) through
    /// 'generations' sets of fresh glyphs (generation k is glyphs COUNT + 8k to COUNT + 8k + 7): the closure holds
    /// 8 x generations alternates. Use with extraGlyphs of at least 8 x generations.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_chained_generations_gsub(u16 generations);

    /// <summary>
    /// The glyph id of an outline glyph in a font make_ligature_font builds with these options (outlineGlyphs on):
    /// after the named glyphs and the extra ones.
    /// </summary>
    [[nodiscard]] constexpr u16 outline_glyph_id(const ligature_font_options &options, outline_glyph glyph) noexcept {
        return static_cast<u16>(glyph_id(ligature_glyph::COUNT) + options.extraGlyphs + static_cast<u16>(glyph));
    }

    /// <summary>
    /// The glyph id of an overlap glyph in a font make_ligature_font builds with these options (overlapGlyphs on):
    /// after the outline glyphs, when the font has them.
    /// </summary>
    [[nodiscard]] constexpr u16 overlap_glyph_id(const ligature_font_options &options, overlap_glyph glyph) noexcept {
        const u16 outlines = options.outlineGlyphs ? static_cast<u16>(outline_glyph::COUNT) : u16{0};
        const u32 first = static_cast<u32>(outline_glyph_id(options, outline_glyph::RING)) + outlines;
        return static_cast<u16>(first + static_cast<u16>(glyph));
    }

    /// <summary>
    /// The glyph id of a stress glyph in a font make_ligature_font builds with these options (stressGlyphs on): after
    /// the overlap glyphs, when the font has them.
    /// </summary>
    [[nodiscard]] constexpr u16 stress_glyph_id(const ligature_font_options &options, stress_glyph glyph) noexcept {
        const u16 overlaps = options.overlapGlyphs ? static_cast<u16>(overlap_glyph::COUNT) : u16{0};
        const u32 first = static_cast<u32>(overlap_glyph_id(options, overlap_glyph::CROSS)) + overlaps;
        return static_cast<u16>(first + static_cast<u16>(glyph));
    }

    /// <summary>
    /// The bytes of a 'kern' table: version 0, one horizontal format 0 subtable holding the pairs sorted by left, then
    /// right glyph, with the binary search fields the format defines.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> build_kern(const std::vector<kern_pair> &pairs);

    /// <summary>
    /// Kerning pairs for the test font: "ax" -80, "xa" -40, "va" -60 and "00" +20 font units ('v' needs
    /// outlineGlyphs on; pass the same options).
    /// </summary>
    [[nodiscard]] std::vector<kern_pair> standard_kern_pairs(const ligature_font_options &options);
}
