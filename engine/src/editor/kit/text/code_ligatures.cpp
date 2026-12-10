#include "editor/kit/text/code_ligatures.h"

#include "conjure/core/string_utils.h"
#include "conjure/text/byte_reader.h"

#include <algorithm>
#include <format>
#include <utility>

namespace conjure::editor::kit::text {

    using conjure::text::NO_GLYPH;
    using conjure::text::opentype_font;
    using conjure::text::opentype_tag;

    namespace {
        constexpr u32 FEATURE_CONTEXTUAL_ALTERNATES = opentype_tag("calt");

        /// <summary>
        /// The byte length of the UTF-8 sequence a lead byte starts (the text was checked to be valid UTF-8).
        /// </summary>
        [[nodiscard]] u32 sequence_length(u8 lead) noexcept {
            if (lead < 0x80) {
                return 1;
            }
            if (lead < 0xE0) {
                return 2;
            }
            if (lead < 0xF0) {
                return 3;
            }
            return 4;
        }

        [[nodiscard]] char32_t decode(std::string_view text, usize offset, u32 length) noexcept {
            const u8 lead = static_cast<u8>(text[offset]);
            if (length == 1) {
                return lead;
            }
            char32_t value = length == 2 ? (lead & 0x1Fu) : (length == 3 ? (lead & 0x0Fu) : (lead & 0x07u));
            for (u32 index = 1; index < length; ++index) {
                value = (value << 6) | (static_cast<u8>(text[offset + index]) & 0x3Fu);
            }
            return value;
        }

        /// <summary>
        /// Appends a codepoint of the Basic Multilingual Plane as UTF-8 (every codepoint shape() writes is one).
        /// </summary>
        void append_utf8(std::string &out, char32_t codepoint) {
            if (codepoint < 0x80) {
                out.push_back(static_cast<char>(codepoint));
                return;
            }
            if (codepoint < 0x800) {
                out.push_back(static_cast<char>(0xC0u | (codepoint >> 6)));
                out.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
                return;
            }
            out.push_back(static_cast<char>(0xE0u | (codepoint >> 12)));
            out.push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    code_ligatures::code_ligatures() = default;

    code_ligatures::~code_ligatures() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Building

    code_ligatures code_ligatures::build(opentype_font font) {
        code_ligatures ligatures = {};
        ligatures.mFont = std::move(font);
        const opentype_font &face = ligatures.mFont;
        const u16 glyphCount = face.glyph_count();

        // The glyphs of the baked characters. A character the font does not map draws ImGui's fallback, so it takes
        // part in no rule.
        std::vector<bool> baked(glyphCount, false);
        usize slot = 0;
        for (const character_range &range : BAKED_CHARACTERS) {
            for (char32_t character = range.first; character <= range.last; ++character) {
                const u16 glyph = face.glyph_for(character);
                ligatures.mBakedGlyphs[slot] = glyph != 0 ? glyph : NO_GLYPH;
                if (glyph != 0) {
                    baked[glyph] = true;
                }
                ++slot;
            }
        }

        core::result<glyph_substitution> rules = glyph_substitution::load(
          face.table(opentype_tag("GSUB")),
          face.table(opentype_tag("GDEF")),
          glyphCount,
          FEATURE_CONTEXTUAL_ALTERNATES
        );
        if (!rules.has_value()) {
            ligatures.mState = ligature_state::MALFORMED;
            ligatures.mProblem = rules.get_error().message();
            return ligatures;
        }
        ligatures.mRules = std::move(rules).value();
        if (ligatures.mRules.empty()) {
            ligatures.mState = ligature_state::NO_RULES;
            return ligatures;
        }

        // The closure: every glyph a replayed single substitution can turn a reachable glyph into. Chained contexts
        // only decide when a substitution happens, never what it produces. The substitutions are indexed by input
        // glyph and walked once from the baked glyphs, so a long chain costs one step per substitution, and the walk
        // stops as soon as more alternates appear than private codepoints exist.
        constexpr usize PRIVATE_CODEPOINTS = LAST_PRIVATE_CODEPOINT - FIRST_PRIVATE_CODEPOINT + 1;
        const std::vector<single_substitution> substitutions = ligatures.mRules.single_substitutions();
        std::vector<u32> firstOutput(static_cast<usize>(glyphCount) + 1, 0);
        for (const single_substitution &substitution : substitutions) {
            ++firstOutput[static_cast<usize>(substitution.input) + 1];
        }
        for (usize glyph = 0; glyph < glyphCount; ++glyph) {
            firstOutput[glyph + 1] += firstOutput[glyph];
        }
        std::vector<u16> outputs(substitutions.size(), 0);
        std::vector<u32> filled(firstOutput.begin(), firstOutput.end() - 1);
        for (const single_substitution &substitution : substitutions) {
            outputs[filled[substitution.input]++] = substitution.output;
        }
        std::vector<bool> reachable = baked;
        std::vector<u16> walk = {};
        for (u32 glyph = 0; glyph < glyphCount; ++glyph) {
            if (baked[glyph]) {
                walk.push_back(static_cast<u16>(glyph));
            }
        }
        usize unbaked = 0;
        for (usize next = 0; next < walk.size(); ++next) {
            const u16 glyph = walk[next];
            for (u32 output = firstOutput[glyph]; output < firstOutput[static_cast<usize>(glyph) + 1]; ++output) {
                const u16 alternate = outputs[output];
                if (reachable[alternate]) {
                    continue;
                }
                reachable[alternate] = true;
                walk.push_back(alternate);
                ++unbaked;
                if (unbaked > PRIVATE_CODEPOINTS) {
                    ligatures.mState = ligature_state::TOO_MANY_GLYPHS;
                    ligatures.mProblem = std::format(
                      "its contextual alternates need more glyphs than the {} private codepoints the kit bakes them "
                      "under",
                      PRIVATE_CODEPOINTS
                    );
                    return ligatures;
                }
            }
        }

        // The advance check: a substitution that changed a glyph's width would move every cell after it.
        for (const single_substitution &substitution : substitutions) {
            if (!reachable[substitution.input]) {
                continue;
            }
            const u16 before = face.advance(substitution.input);
            const u16 after = face.advance(substitution.output);
            if (before != after) {
                ligatures.mState = ligature_state::ADVANCE_MISMATCH;
                ligatures.mProblem = std::format(
                  "its contextual alternates do not keep the cell width (glyph {} is {} units wide, its "
                  "alternate {} is {})",
                  substitution.input,
                  before,
                  substitution.output,
                  after
                );
                return ligatures;
            }
        }

        // A private codepoint for every reachable glyph that no baked character draws (the walk kept them to the
        // private codepoints there are).
        std::vector<alternate_glyph> alternates = {};
        alternates.reserve(unbaked);
        for (u32 glyph = 0; glyph < glyphCount; ++glyph) {
            if (reachable[glyph] && !baked[glyph]) {
                const char32_t codepoint = FIRST_PRIVATE_CODEPOINT + static_cast<char32_t>(alternates.size());
                alternates.push_back(alternate_glyph{static_cast<u16>(glyph), codepoint});
            }
        }

        // What draws each glyph: the first baked character that maps to it, or its private codepoint.
        ligatures.mGlyphCodepoints.assign(glyphCount, 0);
        slot = 0;
        for (const character_range &range : BAKED_CHARACTERS) {
            for (char32_t character = range.first; character <= range.last; ++character) {
                const u16 glyph = ligatures.mBakedGlyphs[slot];
                if (glyph != NO_GLYPH && ligatures.mGlyphCodepoints[glyph] == 0) {
                    ligatures.mGlyphCodepoints[glyph] = character;
                }
                ++slot;
            }
        }
        for (const alternate_glyph &alternate : alternates) {
            ligatures.mGlyphCodepoints[alternate.glyph] = alternate.codepoint;
        }
        ligatures.mAlternates = std::move(alternates);
        ligatures.mState = ligature_state::ACTIVE;
        return ligatures;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Shaping

    u16 code_ligatures::glyph_of(char32_t character) const noexcept {
        const usize slot = baked_character_slot(character);
        return slot < BAKED_CHARACTER_COUNT ? mBakedGlyphs[slot] : NO_GLYPH;
    }

    bool code_ligatures::masked(char32_t character) const noexcept {
        return character >= FIRST_PRIVATE_CODEPOINT && character - FIRST_PRIVATE_CODEPOINT < mAlternates.size();
    }

    bool code_ligatures::shape(std::string_view text, std::string &out, shape_scratch &scratch) const {
        if (!active() || text.empty() || !core::str::is_valid_utf8(text)) {
            return false;
        }
        scratch.glyphs.clear();
        scratch.cellStarts.clear();
        bool privateCharacters = false;
        usize offset = 0;
        while (offset < text.size()) {
            const u32 length = sequence_length(static_cast<u8>(text[offset]));
            const char32_t character = decode(text, offset, length);
            privateCharacters = privateCharacters || masked(character);
            scratch.cellStarts.push_back(static_cast<u32>(offset));
            scratch.glyphs.push_back(glyph_of(character));
            offset += length;
        }
        scratch.cellStarts.push_back(static_cast<u32>(text.size()));
        scratch.original.assign(scratch.glyphs.begin(), scratch.glyphs.end());

        // A run the rules need more work for than a run may take (a hostile table) keeps its glyphs: a part replayed
        // run could hold a spacer without the ligature glyph that draws over it.
        if (!mRules.apply(scratch.glyphs)) {
            scratch.glyphs.assign(scratch.original.begin(), scratch.original.end());
        }
        if (!privateCharacters && scratch.glyphs == scratch.original) {
            return false;
        }

        out.clear();
        for (usize cell = 0; cell < scratch.glyphs.size(); ++cell) {
            const usize start = scratch.cellStarts[cell];
            const u32 length = scratch.cellStarts[cell + 1] - scratch.cellStarts[cell];
            if (masked(decode(text, start, length))) {
                append_utf8(out, REPLACEMENT_CHARACTER);
                continue;
            }
            const u16 glyph = scratch.glyphs[cell];
            const char32_t codepoint = glyph != scratch.original[cell] && glyph < mGlyphCodepoints.size()
              ? mGlyphCodepoints[glyph]
              : 0;
            if (codepoint == 0) {
                out.append(text.substr(start, length));
                continue;
            }
            append_utf8(out, codepoint);
        }
        return true;
    }
}
