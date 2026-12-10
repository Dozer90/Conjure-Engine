#pragma once

#include "editor/kit/text/baked_characters.h"
#include "editor/kit/text/glyph_substitution.h"

#include "conjure/core/types.h"
#include "conjure/text/opentype_font.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Fira Code's ligatures replayed for ImGui (docs/design/04b_editor_widget_kit.md 3.16.2). ImGui 1.91.9b draws one glyph
// per character from the font's character map and has no shaping; Fira Code builds its ligatures from contextual
// alternates that keep every character one cell wide. So the kit maps a text's characters to glyphs through the
// character map, replays the font's calt feature over them (glyph_substitution), and draws one codepoint per cell:
// the character itself, or the private-use codepoint (from U+E000) under which the alternate glyph the rules chose
// for that cell is baked. Carets, selections, columns and measurement never change.
//
// build() decides once per font whether that is safe:
// - the alternates the kit bakes are the closure of the replayed single substitutions over the glyphs of the baked
//   characters (an alternate reachable only from characters the kit does not bake is never baked), found by one walk
//   over the substitutions indexed by input glyph that stops once more alternates appear than private codepoints;
// - every substitution in that closure must keep its input glyph's advance (the advance check); a font where one does
//   not (any proportional font named as the code font) gets no ligatures, while the bundled Fira Code and JetBrains
//   Mono 2.304 keep every advance and shape;
// - a damaged GSUB or GDEF table gets none either; lookups outside the replayed subset are skipped, the rest apply.
// shape() then needs no allocation once its scratch buffers have grown. A run the rules need more work for than
// glyph_substitution allows a run draws plainly, and in valid UTF-8 a private-use character of the text that an
// alternate is baked under becomes U+FFFD, so the role font never shows an alternate the text did not ask for (ImGui
// draws its fallback glyph instead, as for any character the font lacks). shape() leaves text that is not valid UTF-8
// alone: ImGui decodes such text its own way, so the caller masks it with ImGui's decoder (typography::cells, through
// masked()). Private to conjure_editor_kit; ImGui-free, so tests drive it without a frame.

namespace conjure::editor::kit::text {

    /// <summary>
    /// The private-use codepoints the alternates are baked under (the Basic Multilingual Plane's private use area,
    /// which ImGui's 16-bit characters reach).
    /// </summary>
    inline constexpr char32_t FIRST_PRIVATE_CODEPOINT = 0xE000;
    inline constexpr char32_t LAST_PRIVATE_CODEPOINT = 0xF8FF;

    /// <summary>
    /// What shape() writes for a private-use character of the text that an alternate is baked under: U+FFFD, which
    /// the role fonts do not bake, so ImGui draws its fallback glyph as for any character a font lacks.
    /// </summary>
    inline constexpr char32_t REPLACEMENT_CHARACTER = 0xFFFD;

    /// <summary>
    /// Whether a font's ligatures replay, and why not.
    /// </summary>
    enum class ligature_state : u8 {
        ACTIVE = 0,         // the rules replay
        NO_RULES,           // no calt feature, or nothing in it the kit replays
        MALFORMED,          // the GSUB or GDEF table failed a check (one WARN)
        ADVANCE_MISMATCH,   // a substitution changes a glyph's advance (one WARN)
        TOO_MANY_GLYPHS     // the alternates do not fit the private use area (one WARN)
    };

    /// <summary>
    /// An alternate glyph and the private codepoint it is baked under.
    /// </summary>
    struct alternate_glyph {
        u16 glyph = 0;
        char32_t codepoint = 0;

        [[nodiscard]] bool operator==(const alternate_glyph &) const = default;
    };

    /// <summary>
    /// Buffers shape() reuses between calls, so steady frames allocate nothing.
    /// </summary>
    struct shape_scratch {
        std::vector<u16> glyphs = {};
        std::vector<u16> original = {};
        std::vector<u32> cellStarts = {};    // byte offset of each character in the text, and one past the end
    };

    /// <summary>
    /// The ligature rules of one font, ready to shape text. Movable, not copyable.
    /// </summary>
    class code_ligatures {
        private:
            conjure::text::opentype_font mFont = {};
            glyph_substitution mRules = {};
            std::array<u16, BAKED_CHARACTER_COUNT> mBakedGlyphs = {};     // NO_GLYPH for an unmapped character
            std::vector<char32_t> mGlyphCodepoints = {};                    // per glyph: what draws it, 0 for nothing
            std::vector<alternate_glyph> mAlternates = {};                  // ascending glyph ids
            std::string mProblem = {};
            ligature_state mState = ligature_state::NO_RULES;

        public:
            code_ligatures();
            ~code_ligatures();

            code_ligatures(const code_ligatures &) = delete;
            code_ligatures &operator=(const code_ligatures &) = delete;

            code_ligatures(code_ligatures &&) noexcept = default;
            code_ligatures &operator=(code_ligatures &&) noexcept = default;

        public:
            /// <summary>
            /// Reads a font's calt feature and decides (see the header comment) whether its ligatures replay. Never
            /// fails: state() and problem() say what was found.
            /// </summary>
            [[nodiscard]] static code_ligatures build(conjure::text::opentype_font font);

            [[nodiscard]] ligature_state state() const noexcept {
                return mState;
            }

            [[nodiscard]] bool active() const noexcept {
                return mState == ligature_state::ACTIVE;
            }

            /// <summary>
            /// For MALFORMED, ADVANCE_MISMATCH and TOO_MANY_GLYPHS, a sentence saying what is wrong ("its GSUB lookup
            /// 12 lies outside the table"); empty otherwise.
            /// </summary>
            [[nodiscard]] const std::string &problem() const noexcept {
                return mProblem;
            }

            /// <summary>
            /// The lookups the feature reaches that are not replayed (their glyphs stay as they were).
            /// </summary>
            [[nodiscard]] std::span<const skipped_lookup> skipped() const noexcept {
                return mRules.skipped();
            }

            /// <summary>
            /// The alternate glyphs to bake, each with its private codepoint (empty unless active()).
            /// </summary>
            [[nodiscard]] std::span<const alternate_glyph> alternates() const noexcept {
                return mAlternates;
            }

            [[nodiscard]] const conjure::text::opentype_font &font() const noexcept {
                return mFont;
            }

            [[nodiscard]] const glyph_substitution &rules() const noexcept {
                return mRules;
            }

            /// <summary>
            /// The glyph the font draws a baked character with; NO_GLYPH for a character outside BAKED_CHARACTERS or
            /// one the font does not map.
            /// </summary>
            [[nodiscard]] u16 glyph_of(char32_t character) const noexcept;

            /// <summary>
            /// True when 'character' is one of the private codepoints the alternates are baked under (only while
            /// active(): there are none otherwise).
            /// </summary>
            [[nodiscard]] bool masked(char32_t character) const noexcept;

            /// <summary>
            /// When active() and 'text' is valid UTF-8 whose cells the rules change, or that holds a masked()
            /// character, writes the cells to 'out' (one codepoint per character of 'text', UTF-8: unchanged
            /// characters keep their bytes, masked ones become REPLACEMENT_CHARACTER) and returns true. A run that
            /// needs more replay work than glyph_substitution allows keeps its glyphs. Returns false and leaves 'out'
            /// alone otherwise: valid UTF-8 then draws as it is, and text that is not valid UTF-8 may still hold
            /// masked() characters as ImGui decodes it, which the caller masks.
            /// </summary>
            [[nodiscard]] bool shape(std::string_view text, std::string &out, shape_scratch &scratch) const;
    };
}
