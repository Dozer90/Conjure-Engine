#include "conjure/testing/doctest.h"

#include "conjure/testing/truetype_builder.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <tuple>

using namespace conjure;

// The hand-built test font (truetype_builder.h), moved from the kit's typography tests; written from the public
// OpenType specification.

namespace {

    /// <summary>
    /// Big-endian bytes with offsets patched after the fact.
    /// </summary>
    class byte_writer {
        private:
            std::vector<std::byte> mBytes = {};

        public:
            [[nodiscard]] usize size() const noexcept {
                return mBytes.size();
            }

            [[nodiscard]] std::vector<std::byte> take() {
                return std::move(mBytes);
            }

            void byte(u32 value) {
                mBytes.push_back(static_cast<std::byte>(value & 0xFFu));
            }

            usize u16(u32 value) {
                const usize position = mBytes.size();
                mBytes.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
                mBytes.push_back(static_cast<std::byte>(value & 0xFFu));
                return position;
            }

            usize i16(i32 value) {
                return u16(static_cast<u32>(value) & 0xFFFFu);
            }

            usize u32v(u32 value) {
                const usize position = u16(value >> 16);
                (void) u16(value & 0xFFFFu);
                return position;
            }

            void tag(std::string_view text) {
                for (const char character : text) {
                    mBytes.push_back(static_cast<std::byte>(character));
                }
            }

            void bytes(const std::vector<std::byte> &data) {
                mBytes.insert(mBytes.end(), data.begin(), data.end());
            }

            void patch16(usize position, usize value) {
                mBytes[position] = static_cast<std::byte>((value >> 8) & 0xFFu);
                mBytes[position + 1] = static_cast<std::byte>(value & 0xFFu);
            }

            void patch32(usize position, usize value) {
                patch16(position, (value >> 16) & 0xFFFFu);
                patch16(position + 2, value & 0xFFFFu);
            }

            void align4() {
                while (mBytes.size() % 4 != 0) {
                    mBytes.push_back(std::byte{0});
                }
            }
    };

    void write_rule(byte_writer &out, const testing::test_chain_rule &rule) {
        (void) out.u16(static_cast<u32>(rule.backtrack.size()));
        for (const u16 value : rule.backtrack) {
            (void) out.u16(value);
        }
        (void) out.u16(static_cast<u32>(rule.input.size() + 1));
        for (const u16 value : rule.input) {
            (void) out.u16(value);
        }
        (void) out.u16(static_cast<u32>(rule.lookahead.size()));
        for (const u16 value : rule.lookahead) {
            (void) out.u16(value);
        }
        (void) out.u16(static_cast<u32>(rule.records.size()));
        for (const testing::test_record &record : rule.records) {
            (void) out.u16(record.sequence);
            (void) out.u16(record.lookup);
        }
    }

    /// <summary>
    /// Writes rule sets after a subtable's fixed part and patches their offsets (an empty set stays a null offset).
    /// </summary>
    void write_rule_sets(
      byte_writer &out,
      const std::vector<usize> &setPatches,
      const std::vector<std::vector<testing::test_chain_rule>> &sets
    ) {
        for (usize set = 0; set < sets.size(); ++set) {
            if (sets[set].empty()) {
                continue;
            }
            const usize setStart = out.size();
            out.patch16(setPatches[set], setStart);
            (void) out.u16(static_cast<u32>(sets[set].size()));
            std::vector<usize> rulePatches = {};
            for (usize rule = 0; rule < sets[set].size(); ++rule) {
                rulePatches.push_back(out.u16(0));
            }
            for (usize rule = 0; rule < sets[set].size(); ++rule) {
                out.patch16(rulePatches[rule], out.size() - setStart);
                write_rule(out, sets[set][rule]);
            }
        }
    }

    [[nodiscard]] std::vector<std::byte> class_definition(const testing::test_class_definition &definition) {
        byte_writer out = {};
        (void) out.u16(definition.format);
        if (definition.format == 1) {
            (void) out.u16(definition.first);
            (void) out.u16(static_cast<u32>(definition.classes.size()));
            for (const u16 value : definition.classes) {
                (void) out.u16(value);
            }
            return out.take();
        }
        (void) out.u16(static_cast<u32>(definition.ranges.size()));
        for (const testing::test_class_range &range : definition.ranges) {
            (void) out.u16(range.first);
            (void) out.u16(range.last);
            (void) out.u16(range.value);
        }
        return out.take();
    }

    /// <summary>
    /// A pair adjustment's value record: each field its format sets, XAdvance 'xAdvance' and the rest
    /// PAIR_OTHER_FIELD_VALUE (device-table offsets included, which no kerning reader follows).
    /// </summary>
    void write_value_record(byte_writer &out, u16 valueFormat, i16 xAdvance) {
        for (u16 bit = 1; bit <= 0x0080; bit = static_cast<u16>(bit << 1)) {
            if ((valueFormat & bit) == 0) {
                continue;
            }
            (void) out.i16(bit == testing::VALUE_X_ADVANCE ? xAdvance : testing::PAIR_OTHER_FIELD_VALUE);
        }
    }

    /// <summary>
    /// A glyph outline: one box contour of four on-curve points, coordinates as 16-bit deltas.
    /// </summary>
    void put_box(byte_writer &glyf, i32 left, i32 bottom, i32 right, i32 top) {
        (void) glyf.i16(1);         // numberOfContours
        (void) glyf.i16(left);      // xMin
        (void) glyf.i16(bottom);    // yMin
        (void) glyf.i16(right);     // xMax
        (void) glyf.i16(top);       // yMax
        (void) glyf.u16(3);         // endPtsOfContours[0]
        (void) glyf.u16(0);         // instructionLength
        for (int point = 0; point < 4; ++point) {
            glyf.bytes({std::byte{0x01}});  // on curve; x and y are signed 16-bit deltas
        }
        for (const i32 delta : {left, right - left, 0, left - right}) {
            (void) glyf.i16(delta);
        }
        for (const i32 delta : {bottom, 0, top - bottom, 0}) {
            (void) glyf.i16(delta);
        }
    }

    /// <summary>
    /// One point of a glyph contour: font units, on the curve or a quadratic control point.
    /// </summary>
    struct outline_point {
        i32 x = 0;
        i32 y = 0;
        bool onCurve = true;
    };

    /// <summary>
    /// A simple glyph of several contours (TrueType: outer contours clockwise, holes counter-clockwise), every
    /// coordinate a signed 16-bit delta.
    /// </summary>
    void put_contours(byte_writer &glyf, const std::vector<std::vector<outline_point>> &contours) {
        i32 left = 0;
        i32 bottom = 0;
        i32 right = 0;
        i32 top = 0;
        bool first = true;
        for (const std::vector<outline_point> &contour : contours) {
            for (const outline_point &point : contour) {
                left = first ? point.x : std::min(left, point.x);
                bottom = first ? point.y : std::min(bottom, point.y);
                right = first ? point.x : std::max(right, point.x);
                top = first ? point.y : std::max(top, point.y);
                first = false;
            }
        }
        (void) glyf.i16(static_cast<i32>(contours.size()));
        (void) glyf.i16(left);
        (void) glyf.i16(bottom);
        (void) glyf.i16(right);
        (void) glyf.i16(top);
        u32 lastPoint = 0;
        for (const std::vector<outline_point> &contour : contours) {
            lastPoint += static_cast<u32>(contour.size());
            (void) glyf.u16(lastPoint - 1);     // endPtsOfContours
        }
        (void) glyf.u16(0);                     // instructionLength
        for (const std::vector<outline_point> &contour : contours) {
            for (const outline_point &point : contour) {
                glyf.bytes({point.onCurve ? std::byte{0x01} : std::byte{0x00}});
            }
        }
        i32 previous = 0;
        for (const std::vector<outline_point> &contour : contours) {
            for (const outline_point &point : contour) {
                (void) glyf.i16(point.x - previous);
                previous = point.x;
            }
        }
        previous = 0;
        for (const std::vector<outline_point> &contour : contours) {
            for (const outline_point &point : contour) {
                (void) glyf.i16(point.y - previous);
                previous = point.y;
            }
        }
    }

    /// <summary>
    /// The contours of an outline glyph: the ring's outer contour clockwise and its hole counter-clockwise, each four
    /// on-curve points with a quadratic control point between them; the triangle clockwise.
    /// </summary>
    [[nodiscard]] std::vector<std::vector<outline_point>> outline_contours(testing::outline_glyph glyph) {
        if (glyph == testing::outline_glyph::TRIANGLE) {
            return {{{100, 600, true}, {500, 600, true}, {300, 0, true}}};
        }
        return {
            {
              {300, 50, true},
              {50, 50, false},
              {50, 300, true},
              {50, 550, false},
              {300, 550, true},
              {550, 550, false},
              {550, 300, true},
              {550, 50, false},
            },
            {
              {300, 150, true},
              {450, 150, false},
              {450, 300, true},
              {450, 450, false},
              {300, 450, true},
              {150, 450, false},
              {150, 300, true},
              {150, 150, false},
            },
        };
    }

    /// <summary>
    /// A clockwise box contour.
    /// </summary>
    [[nodiscard]] std::vector<outline_point> box_contour(i32 left, i32 bottom, i32 right, i32 top) {
        return {{left, bottom, true}, {left, top, true}, {right, top, true}, {right, bottom, true}};
    }

    /// <summary>
    /// The contours of an overlap glyph.
    /// </summary>
    [[nodiscard]] std::vector<std::vector<outline_point>> overlap_contours(testing::overlap_glyph glyph) {
        if (glyph == testing::overlap_glyph::CROSS) {
            return {box_contour(50, 250, 550, 350), box_contour(250, 50, 350, 550)};
        }
        std::vector<std::vector<outline_point>> contours = outline_contours(testing::outline_glyph::RING);
        if (glyph == testing::overlap_glyph::DOT_IN_RING) {
            contours.push_back(box_contour(250, 250, 350, 350));
            return contours;
        }
        contours.push_back(box_contour(180, 250, 420, 350));
        contours.push_back(box_contour(250, 180, 350, 420));
        return contours;
    }

    /// <summary>
    /// The contours of a stress glyph.
    /// </summary>
    [[nodiscard]] std::vector<std::vector<outline_point>> stress_contours(testing::stress_glyph glyph) {
        constexpr i32 EXTENT = 15 * testing::LIGATURE_FONT_UNITS_PER_EM;
        std::vector<std::vector<outline_point>> contours = {};
        if (glyph == testing::stress_glyph::ZIGZAG) {
            constexpr i32 POINTS = 14000;
            std::vector<outline_point> &line = contours.emplace_back();
            for (i32 point = 0; point < POINTS; ++point) {
                line.push_back(outline_point{point * EXTENT / POINTS, point % 2 == 0 ? 0 : EXTENT, true});
            }
            return contours;
        }
        constexpr i32 COLUMNS = 50;
        constexpr i32 ROWS = 80;
        constexpr i32 OVERLAP = 100;
        for (i32 row = 0; row < ROWS; ++row) {
            for (i32 column = 0; column < COLUMNS; ++column) {
                const i32 left = column * (EXTENT / COLUMNS);
                const i32 bottom = row * (EXTENT / ROWS);
                const i32 right = left + EXTENT / COLUMNS + OVERLAP;
                contours.push_back(box_contour(left, bottom, right, bottom + EXTENT / ROWS + OVERLAP));
            }
        }
        return contours;
    }

    /// <summary>
    /// A composite glyph of one component: a stress glyph at a twentieth of its size.
    /// </summary>
    void put_stress_composite(byte_writer &glyf, u16 component) {
        constexpr u32 ARGS_ARE_XY_VALUES = 0x0002;
        constexpr u32 WE_HAVE_A_SCALE = 0x0008;
        constexpr i32 TWENTIETH = 819;                  // F2Dot14
        (void) glyf.i16(-1);                            // numberOfContours: a composite
        (void) glyf.i16(0);
        (void) glyf.i16(0);
        (void) glyf.i16(testing::LIGATURE_FONT_UNITS_PER_EM);
        (void) glyf.i16(testing::LIGATURE_FONT_UNITS_PER_EM);
        (void) glyf.u16(ARGS_ARE_XY_VALUES | WE_HAVE_A_SCALE);
        (void) glyf.u16(component);
        (void) glyf.u16(0);                             // both offsets, a byte each
        (void) glyf.i16(TWENTIETH);
    }

    struct character_glyph {
        u16 character = 0;
        u16 glyph = 0;
    };

    struct glyph_shape {
        i32 left = 0;
        i32 bottom = 0;
        i32 right = 0;
        i32 top = 0;
        u16 advance = testing::LIGATURE_FONT_CELL;
        bool empty = false;
    };

    [[nodiscard]] glyph_shape shape_of(u16 glyph, const testing::ligature_font_options &options) {
        using testing::ligature_glyph;
        const ligature_glyph named = glyph < testing::glyph_id(ligature_glyph::COUNT)
          ? static_cast<ligature_glyph>(glyph)
          : ligature_glyph::COUNT;
        switch (named) {
            case ligature_glyph::COUNT:
                if (options.extraGlyphsInked && options.extraGlyphWidth != 0) {
                    return glyph_shape{100, 0, 100 + options.extraGlyphWidth, 600, testing::LIGATURE_FONT_CELL, false};
                }
                if (options.extraGlyphsInked) {
                    break;
                }
                return glyph_shape{0, 0, 0, 0, testing::LIGATURE_FONT_CELL, true};
            case ligature_glyph::SPACE:
            case ligature_glyph::LIG:
                return glyph_shape{0, 0, 0, 0, testing::LIGATURE_FONT_CELL, true};
            case ligature_glyph::HYPHEN_GREATER_LIGA:
            case ligature_glyph::EQUAL_EQUAL_LIGA:
            case ligature_glyph::EXCLAM_EQUAL_LIGA:
                // Ink across the previous cell: a negative bearing, as Fira Code's ligature glyphs have.
                return glyph_shape{-500, 100, 500, 500, testing::LIGATURE_FONT_CELL, false};
            case ligature_glyph::BAD_WIDE:
                return glyph_shape{100, 0, 1100, 600, static_cast<u16>(testing::LIGATURE_FONT_CELL * 2), false};
            case ligature_glyph::MARK:
                return glyph_shape{200, 650, 400, 750, testing::LIGATURE_FONT_CELL, false};
            default:
                break;
        }
        return glyph_shape{100, 0, 500, 600, testing::LIGATURE_FONT_CELL, false};
    }

    /// <summary>
    /// A CFF index: the item count, then, with items, four-byte offsets counted from 1 and the items.
    /// </summary>
    void put_cff_index(byte_writer &out, const std::vector<std::vector<std::byte>> &items) {
        (void) out.u16(static_cast<u32>(items.size()));
        if (items.empty()) {
            return;
        }
        out.byte(4);                    // offSize
        u32 offset = 1;
        (void) out.u32v(offset);
        for (const std::vector<std::byte> &item : items) {
            offset += static_cast<u32>(item.size());
            (void) out.u32v(offset);
        }
        for (const std::vector<std::byte> &item : items) {
            out.bytes(item);
        }
    }

    /// <summary>
    /// The outline of a glyph as a Type 2 charstring: a box from its lower left corner, or nothing.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> cff_outline(const glyph_shape &shape) {
        constexpr u32 NUMBER = 28;      // the next two bytes are a number
        constexpr u32 LINES_TO = 5;
        constexpr u32 END = 14;
        constexpr u32 MOVE_TO = 21;
        byte_writer out = {};
        const auto numbers = [&out](std::initializer_list<i32> values) {
            for (const i32 value : values) {
                out.byte(NUMBER);
                (void) out.i16(value);
            }
        };
        if (!shape.empty) {
            const i32 width = shape.right - shape.left;
            const i32 height = shape.top - shape.bottom;
            numbers({shape.left, shape.bottom});
            out.byte(MOVE_TO);
            numbers({0, height, width, 0, 0, -height});
            out.byte(LINES_TO);
        }
        out.byte(END);
        return out.take();
    }

    /// <summary>
    /// A 'CFF ' table (Adobe Technical Note 5176) with one font of these outlines: the header, the indexes of names,
    /// top dictionaries, strings and subroutines, the outlines, and a private dictionary that gives every glyph width 0
    /// ('hmtx' has the widths).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> cff_table(const std::vector<std::vector<std::byte>> &outlines) {
        constexpr u32 NUMBER = 29;      // the next four bytes are a number
        constexpr u32 CHAR_STRINGS = 17;
        constexpr u32 PRIVATE = 18;
        constexpr u32 DEFAULT_WIDTH = 20;
        constexpr u32 ZERO = 139;
        constexpr usize DICTIONARY_SIZE = 17;

        byte_writer name = {};
        name.tag("ConjureTest");
        byte_writer privateDictionary = {};
        privateDictionary.byte(ZERO);
        privateDictionary.byte(DEFAULT_WIDTH);
        const std::vector<std::byte> privateBytes = privateDictionary.take();
        byte_writer outlineIndex = {};
        put_cff_index(outlineIndex, outlines);

        byte_writer table = {};
        table.byte(1);                  // major
        table.byte(0);                  // minor
        table.byte(4);                  // hdrSize
        table.byte(4);                  // offSize
        put_cff_index(table, {name.take()});
        // After it: the top dictionary's index (a count, an offSize, two offsets and the dictionary), then the empty
        // indexes of strings and subroutines (two bytes each).
        const usize outlinesStart = table.size() + 2 + 1 + 2 * 4 + DICTIONARY_SIZE + 2 + 2;
        byte_writer dictionary = {};
        dictionary.byte(NUMBER);
        (void) dictionary.u32v(static_cast<u32>(outlinesStart));
        dictionary.byte(CHAR_STRINGS);
        dictionary.byte(NUMBER);
        (void) dictionary.u32v(static_cast<u32>(privateBytes.size()));
        dictionary.byte(NUMBER);
        (void) dictionary.u32v(static_cast<u32>(outlinesStart + outlineIndex.size()));
        dictionary.byte(PRIVATE);
        REQUIRE(dictionary.size() == DICTIONARY_SIZE);
        put_cff_index(table, {dictionary.take()});
        put_cff_index(table, {});
        put_cff_index(table, {});
        REQUIRE(table.size() == outlinesStart);
        table.bytes(outlineIndex.take());
        table.bytes(privateBytes);
        return table.take();
    }

    [[nodiscard]] u32 checksum(const std::vector<std::byte> &data) {
        u32 sum = 0;
        for (usize offset = 0; offset < data.size(); offset += 4) {
            u32 word = 0;
            for (usize index = 0; index < 4; ++index) {
                const usize at = offset + index;
                word = (word << 8) | (at < data.size() ? static_cast<u32>(data[at]) : 0u);
            }
            sum += word;
        }
        return sum;
    }

    /// <summary>
    /// Puts a number into a CFF dictionary in the shortest form that holds it.
    /// </summary>
    void put_cff_number(byte_writer &out, i32 value) {
        if (value >= -107 && value <= 107) {
            out.byte(static_cast<u32>(value + 139));
        } else if (value >= 108 && value <= 1131) {
            (void) out.u16(static_cast<u32>(247 * 256 + value - 108));
        } else if (value >= -1131 && value <= -108) {
            (void) out.u16(static_cast<u32>(251 * 256 - value - 108));
        } else if (value >= -32768 && value <= 32767) {
            out.byte(28);
            (void) out.i16(value);
        } else {
            out.byte(29);
            (void) out.u32v(static_cast<u32>(value));
        }
    }

    /// <summary>
    /// Puts a place or a size into a CFF dictionary as a five-byte number, so it does not change the dictionary's size.
    /// </summary>
    void put_cff_place(byte_writer &out, usize value) {
        out.byte(29);
        (void) out.u32v(static_cast<u32>(value));
    }

    /// <summary>
    /// Puts a CFF real number, whose digits are given two a byte.
    /// </summary>
    void put_cff_real(byte_writer &out, std::initializer_list<u32> digits) {
        out.byte(30);
        for (const u32 pair : digits) {
            out.byte(pair);
        }
    }

    /// <summary>
    /// Where the parts of a CID-keyed 'CFF ' table lie, from its start.
    /// </summary>
    struct cid_places {
        usize charset = 0;
        usize select = 0;
        usize outlines = 0;
        usize dictionaries = 0;
    };

    /// <summary>
    /// The top dictionary of a CID-keyed font: the registry and ordering (the font's own strings 391 and 392) and the
    /// supplement, a font box, a matrix of 1/1000 given as .001 and as 1E-3, the number of glyphs, and the places.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> cid_top_dictionary(const cid_places &places, u32 glyphCount) {
        byte_writer out = {};
        for (const i32 value : {391, 392, 0}) {
            put_cff_number(out, value);
        }
        (void) out.u16(12 * 256 + 30);      // ROS
        for (const i32 value : {-500, -200, 1100, 800}) {
            put_cff_number(out, value);
        }
        out.byte(5);                        // FontBBox
        put_cff_real(out, {0xA0, 0x01, 0xFF});
        put_cff_number(out, 0);
        put_cff_number(out, 0);
        put_cff_real(out, {0x1C, 0x3F});
        put_cff_number(out, 0);
        put_cff_number(out, 0);
        (void) out.u16(12 * 256 + 7);       // FontMatrix
        out.byte(28);
        (void) out.u16(glyphCount);
        (void) out.u16(12 * 256 + 34);      // CIDCount
        put_cff_place(out, places.charset);
        out.byte(15);                       // charset
        put_cff_place(out, places.outlines);
        out.byte(17);                       // CharStrings
        put_cff_place(out, places.dictionaries);
        (void) out.u16(12 * 256 + 36);      // FDArray
        put_cff_place(out, places.select);
        (void) out.u16(12 * 256 + 37);      // FDSelect
        return out.take();
    }

    /// <summary>
    /// A CID-keyed 'CFF ' table of these outlines (ligature_font_options::cffCidKeyed): the header, the indexes of
    /// names, top dictionaries, strings and subroutines, the charset, the choice of font dictionary for each glyph, the
    /// outlines, the two font dictionaries, their private dictionaries and the second one's subroutines.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> cid_table(const std::vector<std::vector<std::byte>> &outlines) {
        const usize half = outlines.size() / 2;
        const auto middle = outlines.begin() + static_cast<std::ptrdiff_t>(half);
        const std::vector<std::vector<std::byte>> subroutines(middle, outlines.end());
        std::vector<std::vector<std::byte>> glyphs(outlines.begin(), middle);
        for (usize index = 0; index < subroutines.size(); ++index) {
            // Subroutine numbers count from -107 in a font with fewer than 1240 of them.
            byte_writer call = {};
            put_cff_number(call, static_cast<i32>(index) - 107);
            call.byte(10);                  // callsubr
            glyphs.push_back(call.take());
        }

        byte_writer charset = {};
        charset.byte(2);                    // ranges with 16-bit counts: glyph 1 on are the characters 1 on
        (void) charset.u16(1);
        (void) charset.u16(static_cast<u32>(outlines.size() - 2));
        byte_writer select = {};
        select.byte(3);                     // ranges: a first glyph and its dictionary, then the glyph after the last
        (void) select.u16(2);
        (void) select.u16(0);
        select.byte(0);
        (void) select.u16(static_cast<u32>(half));
        select.byte(1);
        (void) select.u16(static_cast<u32>(outlines.size()));
        byte_writer outlineIndex = {};
        put_cff_index(outlineIndex, glyphs);
        byte_writer firstPrivate = {};
        put_cff_number(firstPrivate, 0);
        firstPrivate.byte(20);              // defaultWidthX
        byte_writer secondPrivate = {};
        put_cff_number(secondPrivate, 0);
        secondPrivate.byte(20);
        put_cff_number(secondPrivate, 4);   // its subroutines follow its four bytes
        secondPrivate.byte(19);             // Subrs
        const usize secondPrivateSize = secondPrivate.size();
        put_cff_index(secondPrivate, subroutines);

        byte_writer table = {};
        table.byte(1);                      // major
        table.byte(0);                      // minor
        table.byte(4);                      // hdrSize
        table.byte(4);                      // offSize
        byte_writer name = {};
        name.tag("ConjureTest");
        put_cff_index(table, {name.take()});
        byte_writer strings = {};
        byte_writer adobe = {};
        adobe.tag("Adobe");
        byte_writer identity = {};
        identity.tag("Identity");
        put_cff_index(strings, {adobe.take(), identity.take()});
        put_cff_index(strings, {});         // and the subroutines every dictionary shares: none

        // The top dictionary's index is a count, an offSize, two offsets and the dictionary, whose size the places do
        // not change; each font dictionary is two five-byte numbers and an operator.
        constexpr usize ONE_ITEM_INDEX = 2 + 1 + 2 * 4;
        constexpr usize TWO_ITEM_INDEX = 2 + 1 + 3 * 4;
        constexpr usize FONT_DICTIONARY = 11;
        const u32 glyphCount = static_cast<u32>(outlines.size());
        cid_places places = {};
        places.charset =
          table.size() + ONE_ITEM_INDEX + cid_top_dictionary(places, glyphCount).size() + strings.size();
        places.select = places.charset + charset.size();
        places.outlines = places.select + select.size();
        places.dictionaries = places.outlines + outlineIndex.size();
        const usize firstPlace = places.dictionaries + TWO_ITEM_INDEX + 2 * FONT_DICTIONARY;
        const usize secondPlace = firstPlace + firstPrivate.size();
        const auto font_dictionary = [](usize size, usize place) {
            byte_writer out = {};
            put_cff_place(out, size);
            put_cff_place(out, place);
            out.byte(18);                   // Private
            return out.take();
        };

        put_cff_index(table, {cid_top_dictionary(places, glyphCount)});
        table.bytes(strings.take());
        REQUIRE(table.size() == places.charset);
        table.bytes(charset.take());
        table.bytes(select.take());
        table.bytes(outlineIndex.take());
        REQUIRE(table.size() == places.dictionaries);
        put_cff_index(
          table,
          {font_dictionary(firstPrivate.size(), firstPlace), font_dictionary(secondPrivateSize, secondPlace)}
        );
        REQUIRE(table.size() == firstPlace);
        table.bytes(firstPrivate.take());
        table.bytes(secondPrivate.take());
        return table.take();
    }

    // A 'name' table of format 0: the records in the order given, their strings stored one after another.
    [[nodiscard]] std::vector<std::byte> name_table(const std::vector<testing::test_name_record> &records) {
        byte_writer storage = {};
        byte_writer table = {};
        (void) table.u16(0);            // format
        (void) table.u16(static_cast<u32>(records.size()));
        (void) table.u16(static_cast<u32>(6 + 12 * records.size()));     // storageOffset
        for (const testing::test_name_record &record : records) {
            const usize start = storage.size();
            for (const char16_t unit : record.text) {
                if (record.platform == 1) {
                    const char roman = static_cast<char>(unit & 0xFFu);
                    storage.tag(std::string_view(&roman, 1));
                } else {
                    (void) storage.u16(unit);
                }
            }
            (void) table.u16(record.platform);
            (void) table.u16(record.encoding);
            (void) table.u16(record.language);
            (void) table.u16(record.nameId);
            (void) table.u16(static_cast<u32>(storage.size() - start));
            (void) table.u16(static_cast<u32>(start));
        }
        table.bytes(storage.take());
        return table.take();
    }

    using testing::glyph_id;
    using testing::ligature_glyph;

    constexpr u16 NOTDEF = glyph_id(ligature_glyph::NOTDEF);
    constexpr u16 SPACE = glyph_id(ligature_glyph::SPACE);
    constexpr u16 EXCLAM = glyph_id(ligature_glyph::EXCLAM);
    constexpr u16 HYPHEN = glyph_id(ligature_glyph::HYPHEN);
    constexpr u16 EQUAL = glyph_id(ligature_glyph::EQUAL);
    constexpr u16 GREATER = glyph_id(ligature_glyph::GREATER);
    constexpr u16 LESS = glyph_id(ligature_glyph::LESS);
    constexpr u16 LETTER_A = glyph_id(ligature_glyph::LETTER_A);
    constexpr u16 DIGIT_ZERO = glyph_id(ligature_glyph::DIGIT_ZERO);
    constexpr u16 LETTER_X = glyph_id(ligature_glyph::LETTER_X);
    constexpr u16 PERIOD = glyph_id(ligature_glyph::PERIOD);
    constexpr u16 LIG = glyph_id(ligature_glyph::LIG);
    constexpr u16 HYPHEN_GREATER_LIGA = glyph_id(ligature_glyph::HYPHEN_GREATER_LIGA);
    constexpr u16 EQUAL_EQUAL_LIGA = glyph_id(ligature_glyph::EQUAL_EQUAL_LIGA);
    constexpr u16 EXCLAM_EQUAL_LIGA = glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA);
    constexpr u16 BAD_WIDE = glyph_id(ligature_glyph::BAD_WIDE);
    constexpr u16 MARK = glyph_id(ligature_glyph::MARK);
    constexpr u16 NAMED_GLYPHS = glyph_id(ligature_glyph::COUNT);
}

namespace conjure::testing {

    /*===========================================================================*/
    /*===========================================================================*/
    // Subtables

    std::vector<std::byte> coverage_format1(const std::vector<u16> &glyphs) {
        byte_writer out = {};
        (void) out.u16(1);
        (void) out.u16(static_cast<u32>(glyphs.size()));
        for (const u16 glyph : glyphs) {
            (void) out.u16(glyph);
        }
        return out.take();
    }

    std::vector<std::byte> coverage_format2(const std::vector<std::pair<u16, u16>> &ranges) {
        byte_writer out = {};
        (void) out.u16(2);
        (void) out.u16(static_cast<u32>(ranges.size()));
        u32 index = 0;
        for (const auto &[first, last] : ranges) {
            (void) out.u16(first);
            (void) out.u16(last);
            (void) out.u16(index);
            index += static_cast<u32>(last - first) + 1;
        }
        return out.take();
    }

    std::vector<std::byte> single_format1(const std::vector<u16> &coverage, u16 delta) {
        byte_writer out = {};
        (void) out.u16(1);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(delta);
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1(coverage));
        return out.take();
    }

    std::vector<std::byte> single_format2(
      const std::vector<u16> &coverage,
      const std::vector<u16> &substitutes,
      bool rangeCoverage
    ) {
        byte_writer out = {};
        (void) out.u16(2);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(static_cast<u32>(substitutes.size()));
        for (const u16 glyph : substitutes) {
            (void) out.u16(glyph);
        }
        out.patch16(coveragePatch, out.size());
        if (rangeCoverage) {
            out.bytes(coverage_format2({{coverage.front(), coverage.back()}}));
        } else {
            out.bytes(coverage_format1(coverage));
        }
        return out.take();
    }

    std::vector<std::byte> single_format1_range(u16 first, u16 last, u16 delta) {
        byte_writer out = {};
        (void) out.u16(1);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(delta);
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format2({{first, last}}));
        return out.take();
    }

    std::vector<std::byte> chain_format1(
      const std::vector<u16> &coverage,
      const std::vector<std::vector<test_chain_rule>> &sets
    ) {
        byte_writer out = {};
        (void) out.u16(1);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(static_cast<u32>(sets.size()));
        std::vector<usize> setPatches = {};
        for (usize set = 0; set < sets.size(); ++set) {
            setPatches.push_back(out.u16(0));
        }
        write_rule_sets(out, setPatches, sets);
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1(coverage));
        return out.take();
    }

    std::vector<std::byte> chain_format2(
      const std::vector<u16> &coverage,
      const test_class_definition &backtrackClasses,
      const test_class_definition &inputClasses,
      const test_class_definition &lookaheadClasses,
      const std::vector<std::vector<test_chain_rule>> &sets
    ) {
        byte_writer out = {};
        (void) out.u16(2);
        const usize coveragePatch = out.u16(0);
        const usize backtrackPatch = out.u16(0);
        const usize inputPatch = out.u16(0);
        const usize lookaheadPatch = out.u16(0);
        (void) out.u16(static_cast<u32>(sets.size()));
        std::vector<usize> setPatches = {};
        for (usize set = 0; set < sets.size(); ++set) {
            setPatches.push_back(out.u16(0));
        }
        write_rule_sets(out, setPatches, sets);
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1(coverage));
        out.patch16(backtrackPatch, out.size());
        out.bytes(class_definition(backtrackClasses));
        out.patch16(inputPatch, out.size());
        out.bytes(class_definition(inputClasses));
        out.patch16(lookaheadPatch, out.size());
        out.bytes(class_definition(lookaheadClasses));
        return out.take();
    }

    std::vector<std::byte> chain_format3(
      const std::vector<std::vector<u16>> &backtrack,
      const std::vector<std::vector<u16>> &input,
      const std::vector<std::vector<u16>> &lookahead,
      const std::vector<test_record> &records
    ) {
        byte_writer out = {};
        std::vector<std::pair<usize, const std::vector<u16> *>> patches = {};
        (void) out.u16(3);
        for (const std::vector<std::vector<u16>> *sequence : {&backtrack, &input, &lookahead}) {
            (void) out.u16(static_cast<u32>(sequence->size()));
            for (const std::vector<u16> &coverage : *sequence) {
                patches.emplace_back(out.u16(0), &coverage);
            }
        }
        (void) out.u16(static_cast<u32>(records.size()));
        for (const test_record &record : records) {
            (void) out.u16(record.sequence);
            (void) out.u16(record.lookup);
        }
        for (const auto &[patch, coverage] : patches) {
            out.patch16(patch, out.size());
            out.bytes(coverage_format1(*coverage));
        }
        return out.take();
    }

    std::vector<std::byte> ligature_subtable() {
        byte_writer out = {};
        (void) out.u16(1);                      // format
        const usize coveragePatch = out.u16(0);
        (void) out.u16(1);                      // ligatureSetCount
        const usize setPatch = out.u16(0);
        out.patch16(setPatch, out.size());
        (void) out.u16(1);                      // ligatureCount
        (void) out.u16(4);                      // the ligature, from the set
        (void) out.u16(HYPHEN_GREATER_LIGA);    // ligatureGlyph
        (void) out.u16(2);                      // componentCount
        (void) out.u16(GREATER);
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1({HYPHEN}));
        return out.take();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Tables

    std::vector<std::byte> pair_format1(const std::vector<kern_pair> &pairs, u16 valueFormat1, u16 valueFormat2) {
        std::vector<kern_pair> sorted = pairs;
        std::stable_sort(sorted.begin(), sorted.end(), [](const kern_pair &a, const kern_pair &b) {
            return std::tie(a.left, a.right) < std::tie(b.left, b.right);
        });
        std::vector<u16> lefts = {};
        for (const kern_pair &pair : sorted) {
            if (lefts.empty() || lefts.back() != pair.left) {
                lefts.push_back(pair.left);
            }
        }
        byte_writer out = {};
        (void) out.u16(1);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(valueFormat1);
        (void) out.u16(valueFormat2);
        (void) out.u16(static_cast<u32>(lefts.size()));
        std::vector<usize> setPatches = {};
        for (usize set = 0; set < lefts.size(); ++set) {
            setPatches.push_back(out.u16(0));
        }
        for (usize set = 0; set < lefts.size(); ++set) {
            out.patch16(setPatches[set], out.size());
            const auto count = std::count_if(sorted.begin(), sorted.end(), [&lefts, set](const kern_pair &pair) {
                return pair.left == lefts[set];
            });
            (void) out.u16(static_cast<u32>(count));
            for (const kern_pair &pair : sorted) {
                if (pair.left == lefts[set]) {
                    (void) out.u16(pair.right);
                    write_value_record(out, valueFormat1, pair.value);
                    write_value_record(out, valueFormat2, PAIR_OTHER_FIELD_VALUE);
                }
            }
        }
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1(lefts));
        return out.take();
    }

    std::vector<std::byte> pair_format2(const test_pair_classes &classes) {
        byte_writer out = {};
        (void) out.u16(2);
        const usize coveragePatch = out.u16(0);
        (void) out.u16(classes.valueFormat1);
        (void) out.u16(classes.valueFormat2);
        const usize firstPatch = out.u16(0);
        const usize secondPatch = out.u16(0);
        (void) out.u16(classes.class1Count);
        (void) out.u16(classes.class2Count);
        for (usize index = 0; index < static_cast<usize>(classes.class1Count) * classes.class2Count; ++index) {
            const i16 value = index < classes.xAdvances.size() ? classes.xAdvances[index] : i16{0};
            write_value_record(out, classes.valueFormat1, value);
            write_value_record(out, classes.valueFormat2, PAIR_OTHER_FIELD_VALUE);
        }
        out.patch16(coveragePatch, out.size());
        out.bytes(coverage_format1(classes.coverage));
        out.patch16(firstPatch, out.size());
        out.bytes(class_definition(classes.first));
        out.patch16(secondPatch, out.size());
        out.bytes(class_definition(classes.second));
        return out.take();
    }

    namespace {
        /// <summary>
        /// A GSUB or GPOS table (their common layout), 'extensionType' the table's extension lookup type.
        /// </summary>
        [[nodiscard]] std::vector<std::byte> truetype_builder_layout_table(const test_gsub &table, u16 extensionType) {
            byte_writer out = {};
            (void) out.u16(table.majorVersion);
            (void) out.u16(0);
            const usize scriptListPatch = out.u16(0);
            const usize featureListPatch = out.u16(0);
            const usize lookupListPatch = out.u16(0);

            // The script list: the script whose default language system enables feature 0 and, when one is given, a
            // second script whose default language system enables feature 1.
            const bool second = !table.secondScript.empty();
            const usize scriptList = out.size();
            out.patch16(scriptListPatch, scriptList);
            (void) out.u16(second ? 2u : 1u);
            out.tag(table.script);
            const usize scriptPatch = out.u16(0);
            usize secondScriptPatch = 0;
            if (second) {
                out.tag(table.secondScript);
                secondScriptPatch = out.u16(0);
            }
            const auto writeScript = [&out, scriptList](usize patch, u32 feature) {
                const usize script = out.size();
                out.patch16(patch, script - scriptList);
                const usize languagePatch = out.u16(0);
                (void) out.u16(0);                  // langSysCount
                out.patch16(languagePatch, out.size() - script);
                (void) out.u16(0);                  // lookupOrderOffset
                (void) out.u16(0xFFFF);             // requiredFeatureIndex
                (void) out.u16(1);                  // featureIndexCount
                (void) out.u16(feature);
            };
            writeScript(scriptPatch, 0);
            if (second) {
                writeScript(secondScriptPatch, 1);
            }

            // The feature list: the feature and, with a second script, the second feature.
            const usize featureList = out.size();
            out.patch16(featureListPatch, featureList);
            (void) out.u16(second ? 2u : 1u);
            out.tag(table.feature);
            const usize featurePatch = out.u16(0);
            usize secondFeaturePatch = 0;
            if (second) {
                out.tag(table.secondFeature);
                secondFeaturePatch = out.u16(0);
            }
            const auto writeFeature = [&out, featureList](usize patch, const std::vector<u16> &lookups) {
                out.patch16(patch, out.size() - featureList);
                (void) out.u16(0);                  // featureParamsOffset
                (void) out.u16(static_cast<u32>(lookups.size()));
                for (const u16 lookup : lookups) {
                    (void) out.u16(lookup);
                }
            };
            writeFeature(featurePatch, table.featureLookups);
            if (second) {
                writeFeature(secondFeaturePatch, table.secondFeatureLookups);
            }

            // The lookup list.
            const usize lookupList = out.size();
            out.patch16(lookupListPatch, lookupList);
            (void) out.u16(static_cast<u32>(table.lookups.size()));
            std::vector<usize> lookupPatches = {};
            for (usize lookup = 0; lookup < table.lookups.size(); ++lookup) {
                lookupPatches.push_back(out.u16(0));
            }
            for (usize index = 0; index < table.lookups.size(); ++index) {
                const test_lookup &lookup = table.lookups[index];
                const usize start = out.size();
                out.patch16(lookupPatches[index], start - lookupList);
                (void) out.u16(lookup.viaExtension ? extensionType : lookup.type);
                (void) out.u16(lookup.flag);
                (void) out.u16(static_cast<u32>(lookup.subtables.size()));
                std::vector<usize> subtablePatches = {};
                for (usize subtable = 0; subtable < lookup.subtables.size(); ++subtable) {
                    subtablePatches.push_back(out.u16(0));
                }
                if ((lookup.flag & 0x0010) != 0) {
                    (void) out.u16(lookup.markFilteringSet);
                }
                for (usize subtable = 0; subtable < lookup.subtables.size(); ++subtable) {
                    out.patch16(subtablePatches[subtable], out.size() - start);
                    if (lookup.viaExtension) {
                        const usize extension = out.size();
                        (void) out.u16(1);
                        (void) out.u16(lookup.type);
                        const usize offsetPatch = out.u32v(0);
                        out.patch32(offsetPatch, out.size() - extension);
                    }
                    out.bytes(lookup.subtables[subtable]);
                }
            }
            return out.take();
        }
    }

    std::vector<std::byte> build_gsub(const test_gsub &table) {
        return truetype_builder_layout_table(table, 7);
    }

    std::vector<std::byte> build_gpos(const test_gsub &table) {
        return truetype_builder_layout_table(table, 9);
    }

    std::vector<std::byte> build_gdef() {
        byte_writer out = {};
        (void) out.u16(1);                      // majorVersion
        (void) out.u16(0);                      // minorVersion
        (void) out.u16(12);                     // glyphClassDefOffset
        (void) out.u16(0);                      // attachListOffset
        (void) out.u16(0);                      // ligCaretListOffset
        (void) out.u16(0);                      // markAttachClassDefOffset
        test_class_definition classes = {};
        classes.format = 2;
        classes.ranges = {{NOTDEF, static_cast<u16>(MARK - 1), 1}, {MARK, MARK, 3}};
        out.bytes(class_definition(classes));
        return out.take();
    }

    test_gsub make_standard_calt(const standard_calt_options &options) {
        test_gsub table = {};
        table.lookups.resize(10);

        // L0 "->": an ignore rule (format 1), then '-' before '>' becomes the spacer and '>' after it the ligature.
        table.lookups[0].type = 6;
        table.lookups[0].subtables = {
            chain_format1({HYPHEN}, {{test_chain_rule{{HYPHEN}, {}, {GREATER}, {}}}}),
            chain_format3({}, {{HYPHEN}}, {{GREATER}}, {{0, 3}}),
            chain_format3({{LIG}}, {{GREATER}}, {}, {{0, 5}}),
        };

        // L1 "!=": class-based (format 2). Input classes '!' 1 and '=' 2; backtrack: the spacer is 1; look-ahead:
        // '=' is 1.
        test_class_definition backtrack = {};
        backtrack.first = LIG;
        backtrack.classes = {1};
        test_class_definition input = {};
        input.format = 2;
        input.ranges = {{EXCLAM, EXCLAM, 1}, {EQUAL, EQUAL, 2}};
        test_class_definition lookahead = {};
        lookahead.first = EQUAL;
        lookahead.classes = {1};
        table.lookups[1].type = 6;
        table.lookups[1].subtables = {
            chain_format2(
              {EXCLAM, EQUAL},
              backtrack,
              input,
              lookahead,
              {{}, {test_chain_rule{{}, {}, {1}, {{0, 3}}}}, {test_chain_rule{{1}, {}, {}, {{0, 4}}}}}
            ),
        };

        // L2 "==" ignoring marks: '=' before '=' becomes the spacer, '=' after it the ligature.
        table.lookups[2].type = 6;
        table.lookups[2].flag = 0x0008;
        table.lookups[2].subtables = {
            chain_format3({}, {{EQUAL}}, {{EQUAL}}, {{0, 3}}),
            chain_format3({{LIG}}, {{EQUAL}}, {}, {{0, 6}}),
        };

        // L3: '!', '-' and '=' become the spacer (format 2). L4: '=' becomes "!=" (format 1 delta). L5: an extension
        // wrapping '>' into "->". L6: '=' becomes "==" (format 2, range coverage).
        table.lookups[3].subtables = {single_format2({EXCLAM, HYPHEN, EQUAL}, {LIG, LIG, LIG}, false)};
        table.lookups[4].subtables = {single_format1({EQUAL}, static_cast<u16>(EXCLAM_EQUAL_LIGA - EQUAL))};
        table.lookups[5].viaExtension = true;
        table.lookups[5].subtables = {single_format1({GREATER}, static_cast<u16>(HYPHEN_GREATER_LIGA - GREATER))};
        table.lookups[6].subtables = {single_format2({EQUAL}, {EQUAL_EQUAL_LIGA}, true)};

        // L7 and L8: 'a' before '!' becomes the two-cell glyph. L9: a ligature lookup the kit skips.
        table.lookups[7].type = 6;
        table.lookups[7].subtables = {chain_format1({LETTER_A}, {{test_chain_rule{{}, {}, {EXCLAM}, {{0, 8}}}}})};
        table.lookups[8].subtables = {single_format1({LETTER_A}, static_cast<u16>(BAD_WIDE - LETTER_A))};
        table.lookups[9].type = 4;
        table.lookups[9].subtables = {ligature_subtable()};

        table.featureLookups = {0, 1, 2};
        if (options.wideAlternate) {
            table.featureLookups.push_back(7);
        }
        if (options.unsupportedLookup) {
            table.featureLookups.push_back(9);
        }
        return table;
    }

    std::vector<std::byte> build_chained_generations_gsub(u16 generations) {
        test_gsub table = {};
        constexpr u16 WIDTH = 8;
        for (u16 generation = 0; generation < generations; ++generation) {
            const u16 first = generation == 0 ? EXCLAM : static_cast<u16>(NAMED_GLYPHS + (generation - 1) * WIDTH);
            const u16 output = static_cast<u16>(NAMED_GLYPHS + generation * WIDTH);
            std::vector<u16> coverage = {};
            for (u16 offset = 0; offset < WIDTH; ++offset) {
                coverage.push_back(static_cast<u16>(first + offset));
            }
            test_lookup lookup = {};
            lookup.subtables = {single_format1(coverage, static_cast<u16>(output - first))};
            table.lookups.push_back(std::move(lookup));
            table.featureLookups.push_back(generation);
        }
        return build_gsub(table);
    }

    std::vector<std::byte> build_kern(const std::vector<kern_pair> &pairs) {
        std::vector<kern_pair> sorted = pairs;
        std::stable_sort(sorted.begin(), sorted.end(), [](const kern_pair &a, const kern_pair &b) {
            return std::tie(a.left, a.right) < std::tie(b.left, b.right);
        });
        const u32 count = static_cast<u32>(sorted.size());
        u32 searchPairs = 1;
        u32 entrySelector = 0;
        while (searchPairs * 2 <= count) {
            searchPairs *= 2;
            ++entrySelector;
        }
        constexpr u32 PAIR_SIZE = 6;
        byte_writer out = {};
        (void) out.u16(0);                              // version
        (void) out.u16(1);                              // nTables
        (void) out.u16(0);                              // subtable version
        (void) out.u16(14 + count * PAIR_SIZE);         // length: the 14-byte header, then the pairs
        (void) out.u16(0x0001);                         // coverage: horizontal, format 0
        (void) out.u16(count);                          // nPairs
        (void) out.u16(count == 0 ? 0 : searchPairs * PAIR_SIZE);                       // searchRange
        (void) out.u16(count == 0 ? 0 : entrySelector);                                 // entrySelector
        (void) out.u16(count == 0 ? 0 : (count - searchPairs) * PAIR_SIZE);             // rangeShift
        for (const kern_pair &pair : sorted) {
            (void) out.u16(pair.left);
            (void) out.u16(pair.right);
            (void) out.i16(pair.value);
        }
        return out.take();
    }

    std::vector<kern_pair> standard_kern_pairs(const ligature_font_options &options) {
        std::vector<kern_pair> pairs = {
            {LETTER_A, LETTER_X, -80},
            {LETTER_X, LETTER_A, -40},
            {DIGIT_ZERO, DIGIT_ZERO, 20},
        };
        if (options.outlineGlyphs) {
            pairs.push_back(kern_pair{outline_glyph_id(options, outline_glyph::TRIANGLE), LETTER_A, -60});
        }
        return pairs;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The font

    std::vector<std::byte> make_ligature_font(const ligature_font_options &options) {
        const u32 boxGlyphs = static_cast<u32>(NAMED_GLYPHS) + options.extraGlyphs;
        const u32 outlineCount = options.outlineGlyphs ? static_cast<u32>(outline_glyph::COUNT) : 0u;
        const u32 overlapCount = options.overlapGlyphs ? static_cast<u32>(overlap_glyph::COUNT) : 0u;
        const u32 overlapStart = boxGlyphs + outlineCount;
        const u32 stressStart = overlapStart + overlapCount;
        const u32 compositeStart = stressStart + (options.stressGlyphs ? static_cast<u32>(stress_glyph::COUNT) : 0u);
        REQUIRE((options.stressGlyphs || options.stressComposites == 0));
        const u32 glyphCount = compositeStart + options.stressComposites;

        // Long glyph locations, so every glyph may be any number of bytes.
        byte_writer glyf = {};
        byte_writer loca = {};
        for (u32 glyph = 0; glyph < glyphCount; ++glyph) {
            (void) loca.u32v(static_cast<u32>(glyf.size()));
            if (glyph >= compositeStart) {
                put_stress_composite(glyf, stress_glyph_id(options, stress_glyph::ZIGZAG));
                continue;
            }
            if (glyph >= stressStart) {
                put_contours(glyf, stress_contours(static_cast<stress_glyph>(glyph - stressStart)));
                continue;
            }
            if (glyph >= overlapStart) {
                put_contours(glyf, overlap_contours(static_cast<overlap_glyph>(glyph - overlapStart)));
                continue;
            }
            if (glyph >= boxGlyphs) {
                put_contours(glyf, outline_contours(static_cast<outline_glyph>(glyph - boxGlyphs)));
                continue;
            }
            const glyph_shape shape = shape_of(static_cast<u16>(glyph), options);
            if (!shape.empty) {
                put_box(glyf, shape.left, shape.bottom, shape.right, shape.top);
            }
        }
        (void) loca.u32v(static_cast<u32>(glyf.size()));

        byte_writer head = {};
        (void) head.u32v(0x00010000u);  // version
        (void) head.u32v(0x00010000u);  // fontRevision
        (void) head.u32v(0);            // checksumAdjustment
        (void) head.u32v(0x5F0F3CF5u);  // magicNumber
        (void) head.u16(0x000B);        // flags
        (void) head.u16(LIGATURE_FONT_UNITS_PER_EM);
        for (int field = 0; field < 4; ++field) {
            (void) head.u32v(0);        // created, modified
        }
        (void) head.i16(-500);          // xMin
        (void) head.i16(0);             // yMin
        (void) head.i16(1100);          // xMax
        (void) head.i16(800);           // yMax
        (void) head.u16(0);             // macStyle
        (void) head.u16(8);             // lowestRecPPEM
        (void) head.i16(2);             // fontDirectionHint
        (void) head.i16(1);             // indexToLocFormat: long
        (void) head.i16(0);             // glyphDataFormat

        byte_writer hhea = {};
        (void) hhea.u32v(0x00010000u);
        (void) hhea.i16(800);           // ascender
        (void) hhea.i16(-200);          // descender
        (void) hhea.i16(0);             // lineGap
        (void) hhea.u16(LIGATURE_FONT_CELL * 2);    // advanceWidthMax
        (void) hhea.i16(-500);          // minLeftSideBearing
        (void) hhea.i16(0);             // minRightSideBearing
        (void) hhea.i16(1100);          // xMaxExtent
        (void) hhea.i16(1);             // caretSlopeRise
        (void) hhea.i16(0);             // caretSlopeRun
        (void) hhea.i16(0);             // caretOffset
        for (int reserved = 0; reserved < 4; ++reserved) {
            (void) hhea.i16(0);
        }
        (void) hhea.i16(0);             // metricDataFormat
        (void) hhea.u16(glyphCount);    // numberOfHMetrics

        byte_writer hmtx = {};
        for (u32 glyph = 0; glyph < glyphCount; ++glyph) {
            if (glyph >= stressStart) {
                (void) hmtx.u16(LIGATURE_FONT_CELL);
                (void) hmtx.i16(0);
                continue;
            }
            if (glyph >= boxGlyphs) {
                // These glyphs are one cell wide; the bearing is the outline's left edge.
                const bool triangle = static_cast<outline_glyph>(glyph - boxGlyphs) == outline_glyph::TRIANGLE;
                (void) hmtx.u16(LIGATURE_FONT_CELL);
                (void) hmtx.i16(triangle ? 100 : 50);
                continue;
            }
            const glyph_shape shape = shape_of(static_cast<u16>(glyph), options);
            (void) hmtx.u16(shape.advance);
            (void) hmtx.i16(shape.left);
        }

        byte_writer maxp = {};
        (void) maxp.u32v(0x00005000u);  // version 0.5: the glyph count only
        (void) maxp.u16(glyphCount);

        // A Windows Unicode BMP subtable of format 4, one segment per character, then the closing one.
        std::vector<character_glyph> mapping = {
            {0x20, SPACE},
            {0x21, EXCLAM},
            {0x2D, HYPHEN},
            {0x2E, PERIOD},
            {0x30, DIGIT_ZERO},
            {0x3C, LESS},
            {0x3D, EQUAL},
            {0x3E, GREATER},
            {0x61, LETTER_A},
            {0x78, LETTER_X},
        };
        if (options.outlineGlyphs) {
            mapping.push_back(character_glyph{0x6F, outline_glyph_id(options, outline_glyph::RING)});
            mapping.push_back(character_glyph{0x76, outline_glyph_id(options, outline_glyph::TRIANGLE)});
        }
        if (options.overlapGlyphs) {
            mapping.push_back(character_glyph{0x2B, overlap_glyph_id(options, overlap_glyph::CROSS)});
            mapping.push_back(character_glyph{0x40, overlap_glyph_id(options, overlap_glyph::DOT_IN_RING)});
            mapping.push_back(character_glyph{0x23, overlap_glyph_id(options, overlap_glyph::CROSS_IN_RING)});
        }
        if (options.stressGlyphs) {
            mapping.push_back(character_glyph{0x24, stress_glyph_id(options, stress_glyph::ZIGZAG)});
            mapping.push_back(character_glyph{0x25, stress_glyph_id(options, stress_glyph::BOXES)});
        }
        for (u32 composite = 0; composite < options.stressComposites; ++composite) {
            mapping.push_back(character_glyph{
              static_cast<u16>(0x4E00 + composite),
              static_cast<u16>(compositeStart + composite)
            });
        }
        if (options.tildeGlyph != 0) {
            mapping.push_back(character_glyph{0x7E, options.tildeGlyph});
        }
        mapping.push_back(character_glyph{0x301, MARK});
        for (const auto &[character, glyph] : options.extraCharacters) {
            mapping.push_back(character_glyph{static_cast<u16>(character), glyph});
        }
        // Format 4 segments run in character order; the default mapping already does, so its bytes stay.
        std::stable_sort(mapping.begin(), mapping.end(), [](const character_glyph &a, const character_glyph &b) {
            return a.character < b.character;
        });
        const u32 segments = static_cast<u32>(mapping.size()) + 1;
        u32 searchPower = 1;
        u32 entrySelector = 0;
        while (searchPower * 2 <= segments) {
            searchPower *= 2;
            ++entrySelector;
        }
        const bool equalThroughArray = options.equalGlyphArrayDelta != 0;
        byte_writer cmap = {};
        (void) cmap.u16(0);             // version
        (void) cmap.u16(1);             // numTables
        (void) cmap.u16(3);             // platform: Windows
        (void) cmap.u16(1);             // encoding: Unicode BMP
        (void) cmap.u32v(12);
        (void) cmap.u16(4);             // format
        (void) cmap.u16(16 + 8 * segments + (equalThroughArray ? 2 : 0));
        (void) cmap.u16(0);             // language
        (void) cmap.u16(segments * 2);
        (void) cmap.u16(options.zeroSearchFields ? 0 : searchPower * 2);
        (void) cmap.u16(options.zeroSearchFields ? 0 : entrySelector);
        (void) cmap.u16(options.zeroSearchFields ? 0 : segments * 2 - searchPower * 2);
        for (const character_glyph &entry : mapping) {
            (void) cmap.u16(entry.character);  // endCode
        }
        (void) cmap.u16(0xFFFF);
        (void) cmap.u16(0);             // reservedPad
        for (const character_glyph &entry : mapping) {
            (void) cmap.u16(entry.character);  // startCode
        }
        (void) cmap.u16(0xFFFF);
        for (const character_glyph &entry : mapping) {
            if (equalThroughArray && entry.character == 0x3D) {
                (void) cmap.u16(options.equalGlyphArrayDelta);
                continue;
            }
            (void) cmap.u16((static_cast<u32>(entry.glyph) - entry.character) & 0xFFFFu);   // idDelta
        }
        (void) cmap.u16(1);
        for (u32 segment = 0; segment < segments; ++segment) {
            // idRangeOffset: for '=' only, from the field itself to the glyphIdArray after the last one.
            const bool viaArray = equalThroughArray && segment < mapping.size() && mapping[segment].character == 0x3D;
            (void) cmap.u16(viaArray ? (segments - segment) * 2 : 0);
        }
        if (equalThroughArray) {
            (void) cmap.u16(EQUAL);     // glyphIdArray[0]
        }

        // The tables in tag order (upper case sorts first), each at a four-byte boundary after the directory.
        std::vector<std::pair<std::string_view, std::vector<std::byte>>> tables = {};
        if (options.withGdef) {
            tables.emplace_back("GDEF", build_gdef());
        }
        if (!options.gpos.empty()) {
            tables.emplace_back("GPOS", options.gpos);
        }
        if (options.withGsub) {
            std::vector<std::byte> gsub = options.gsub;
            if (gsub.empty()) {
                gsub = build_gsub(make_standard_calt(options.calt));
            }
            tables.emplace_back("GSUB", std::move(gsub));
        }
        tables.emplace_back("cmap", cmap.take());
        if (options.cffOutlines) {
            constexpr u32 LARGEST_PREDEFINED_CHARSET = 229;
            REQUIRE_FALSE(options.outlineGlyphs);
            REQUIRE_FALSE(options.overlapGlyphs);
            REQUIRE_FALSE(options.stressGlyphs);
            REQUIRE(glyphCount <= LARGEST_PREDEFINED_CHARSET);
            std::vector<std::vector<std::byte>> outlines = {};
            for (u32 glyph = 0; glyph < glyphCount; ++glyph) {
                outlines.push_back(cff_outline(shape_of(static_cast<u16>(glyph), options)));
            }
            tables.emplace_back("CFF ", options.cffCidKeyed ? cid_table(outlines) : cff_table(outlines));
        } else {
            tables.emplace_back("glyf", glyf.take());
            tables.emplace_back("loca", loca.take());
        }
        tables.emplace_back("head", head.take());
        tables.emplace_back("hhea", hhea.take());
        tables.emplace_back("hmtx", hmtx.take());
        if (!options.kernPairs.empty()) {
            tables.emplace_back("kern", build_kern(options.kernPairs));
        }
        tables.emplace_back("maxp", maxp.take());
        if (!options.nameRecords.empty()) {
            tables.emplace_back("name", name_table(options.nameRecords));
        }
        for (const auto &[tag, data] : options.extraTables) {
            tables.emplace_back(tag, data);
        }
        std::stable_sort(tables.begin(), tables.end(), [](const auto &left, const auto &right) {
            return left.first < right.first;
        });

        byte_writer font = {};
        (void) font.u32v(options.cffOutlines ? 0x4F54544Fu : 0x00010000u);  // sfnt version: "OTTO", or TrueType
        (void) font.u16(static_cast<u32>(tables.size()));
        (void) font.u16(0);             // searchRange, entrySelector, rangeShift: unused by the readers
        (void) font.u16(0);
        (void) font.u16(0);
        std::vector<usize> offsetPatches = {};
        for (const auto &[tag, data] : tables) {
            font.tag(tag);
            (void) font.u32v(checksum(data));
            offsetPatches.push_back(font.u32v(0));
            (void) font.u32v(static_cast<u32>(data.size()));
        }
        for (usize index = 0; index < tables.size(); ++index) {
            font.align4();
            font.patch32(offsetPatches[index], font.size());
            font.bytes(tables[index].second);
        }
        font.align4();
        return font.take();
    }

    void set_glyph_box(std::vector<std::byte> &font, u16 glyph, i32 left, i32 bottom, i32 right, i32 top) {
        const auto read32 = [&font](usize offset) {
            u32 value = 0;
            for (usize index = 0; index < 4; ++index) {
                value = (value << 8) | static_cast<u32>(font[offset + index]);
            }
            return value;
        };
        const auto table_offset = [&font, &read32](std::string_view tag) {
            const usize count = (static_cast<usize>(font[4]) << 8) | static_cast<usize>(font[5]);
            for (usize index = 0; index < count; ++index) {
                const usize record = 12 + index * 16;
                if (std::string_view(reinterpret_cast<const char *>(font.data() + record), 4) == tag) {
                    return static_cast<usize>(read32(record + 8));
                }
            }
            FAIL("the ligature test font has no table ", tag);
            return usize{0};
        };
        // make_ligature_font writes long glyph locations.
        const usize header = table_offset("glyf") + read32(table_offset("loca") + static_cast<usize>(glyph) * 4);
        const std::array<i32, 4> box = {left, bottom, right, top};
        for (usize field = 0; field < box.size(); ++field) {
            const u32 value = static_cast<u32>(box[field]) & 0xFFFFu;
            font[header + 2 + field * 2] = static_cast<std::byte>(value >> 8);
            font[header + 3 + field * 2] = static_cast<std::byte>(value & 0xFFu);
        }
    }
}
