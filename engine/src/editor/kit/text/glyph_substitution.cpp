#include "editor/kit/text/glyph_substitution.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/opentype_font.h"

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::kit::text {

    using conjure::text::in_range;
    using conjure::text::NO_GLYPH;
    using conjure::text::opentype_tag;
    using conjure::text::read_u16;
    using conjure::text::read_u32;

    /// <summary>
    /// What load() keeps track of while it checks the lookups the feature reaches.
    /// </summary>
    struct gsub_check_state {
        std::vector<u16> pending = {};      // lookups still to check
        std::vector<bool> queued = {};      // per lookup: checked or in 'pending', so each is checked once
        std::vector<u16> called = {};       // the lookups the records of the lookup being checked call, each once
        std::vector<u32> calledMark = {};   // per lookup: the 'mark' of the last check that put it in 'called'
        u32 mark = 0;                       // one more for each lookup checked
        u64 work = 0;                       // spent so far, at most MAX_LOAD_WORK
    };

    /// <summary>
    /// The work one apply() call may still spend.
    /// </summary>
    struct replay_work {
        u64 remaining = 0;
        bool exhausted = false;     // a unit was asked for after the last one went: the run is abandoned

        /// <summary>
        /// Takes one unit; false, and exhausted from then on, when none is left.
        /// </summary>
        [[nodiscard]] bool spend() noexcept {
            if (remaining == 0) {
                exhausted = true;
                return false;
            }
            --remaining;
            return true;
        }
    };

    namespace {
        constexpr u32 SCRIPT_DEFAULT = opentype_tag("DFLT");
        constexpr u32 SCRIPT_LATIN = opentype_tag("latn");

        constexpr u16 FLAG_IGNORE_BASE_GLYPHS = 0x0002;
        constexpr u16 FLAG_IGNORE_LIGATURES = 0x0004;
        constexpr u16 FLAG_IGNORE_MARKS = 0x0008;
        constexpr u16 FLAG_USE_MARK_FILTERING_SET = 0x0010;
        constexpr u16 FLAG_MARK_ATTACHMENT_TYPE = 0xFF00;
        constexpr u16 FLAG_IGNORE_ANY = FLAG_IGNORE_BASE_GLYPHS | FLAG_IGNORE_LIGATURES | FLAG_IGNORE_MARKS;

        // GDEF glyph classes.
        constexpr u16 GLYPH_CLASS_BASE = 1;
        constexpr u16 GLYPH_CLASS_LIGATURE = 2;
        constexpr u16 GLYPH_CLASS_MARK = 3;

        // A chained format 2 subtable without a class definition for a sequence: every glyph is class 0.
        constexpr u64 NO_CLASSES = ~u64{0};
        constexpr usize NO_POSITION = ~usize{0};

        using byte_view = std::span<const std::byte>;

        [[nodiscard]] core::error malformed(std::string reason) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(reason));
        }

        constexpr std::string_view BAD_COVERAGE = "has a coverage table that is damaged or of an unknown format";

        [[nodiscard]] core::error malformed_lookup(u16 lookup, std::string_view what) {
            return malformed(std::format("its GSUB lookup {} {}", lookup, what));
        }

        /*-------------------------------------------------------------------*/
        // Coverage tables and class definitions

        /// <summary>
        /// True when a coverage table fits and is sorted as OpenType requires (glyphs ascending, ranges ascending and
        /// apart), which the binary searches rely on and which bounds every coverage table to 65536 glyphs.
        /// </summary>
        [[nodiscard]] bool coverage_fits(byte_view table, u64 coverage) noexcept {
            const u16 format = read_u16(table, coverage);
            const u64 count = read_u16(table, coverage + 2);
            if (format == 1) {
                if (!in_range(table, coverage, 4 + count * 2)) {
                    return false;
                }
                for (u64 entry = 1; entry < count; ++entry) {
                    if (read_u16(table, coverage + 4 + entry * 2) <= read_u16(table, coverage + 2 + entry * 2)) {
                        return false;
                    }
                }
                return true;
            }
            if (format != 2 || !in_range(table, coverage, 4 + count * 6)) {
                return false;
            }
            i64 previousLast = -1;
            for (u64 entry = 0; entry < count; ++entry) {
                const u64 range = coverage + 4 + entry * 6;
                const i64 first = read_u16(table, range);
                const i64 last = read_u16(table, range + 2);
                if (first > last || first <= previousLast) {
                    return false;
                }
                previousLast = last;
            }
            return true;
        }

        /// <summary>
        /// How many glyphs below 'glyphCount' a checked coverage table lists.
        /// </summary>
        [[nodiscard]] u64 coverage_size(byte_view table, u64 coverage, u16 glyphCount) noexcept {
            const u16 format = read_u16(table, coverage);
            const u64 count = read_u16(table, coverage + 2);
            if (format == 1) {
                return count;
            }
            u64 size = 0;
            for (u64 entry = 0; entry < count; ++entry) {
                const u64 range = coverage + 4 + entry * 6;
                const u64 first = read_u16(table, range);
                const u64 last = read_u16(table, range + 2);
                if (first < glyphCount) {
                    size += std::min<u64>(last, glyphCount - 1u) - first + 1;
                }
            }
            return size;
        }

        [[nodiscard]] bool class_definition_fits(byte_view table, u64 definition) noexcept {
            const u16 format = read_u16(table, definition);
            if (format == 1) {
                return in_range(table, definition, 6 + static_cast<u64>(read_u16(table, definition + 4)) * 2);
            }
            if (format != 2) {
                return false;
            }
            const u64 count = read_u16(table, definition + 2);
            if (!in_range(table, definition, 4 + count * 6)) {
                return false;
            }
            for (u64 entry = 0; entry < count; ++entry) {
                const u64 range = definition + 4 + entry * 6;
                if (read_u16(table, range) > read_u16(table, range + 2)) {
                    return false;
                }
            }
            return true;
        }

        /// <summary>
        /// Calls visitor(glyph, coverageIndex) for every glyph below 'glyphCount' a coverage table lists (glyph ids
        /// the font does not have can never occur in a run).
        /// </summary>
        template <typename Visitor>
        void for_each_covered(byte_view table, u64 coverage, u16 glyphCount, Visitor &&visitor) {
            const u16 format = read_u16(table, coverage);
            const u64 count = read_u16(table, coverage + 2);
            if (format == 1) {
                for (u64 entry = 0; entry < count; ++entry) {
                    const u16 glyph = read_u16(table, coverage + 4 + entry * 2);
                    if (glyph < glyphCount) {
                        visitor(glyph, static_cast<u32>(entry));
                    }
                }
                return;
            }
            if (format != 2 || glyphCount == 0) {
                return;
            }
            for (u64 entry = 0; entry < count; ++entry) {
                const u64 range = coverage + 4 + entry * 6;
                const u32 first = read_u16(table, range);
                const u32 last = std::min<u32>(read_u16(table, range + 2), static_cast<u32>(glyphCount) - 1u);
                const u32 firstIndex = read_u16(table, range + 4);
                for (u32 glyph = first; glyph <= last; ++glyph) {
                    visitor(static_cast<u16>(glyph), firstIndex + (glyph - first));
                }
            }
        }

        /// <summary>
        /// The coverage index of a glyph (a binary search: OpenType keeps coverage sorted), -1 when not covered.
        /// </summary>
        [[nodiscard]] i32 find_coverage_index(byte_view table, u64 coverage, u16 glyph) noexcept {
            const u16 format = read_u16(table, coverage);
            u64 low = 0;
            u64 high = read_u16(table, coverage + 2);
            if (format == 1) {
                while (low < high) {
                    const u64 middle = low + (high - low) / 2;
                    const u16 value = read_u16(table, coverage + 4 + middle * 2);
                    if (glyph < value) {
                        high = middle;
                    } else if (glyph > value) {
                        low = middle + 1;
                    } else {
                        return static_cast<i32>(middle);
                    }
                }
                return -1;
            }
            if (format != 2) {
                return -1;
            }
            while (low < high) {
                const u64 middle = low + (high - low) / 2;
                const u64 range = coverage + 4 + middle * 6;
                const u16 first = read_u16(table, range);
                if (glyph < first) {
                    high = middle;
                } else if (glyph > read_u16(table, range + 2)) {
                    low = middle + 1;
                } else {
                    return static_cast<i32>(read_u16(table, range + 4)) + (glyph - first);
                }
            }
            return -1;
        }

        /// <summary>
        /// The class a class definition gives a glyph; 0 for a glyph it does not list (OpenType's class 0).
        /// </summary>
        [[nodiscard]] u16 class_of(byte_view table, u64 definition, u16 glyph) noexcept {
            if (definition == NO_CLASSES) {
                return 0;
            }
            const u16 format = read_u16(table, definition);
            if (format == 1) {
                const u16 first = read_u16(table, definition + 2);
                const u16 count = read_u16(table, definition + 4);
                if (glyph < first || glyph - first >= count) {
                    return 0;
                }
                return read_u16(table, definition + 6 + static_cast<u64>(glyph - first) * 2);
            }
            if (format != 2) {
                return 0;
            }
            u64 low = 0;
            u64 high = read_u16(table, definition + 2);
            while (low < high) {
                const u64 middle = low + (high - low) / 2;
                const u64 range = definition + 4 + middle * 6;
                if (glyph < read_u16(table, range)) {
                    high = middle;
                } else if (glyph > read_u16(table, range + 2)) {
                    low = middle + 1;
                } else {
                    return read_u16(table, range + 4);
                }
            }
            return 0;
        }

        /*-------------------------------------------------------------------*/
        // Chained rules

        /// <summary>
        /// Where the parts of one chained rule lie (offsets from the start of the GSUB table).
        /// </summary>
        struct chain_rule {
            u64 start = 0;
            u64 end = 0;                // one past its last byte
            u16 backtrackCount = 0;
            u64 backtrack = 0;          // closest glyph first, as the specification stores it
            u16 inputCount = 0;         // the whole input sequence, its first glyph included
            u64 input = 0;              // formats 1 and 2: the entry of position 1; format 3: of position 0
            u16 lookaheadCount = 0;
            u64 lookahead = 0;
            u16 recordCount = 0;
            u64 records = 0;
        };

        /// <summary>
        /// A rule of a chained format 1 or 2 rule set: glyph ids or class values, the first input glyph left out (it
        /// is the one the coverage or the rule set chose).
        /// </summary>
        [[nodiscard]] chain_rule rule_of_formats_1_and_2(byte_view table, u64 rule) noexcept {
            chain_rule parts = {};
            parts.start = rule;
            parts.backtrackCount = read_u16(table, rule);
            parts.backtrack = rule + 2;
            const u64 inputCountOffset = parts.backtrack + static_cast<u64>(parts.backtrackCount) * 2;
            parts.inputCount = read_u16(table, inputCountOffset);
            parts.input = inputCountOffset + 2;
            const u64 inputEntries = parts.inputCount > 0 ? parts.inputCount - 1u : 0u;
            const u64 lookaheadCountOffset = parts.input + inputEntries * 2;
            parts.lookaheadCount = read_u16(table, lookaheadCountOffset);
            parts.lookahead = lookaheadCountOffset + 2;
            const u64 recordCountOffset = parts.lookahead + static_cast<u64>(parts.lookaheadCount) * 2;
            parts.recordCount = read_u16(table, recordCountOffset);
            parts.records = recordCountOffset + 2;
            parts.end = parts.records + static_cast<u64>(parts.recordCount) * 4;
            return parts;
        }

        /// <summary>
        /// The rule of a chained format 3 subtable: one coverage offset per position, the first input included.
        /// </summary>
        [[nodiscard]] chain_rule rule_of_format_3(byte_view table, u64 subtable) noexcept {
            chain_rule parts = {};
            parts.start = subtable;
            parts.backtrackCount = read_u16(table, subtable + 2);
            parts.backtrack = subtable + 4;
            const u64 inputCountOffset = parts.backtrack + static_cast<u64>(parts.backtrackCount) * 2;
            parts.inputCount = read_u16(table, inputCountOffset);
            parts.input = inputCountOffset + 2;
            const u64 lookaheadCountOffset = parts.input + static_cast<u64>(parts.inputCount) * 2;
            parts.lookaheadCount = read_u16(table, lookaheadCountOffset);
            parts.lookahead = lookaheadCountOffset + 2;
            const u64 recordCountOffset = parts.lookahead + static_cast<u64>(parts.lookaheadCount) * 2;
            parts.recordCount = read_u16(table, recordCountOffset);
            parts.records = recordCountOffset + 2;
            parts.end = parts.records + static_cast<u64>(parts.recordCount) * 4;
            return parts;
        }

        /*-------------------------------------------------------------------*/
        // The work load() spends

        /// <summary>
        /// Spends 'units' of load work before the walk they pay for; INVALID_ARGUMENT once the table needs more than
        /// MAX_LOAD_WORK.
        /// </summary>
        [[nodiscard]] core::result<void> spend(gsub_check_state &state, u64 units) {
            if (units > MAX_LOAD_WORK - state.work) {
                state.work = MAX_LOAD_WORK;
                return malformed("its GSUB table needs more checking than the kit spends on a font");
            }
            state.work += units;
            return core::result<void>::success();
        }

        /// <summary>
        /// Checks a coverage table (fits and sorted), paying for its entries first.
        /// </summary>
        [[nodiscard]] core::result<void> check_coverage(
          byte_view table,
          u64 coverage,
          u16 lookup,
          gsub_check_state &state
        ) {
            CONJURE_TRY(spend(state, 1 + static_cast<u64>(read_u16(table, coverage + 2))));
            if (!coverage_fits(table, coverage)) {
                return malformed_lookup(lookup, BAD_COVERAGE);
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Pays for walking a checked coverage table: its entries, then every glyph below 'glyphCount' it lists.
        /// </summary>
        [[nodiscard]] core::result<void> spend_walk(
          byte_view table,
          u64 coverage,
          u16 glyphCount,
          gsub_check_state &state
        ) {
            CONJURE_TRY(spend(state, 1 + static_cast<u64>(read_u16(table, coverage + 2))));
            return spend(state, coverage_size(table, coverage, glyphCount));
        }

        /// <summary>
        /// Checks a class definition, paying for its ranges first.
        /// </summary>
        [[nodiscard]] core::result<void> check_class_definition(
          byte_view table,
          u64 definition,
          u16 lookup,
          gsub_check_state &state
        ) {
            const u64 ranges = read_u16(table, definition) == 2 ? read_u16(table, definition + 2) : 0;
            CONJURE_TRY(spend(state, 1 + ranges));
            if (!class_definition_fits(table, definition)) {
                return malformed_lookup(lookup, "has a class definition that is damaged or of an unknown format");
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Notes a lookup the records of the lookup being checked call, once however many records call it.
        /// </summary>
        void note_call(gsub_check_state &state, u16 lookup) {
            if (state.calledMark[lookup] == state.mark) {
                return;
            }
            state.calledMark[lookup] = state.mark;
            state.called.push_back(lookup);
        }

        /// <summary>
        /// Checks that a rule fits, has an input, and that its records name input positions and lookups that exist;
        /// notes the lookups its records call. For format 3 every coverage table it names is checked too. Pays for
        /// the rule's sequences and records first.
        /// </summary>
        [[nodiscard]] core::result<void> check_rule(
          byte_view table,
          const chain_rule &rule,
          u16 lookup,
          u16 lookupCount,
          u64 coverageBase,
          bool coverages,
          gsub_check_state &state
        ) {
            // Without an input the rest of the rule cannot be located, so that comes first.
            if (rule.inputCount == 0) {
                return malformed_lookup(lookup, "has a chained rule without input");
            }
            if (rule.end < rule.start || !in_range(table, rule.start, rule.end - rule.start)) {
                return malformed_lookup(lookup, "has a chained rule that lies outside the table");
            }
            const u64 entries = static_cast<u64>(rule.backtrackCount) + rule.inputCount + rule.lookaheadCount +
              rule.recordCount;
            CONJURE_TRY(spend(state, 1 + entries));
            if (coverages) {
                const std::array<std::pair<u64, u16>, 3> sequences = {
                    std::pair<u64, u16>{rule.backtrack, rule.backtrackCount},
                    std::pair<u64, u16>{rule.input, rule.inputCount},
                    std::pair<u64, u16>{rule.lookahead, rule.lookaheadCount},
                };
                for (const auto &[first, count] : sequences) {
                    for (u64 entry = 0; entry < count; ++entry) {
                        const u64 coverage = coverageBase + read_u16(table, first + entry * 2);
                        CONJURE_TRY(check_coverage(table, coverage, lookup, state));
                    }
                }
            }
            for (u64 record = 0; record < rule.recordCount; ++record) {
                const u16 sequenceIndex = read_u16(table, rule.records + record * 4);
                const u16 calledLookup = read_u16(table, rule.records + record * 4 + 2);
                if (sequenceIndex >= rule.inputCount) {
                    return malformed_lookup(lookup, "has a lookup record past the end of its rule's input");
                }
                if (calledLookup >= lookupCount) {
                    return malformed_lookup(lookup, "has a lookup record naming a lookup the table does not have");
                }
                note_call(state, calledLookup);
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// How the entries of a rule's sequences are compared with glyphs.
        /// </summary>
        enum class sequence_kind : u8 {
            GLYPH_IDS = 0,      // chained format 1
            CLASS_VALUES,       // chained format 2
            COVERAGES           // chained format 3
        };

        struct sequence_context {
            sequence_kind kind = sequence_kind::GLYPH_IDS;
            u64 subtable = 0;                   // coverage offsets are relative to it
            u64 backtrackClasses = NO_CLASSES;
            u64 inputClasses = NO_CLASSES;
            u64 lookaheadClasses = NO_CLASSES;
        };

        [[nodiscard]] bool entry_matches(
          byte_view table,
          const sequence_context &context,
          u64 classes,
          u64 entry,
          u16 glyph
        ) noexcept {
            if (glyph == NO_GLYPH) {
                return false;
            }
            switch (context.kind) {
                case sequence_kind::GLYPH_IDS:
                    return read_u16(table, entry) == glyph;
                case sequence_kind::CLASS_VALUES:
                    return class_of(table, classes, glyph) == read_u16(table, entry);
                case sequence_kind::COVERAGES:
                    return find_coverage_index(table, context.subtable + read_u16(table, entry), glyph) >= 0;
            }
            return false;
        }

        /// <summary>
        /// Which glyphs a lookup's flags skip while matching a context. Every glyph it looks at costs a unit of
        /// replay work; when the work runs out it finds nothing.
        /// </summary>
        struct glyph_filter {
            byte_view glyphClasses = {};
            u16 flag = 0;

            [[nodiscard]] bool skips(u16 glyph) const noexcept {
                if ((flag & FLAG_IGNORE_ANY) == 0 || glyphClasses.empty()) {
                    return false;
                }
                const u16 glyphClass = class_of(glyphClasses, 0, glyph);
                return ((flag & FLAG_IGNORE_BASE_GLYPHS) != 0 && glyphClass == GLYPH_CLASS_BASE) ||
                  ((flag & FLAG_IGNORE_LIGATURES) != 0 && glyphClass == GLYPH_CLASS_LIGATURE) ||
                  ((flag & FLAG_IGNORE_MARKS) != 0 && glyphClass == GLYPH_CLASS_MARK);
            }

            [[nodiscard]] usize next(std::span<const u16> glyphs, usize from, replay_work &work) const noexcept {
                for (usize candidate = from + 1; candidate < glyphs.size(); ++candidate) {
                    if (!work.spend()) {
                        return NO_POSITION;
                    }
                    if (!skips(glyphs[candidate])) {
                        return candidate;
                    }
                }
                return NO_POSITION;
            }

            [[nodiscard]] usize previous(std::span<const u16> glyphs, usize from, replay_work &work) const noexcept {
                for (usize candidate = from; candidate > 0; --candidate) {
                    if (!work.spend()) {
                        return NO_POSITION;
                    }
                    if (!skips(glyphs[candidate - 1])) {
                        return candidate - 1;
                    }
                }
                return NO_POSITION;
            }
        };

        /// <summary>
        /// Matches a rule at 'position' (whose first input glyph the caller already matched): the rest of the input,
        /// the look-ahead, then the backtrack, skipping the glyphs the filter skips. On a match, 'positions' holds the
        /// run position of every input glyph.
        /// </summary>
        [[nodiscard]] bool match_rule(
          byte_view table,
          const sequence_context &context,
          const chain_rule &rule,
          const glyph_filter &filter,
          std::span<const u16> glyphs,
          usize position,
          std::array<usize, MAX_RULE_INPUT> &positions,
          replay_work &work
        ) noexcept {
            if (rule.inputCount == 0 || rule.inputCount > MAX_RULE_INPUT) {
                return false;
            }
            // Formats 1 and 2 store input positions 1 onwards; format 3 stores position 0 too.
            const u64 secondInput = context.kind == sequence_kind::COVERAGES ? rule.input + 2 : rule.input;
            positions[0] = position;
            usize cursor = position;
            for (u16 slot = 1; slot < rule.inputCount; ++slot) {
                cursor = filter.next(glyphs, cursor, work);
                const u64 entry = secondInput + static_cast<u64>(slot - 1u) * 2;
                if (cursor == NO_POSITION ||
                    !entry_matches(table, context, context.inputClasses, entry, glyphs[cursor])) {
                    return false;
                }
                positions[slot] = cursor;
            }
            for (u16 slot = 0; slot < rule.lookaheadCount; ++slot) {
                cursor = filter.next(glyphs, cursor, work);
                const u64 entry = rule.lookahead + static_cast<u64>(slot) * 2;
                if (cursor == NO_POSITION ||
                    !entry_matches(table, context, context.lookaheadClasses, entry, glyphs[cursor])) {
                    return false;
                }
            }
            cursor = position;
            for (u16 slot = 0; slot < rule.backtrackCount; ++slot) {
                cursor = filter.previous(glyphs, cursor, work);
                const u64 entry = rule.backtrack + static_cast<u64>(slot) * 2;
                if (cursor == NO_POSITION ||
                    !entry_matches(table, context, context.backtrackClasses, entry, glyphs[cursor])) {
                    return false;
                }
            }
            return true;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    glyph_substitution::glyph_substitution() = default;

    glyph_substitution::~glyph_substitution() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Loading

    core::result<glyph_substitution> glyph_substitution::load(
      std::span<const std::byte> gsub,
      std::span<const std::byte> gdef,
      u16 glyphCount,
      u32 feature
    ) {
        glyph_substitution substitution = {};
        substitution.mGlyphCount = glyphCount;
        if (gsub.empty()) {
            return substitution;
        }
        if (glyphCount == 0) {
            return malformed("it has no glyphs to substitute");
        }
        substitution.mTable.assign(gsub.begin(), gsub.end());
        const byte_view table = substitution.mTable;
        if (!in_range(table, 0, 10) || read_u16(table, 0) != 1) {
            return malformed("its GSUB table is cut short or of an unknown version");
        }
        const u64 scriptList = read_u16(table, 4);
        const u64 featureList = read_u16(table, 6);
        const u64 lookupList = read_u16(table, 8);
        const u64 scriptCount = read_u16(table, scriptList);
        const u64 featureCount = read_u16(table, featureList);
        const u64 lookupCount = read_u16(table, lookupList);
        if (!in_range(table, scriptList, 2 + scriptCount * 6) || !in_range(table, featureList, 2 + featureCount * 6) ||
            !in_range(table, lookupList, 2 + lookupCount * 2)) {
            return malformed("its GSUB script, feature or lookup list lies outside the table");
        }
        substitution.mLookupList = static_cast<u32>(lookupList);
        substitution.mLookups.resize(lookupCount);

        // The default language system of DFLT, else of latn; a font with neither has no feature to replay.
        u64 languageSystem = 0;
        for (const u32 wanted : {SCRIPT_DEFAULT, SCRIPT_LATIN}) {
            for (u64 record = 0; record < scriptCount && languageSystem == 0; ++record) {
                const u64 recordOffset = scriptList + 2 + record * 6;
                if (read_u32(table, recordOffset) != wanted) {
                    continue;
                }
                const u64 script = scriptList + read_u16(table, recordOffset + 4);
                if (!in_range(table, script, 4)) {
                    return malformed("its GSUB script table lies outside the table");
                }
                const u16 defaultLanguage = read_u16(table, script);
                if (defaultLanguage != 0) {
                    languageSystem = script + defaultLanguage;
                }
            }
            if (languageSystem != 0) {
                break;
            }
        }
        if (languageSystem == 0) {
            return substitution;
        }
        const u64 featureIndexCount = read_u16(table, languageSystem + 4);
        if (!in_range(table, languageSystem, 6 + featureIndexCount * 2)) {
            return malformed("its GSUB language system lies outside the table");
        }

        // The specification applies a feature's lookups in lookup-list order, each once. A feature named twice, or a
        // lookup listed twice, adds nothing, and is not walked or kept twice.
        gsub_check_state state = {};
        std::vector<bool> featureSeen(featureCount, false);
        std::vector<bool> lookupListed(lookupCount, false);
        std::vector<u16> lookups = {};
        for (u64 slot = 0; slot < featureIndexCount; ++slot) {
            const u64 featureIndex = read_u16(table, languageSystem + 6 + slot * 2);
            if (featureIndex >= featureCount) {
                return malformed("its GSUB language system names a feature the table does not have");
            }
            if (featureSeen[featureIndex]) {
                continue;
            }
            featureSeen[featureIndex] = true;
            const u64 record = featureList + 2 + featureIndex * 6;
            if (read_u32(table, record) != feature) {
                continue;
            }
            const u64 featureTable = featureList + read_u16(table, record + 4);
            const u64 lookupIndexCount = read_u16(table, featureTable + 2);
            if (!in_range(table, featureTable, 4 + lookupIndexCount * 2)) {
                return malformed("its GSUB feature table lies outside the table");
            }
            CONJURE_TRY(spend(state, 1 + lookupIndexCount));
            for (u64 entry = 0; entry < lookupIndexCount; ++entry) {
                const u16 lookup = read_u16(table, featureTable + 4 + entry * 2);
                if (lookup >= lookupCount) {
                    return malformed("its GSUB feature names a lookup the table does not have");
                }
                if (!lookupListed[lookup]) {
                    lookupListed[lookup] = true;
                    lookups.push_back(lookup);
                }
            }
        }
        std::sort(lookups.begin(), lookups.end());
        substitution.mFeatureLookups = std::move(lookups);

        CONJURE_TRY(substitution.load_glyph_classes(gdef));
        CONJURE_TRY(substitution.compile(substitution.mFeatureLookups, state));
        return substitution;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    bool glyph_substitution::empty() const noexcept {
        for (const u16 lookup : mFeatureLookups) {
            if (mLookups[lookup].replayed && !mLookups[lookup].subtables.empty()) {
                return false;
            }
        }
        return true;
    }

    std::vector<single_substitution> glyph_substitution::single_substitutions() const {
        std::vector<single_substitution> pairs = {};
        const byte_view table = mTable;
        for (const lookup_entry &entry : mLookups) {
            if (!entry.replayed || entry.type != GSUB_SINGLE) {
                continue;
            }
            for (const u32 subtable : entry.subtables) {
                const u16 format = read_u16(table, subtable);
                const u64 coverage = subtable + static_cast<u64>(read_u16(table, subtable + 2));
                if (format == 1) {
                    const u16 delta = read_u16(table, subtable + 4);
                    for_each_covered(table, coverage, mGlyphCount, [&](u16 glyph, u32 coverageIndex) {
                        (void) coverageIndex;
                        pairs.push_back(single_substitution{glyph, static_cast<u16>(glyph + delta)});
                    });
                    continue;
                }
                const u32 count = read_u16(table, subtable + 4);
                for_each_covered(table, coverage, mGlyphCount, [&](u16 glyph, u32 coverageIndex) {
                    if (coverageIndex < count) {
                        const u16 output = read_u16(table, subtable + 6 + static_cast<u64>(coverageIndex) * 2);
                        pairs.push_back(single_substitution{glyph, output});
                    }
                });
            }
        }
        return pairs;
    }

    bool glyph_substitution::apply(std::span<u16> glyphs) const noexcept {
        return apply(glyphs, replay_work_budget(glyphs.size()));
    }

    bool glyph_substitution::apply(std::span<u16> glyphs, u64 work) const noexcept {
        replay_work budget = {};
        budget.remaining = work;
        for (const u16 lookup : mFeatureLookups) {
            apply_lookup(lookup, glyphs, budget);
            if (budget.exhausted) {
                return false;
            }
        }
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Compiling

    core::result<void> glyph_substitution::load_glyph_classes(std::span<const std::byte> gdef) {
        if (gdef.empty()) {
            return core::result<void>::success();
        }
        if (!in_range(gdef, 0, 6) || read_u16(gdef, 0) != 1) {
            return malformed("its GDEF table is cut short or of an unknown version");
        }
        const u16 classes = read_u16(gdef, 4);
        if (classes == 0) {
            return core::result<void>::success();
        }
        if (classes >= gdef.size()) {
            return malformed("its GDEF glyph classes lie outside the table");
        }
        mGlyphClasses.assign(gdef.begin() + classes, gdef.end());
        if (!class_definition_fits(mGlyphClasses, 0)) {
            return malformed("its GDEF glyph classes are damaged or of an unknown format");
        }
        return core::result<void>::success();
    }

    core::result<void> glyph_substitution::compile(std::span<const u16> roots, gsub_check_state &state) {
        // Depth first over the lookups the records call, without recursion: each lookup is queued and checked once.
        state.queued.assign(mLookups.size(), false);
        state.calledMark.assign(mLookups.size(), 0);
        for (usize root = roots.size(); root > 0; --root) {
            state.queued[roots[root - 1]] = true;
            state.pending.push_back(roots[root - 1]);
        }
        while (!state.pending.empty()) {
            const u16 index = state.pending.back();
            state.pending.pop_back();
            CONJURE_TRY(compile_lookup(index, state));
        }
        std::sort(mSkipped.begin(), mSkipped.end(), [](const skipped_lookup &left, const skipped_lookup &right) {
            return left.index < right.index;
        });
        return core::result<void>::success();
    }

    core::result<void> glyph_substitution::compile_lookup(u16 index, gsub_check_state &state) {
        lookup_entry &entry = mLookups[index];
        const byte_view table = mTable;
        const u64 record = static_cast<u64>(mLookupList) + 2 + static_cast<u64>(index) * 2;
        const u64 lookup = static_cast<u64>(mLookupList) + read_u16(table, record);
        const u16 type = read_u16(table, lookup);
        const u16 flag = read_u16(table, lookup + 2);
        const u64 subtableCount = read_u16(table, lookup + 4);
        const u64 headerSize = 6 + subtableCount * 2 + ((flag & FLAG_USE_MARK_FILTERING_SET) != 0 ? 2 : 0);
        if (!in_range(table, lookup, headerSize)) {
            return malformed_lookup(index, "lies outside the table");
        }
        CONJURE_TRY(spend(state, 1 + subtableCount));
        entry.flag = flag;
        entry.type = type;
        for (u64 slot = 0; slot < subtableCount; ++slot) {
            u64 subtable = lookup + read_u16(table, lookup + 6 + slot * 2);
            if (type == GSUB_EXTENSION) {
                // Extension format 1: the lookup type it wraps and a 32-bit offset from the extension subtable.
                if (!in_range(table, subtable, 8) || read_u16(table, subtable) != 1) {
                    return malformed_lookup(index, "has an extension subtable that is damaged or of an unknown format");
                }
                const u16 wrapped = read_u16(table, subtable + 2);
                if (wrapped == GSUB_EXTENSION || (slot > 0 && wrapped != entry.type)) {
                    return malformed_lookup(index, "has extension subtables that wrap different lookup types");
                }
                entry.type = wrapped;
                subtable += read_u32(table, subtable + 4);
            }
            if (!in_range(table, subtable, 2)) {
                return malformed_lookup(index, "has a subtable that lies outside the table");
            }
            entry.subtables.push_back(static_cast<u32>(subtable));
        }
        if (entry.subtables.empty()) {
            return core::result<void>::success();
        }
        if ((flag & (FLAG_USE_MARK_FILTERING_SET | FLAG_MARK_ATTACHMENT_TYPE)) != 0) {
            mSkipped.push_back(skipped_lookup{index, entry.type, skip_reason::MARK_FILTERING});
            return core::result<void>::success();
        }
        if (entry.type != GSUB_SINGLE && entry.type != GSUB_CHAINED_CONTEXT) {
            mSkipped.push_back(skipped_lookup{index, entry.type, skip_reason::LOOKUP_TYPE});
            return core::result<void>::success();
        }

        // The lookups the records call are queued only once this lookup is known to be replayed: one skipped for a
        // later subtable's format never runs its records, so it must not bring their lookups in.
        ++state.mark;
        state.called.clear();
        for (const u32 subtable : entry.subtables) {
            bool supported = true;
            CONJURE_TRY(check_subtable(index, entry.type, subtable, supported, state));
            if (!supported) {
                mSkipped.push_back(skipped_lookup{index, entry.type, skip_reason::SUBTABLE_FORMAT});
                return core::result<void>::success();
            }
        }
        CONJURE_TRY(mark_start_glyphs(entry, state));
        entry.replayed = true;
        for (const u16 called : state.called) {
            if (!state.queued[called]) {
                state.queued[called] = true;
                state.pending.push_back(called);
            }
        }
        return core::result<void>::success();
    }

    core::result<void> glyph_substitution::check_subtable(
      u16 index,
      u16 type,
      u32 subtable,
      bool &outSupportedFormat,
      gsub_check_state &state
    ) const {
        outSupportedFormat = true;
        const byte_view table = mTable;
        const u16 format = read_u16(table, subtable);
        const u16 lookupCount = static_cast<u16>(mLookups.size());
        CONJURE_TRY(spend(state, 1));
        if (type == GSUB_SINGLE) {
            if (format != 1 && format != 2) {
                outSupportedFormat = false;
                return core::result<void>::success();
            }
            const u64 substituteCount = format == 2 ? read_u16(table, subtable + 4) : 0;
            if (!in_range(table, subtable, 6 + substituteCount * 2)) {
                return malformed_lookup(index, "has a single substitution that lies outside the table");
            }
            const u64 coverage = subtable + static_cast<u64>(read_u16(table, subtable + 2));
            CONJURE_TRY(check_coverage(table, coverage, index, state));
            CONJURE_TRY(spend_walk(table, coverage, mGlyphCount, state));
            bool foreign = false;
            const u16 delta = read_u16(table, subtable + 4);
            for_each_covered(table, coverage, mGlyphCount, [&](u16 glyph, u32 coverageIndex) {
                u32 output = 0;
                if (format == 1) {
                    output = static_cast<u16>(glyph + delta);
                } else if (coverageIndex < substituteCount) {
                    output = read_u16(table, subtable + 6 + static_cast<u64>(coverageIndex) * 2);
                }
                foreign = foreign || output >= mGlyphCount;
            });
            if (foreign) {
                return malformed_lookup(index, "substitutes a glyph the font does not have");
            }
            return core::result<void>::success();
        }

        // Chained contexts.
        if (format == 1) {
            if (!in_range(table, subtable, 6)) {
                return malformed_lookup(index, "has a chained subtable that lies outside the table");
            }
            const u64 coverage = subtable + static_cast<u64>(read_u16(table, subtable + 2));
            CONJURE_TRY(check_coverage(table, coverage, index, state));
            return check_rule_sets(index, subtable, subtable + 4, state);
        }
        if (format == 2) {
            if (!in_range(table, subtable, 12)) {
                return malformed_lookup(index, "has a chained subtable that lies outside the table");
            }
            const u64 coverage = subtable + static_cast<u64>(read_u16(table, subtable + 2));
            CONJURE_TRY(check_coverage(table, coverage, index, state));
            for (const u64 field : {u64{4}, u64{6}, u64{8}}) {
                const u16 definition = read_u16(table, subtable + field);
                if (definition != 0) {
                    CONJURE_TRY(check_class_definition(table, subtable + static_cast<u64>(definition), index, state));
                }
            }
            return check_rule_sets(index, subtable, subtable + 10, state);
        }
        if (format == 3) {
            const chain_rule rule = rule_of_format_3(table, subtable);
            return check_rule(table, rule, index, lookupCount, subtable, true, state);
        }
        outSupportedFormat = false;
        return core::result<void>::success();
    }

    core::result<void> glyph_substitution::check_rule_sets(
      u16 index,
      u32 subtable,
      u64 setCountOffset,
      gsub_check_state &state
    ) const {
        const byte_view table = mTable;
        const u16 lookupCount = static_cast<u16>(mLookups.size());
        const u64 setCount = read_u16(table, setCountOffset);
        if (!in_range(table, setCountOffset, 2 + setCount * 2)) {
            return malformed_lookup(index, "has rule sets that lie outside the table");
        }
        CONJURE_TRY(spend(state, 1 + setCount));
        for (u64 slot = 0; slot < setCount; ++slot) {
            const u16 setOffset = read_u16(table, setCountOffset + 2 + slot * 2);
            if (setOffset == 0) {
                continue;
            }
            const u64 set = static_cast<u64>(subtable) + setOffset;
            const u64 ruleCount = read_u16(table, set);
            if (!in_range(table, set, 2 + ruleCount * 2)) {
                return malformed_lookup(index, "has a rule set that lies outside the table");
            }
            CONJURE_TRY(spend(state, 1 + ruleCount));
            for (u64 entry = 0; entry < ruleCount; ++entry) {
                const u64 ruleOffset = set + read_u16(table, set + 2 + entry * 2);
                const chain_rule rule = rule_of_formats_1_and_2(table, ruleOffset);
                CONJURE_TRY(check_rule(table, rule, index, lookupCount, 0, false, state));
            }
        }
        return core::result<void>::success();
    }

    core::result<void> glyph_substitution::mark_start_glyphs(lookup_entry &entry, gsub_check_state &state) const {
        const byte_view table = mTable;

        // The coverage a match starts from: the subtable's own, or the first input's of a chained format 3 rule
        // (check_subtable checked both).
        const auto start_coverage = [&](u32 subtable) noexcept {
            if (entry.type == GSUB_CHAINED_CONTEXT && read_u16(table, subtable) == 3) {
                return subtable + static_cast<u64>(read_u16(table, rule_of_format_3(table, subtable).input));
            }
            return subtable + static_cast<u64>(read_u16(table, subtable + 2));
        };

        // The bitset spans the glyphs the coverages list, not the whole font, so a lookup that covers a few glyphs
        // costs a few words however many glyphs the font has.
        u32 first = mGlyphCount;
        u32 last = 0;
        for (const u32 subtable : entry.subtables) {
            const u64 coverage = start_coverage(subtable);
            CONJURE_TRY(spend_walk(table, coverage, mGlyphCount, state));
            for_each_covered(table, coverage, mGlyphCount, [&first, &last](u16 glyph, u32 coverageIndex) {
                (void) coverageIndex;
                first = std::min<u32>(first, glyph);
                last = std::max<u32>(last, glyph);
            });
        }
        entry.startGlyphs.clear();
        if (first > last) {
            return core::result<void>::success();
        }
        const usize words = (last - first) / 64 + 1;
        CONJURE_TRY(spend(state, words));
        entry.firstStartGlyph = static_cast<u16>(first);
        entry.startGlyphs.assign(words, 0);
        for (const u32 subtable : entry.subtables) {
            const u64 coverage = start_coverage(subtable);
            CONJURE_TRY(spend_walk(table, coverage, mGlyphCount, state));
            for_each_covered(table, coverage, mGlyphCount, [&entry, first](u16 glyph, u32 coverageIndex) {
                (void) coverageIndex;
                const u32 bit = glyph - first;
                entry.startGlyphs[bit / 64] |= u64{1} << (bit % 64);
            });
        }
        return core::result<void>::success();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Replaying

    i32 glyph_substitution::coverage_index(u32 coverage, u16 glyph) const noexcept {
        return find_coverage_index(mTable, coverage, glyph);
    }

    bool glyph_substitution::ignored(u16 flag, u16 glyph) const noexcept {
        return glyph_filter{mGlyphClasses, flag}.skips(glyph);
    }

    bool glyph_substitution::can_start(const lookup_entry &entry, u16 glyph) const noexcept {
        if (glyph < entry.firstStartGlyph) {
            return false;
        }
        const usize bit = static_cast<usize>(glyph - entry.firstStartGlyph);
        if (bit / 64 >= entry.startGlyphs.size()) {
            return false;
        }
        return ((entry.startGlyphs[bit / 64] >> (bit % 64)) & 1u) != 0;
    }

    void glyph_substitution::apply_lookup(u16 index, std::span<u16> glyphs, replay_work &work) const noexcept {
        const lookup_entry &entry = mLookups[index];
        if (!entry.replayed) {
            return;
        }
        // One pass over the run: at each glyph the first subtable that applies wins, and the pass resumes after the
        // glyphs it consumed (a chained rule's input sequence, not its look-ahead).
        usize position = 0;
        while (position < glyphs.size()) {
            if (!work.spend()) {
                return;
            }
            const u16 glyph = glyphs[position];
            if (!can_start(entry, glyph) || ignored(entry.flag, glyph)) {
                ++position;
                continue;
            }
            usize consumed = 0;
            for (const u32 subtable : entry.subtables) {
                consumed = apply_subtable(entry, subtable, glyphs, position, 0, work);
                if (consumed != 0 || work.exhausted) {
                    break;
                }
            }
            position += consumed != 0 ? consumed : 1;
        }
    }

    bool glyph_substitution::apply_lookup_at(
      u16 index,
      std::span<u16> glyphs,
      usize position,
      u32 depth,
      replay_work &work
    ) const noexcept {
        if (index >= mLookups.size() || depth > MAX_NESTED_LOOKUPS || position >= glyphs.size()) {
            return false;
        }
        const lookup_entry &entry = mLookups[index];
        if (!entry.replayed || !can_start(entry, glyphs[position])) {
            return false;
        }
        for (const u32 subtable : entry.subtables) {
            if (apply_subtable(entry, subtable, glyphs, position, depth, work) != 0) {
                return true;
            }
            if (work.exhausted) {
                return false;
            }
        }
        return false;
    }

    usize glyph_substitution::apply_subtable(
      const lookup_entry &entry,
      u32 subtable,
      std::span<u16> glyphs,
      usize position,
      u32 depth,
      replay_work &work
    ) const noexcept {
        if (!work.spend()) {
            return 0;
        }
        if (entry.type == GSUB_SINGLE) {
            return apply_single(subtable, glyphs, position);
        }
        return apply_chain(subtable, entry.flag, glyphs, position, depth, work);
    }

    usize glyph_substitution::apply_single(u32 subtable, std::span<u16> glyphs, usize position) const noexcept {
        const byte_view table = mTable;
        const u16 format = read_u16(table, subtable);
        const i32 index = coverage_index(subtable + static_cast<u32>(read_u16(table, subtable + 2)), glyphs[position]);
        if (index < 0) {
            return 0;
        }
        if (format == 1) {
            // The delta wraps modulo 65536 (OpenType); load() checked that every output is a glyph of the font.
            glyphs[position] = static_cast<u16>(glyphs[position] + read_u16(table, subtable + 4));
            return 1;
        }
        if (format == 2 && index < read_u16(table, subtable + 4)) {
            glyphs[position] = read_u16(table, subtable + 6 + static_cast<u64>(index) * 2);
            return 1;
        }
        return 0;
    }

    usize glyph_substitution::apply_chain(
      u32 subtable,
      u16 flag,
      std::span<u16> glyphs,
      usize position,
      u32 depth,
      replay_work &work
    ) const noexcept {
        if (depth >= MAX_NESTED_LOOKUPS) {
            return 0;
        }
        const byte_view table = mTable;
        const u16 format = read_u16(table, subtable);
        const u16 glyph = glyphs[position];
        const glyph_filter filter{mGlyphClasses, flag};
        std::array<usize, MAX_RULE_INPUT> positions = {};

        // On a match, the records call their lookups at the matched input positions, in record order (substitutions
        // keep the glyph count, so the positions stay valid), and the input sequence is consumed. Each record costs
        // a unit of work, so records that call their own lookup many times over cannot multiply without bound.
        const auto replay_records = [&](const chain_rule &rule) noexcept -> usize {
            for (u64 record = 0; record < rule.recordCount; ++record) {
                if (!work.spend()) {
                    break;
                }
                const u16 sequenceIndex = read_u16(table, rule.records + record * 4);
                const u16 calledLookup = read_u16(table, rule.records + record * 4 + 2);
                if (sequenceIndex < rule.inputCount) {
                    (void) apply_lookup_at(calledLookup, glyphs, positions[sequenceIndex], depth + 1, work);
                }
            }
            return positions[rule.inputCount - 1u] + 1 - position;
        };

        if (format == 3) {
            const chain_rule rule = rule_of_format_3(table, subtable);
            if (rule.inputCount == 0 || find_coverage_index(table, subtable + read_u16(table, rule.input), glyph) < 0) {
                return 0;
            }
            sequence_context context = {};
            context.kind = sequence_kind::COVERAGES;
            context.subtable = subtable;
            if (!match_rule(table, context, rule, filter, glyphs, position, positions, work)) {
                return 0;
            }
            return replay_records(rule);
        }
        if (format != 1 && format != 2) {
            return 0;
        }

        const i32 covered = coverage_index(subtable + static_cast<u32>(read_u16(table, subtable + 2)), glyph);
        if (covered < 0) {
            return 0;
        }
        sequence_context context = {};
        u64 setCountOffset = subtable + 4;
        u32 set = static_cast<u32>(covered);
        if (format == 2) {
            const auto classes = [&](u64 field) noexcept {
                const u16 definition = read_u16(table, subtable + field);
                return definition != 0 ? subtable + static_cast<u64>(definition) : NO_CLASSES;
            };
            context.kind = sequence_kind::CLASS_VALUES;
            context.backtrackClasses = classes(4);
            context.inputClasses = classes(6);
            context.lookaheadClasses = classes(8);
            setCountOffset = subtable + 10;
            set = class_of(table, context.inputClasses, glyph);
        }
        if (set >= read_u16(table, setCountOffset)) {
            return 0;
        }
        const u16 setOffset = read_u16(table, setCountOffset + 2 + static_cast<u64>(set) * 2);
        if (setOffset == 0) {
            return 0;
        }
        const u64 ruleSet = static_cast<u64>(subtable) + setOffset;
        const u64 ruleCount = read_u16(table, ruleSet);
        for (u64 entry = 0; entry < ruleCount; ++entry) {
            if (!work.spend()) {
                return 0;
            }
            const chain_rule rule = rule_of_formats_1_and_2(table, ruleSet + read_u16(table, ruleSet + 2 + entry * 2));
            if (match_rule(table, context, rule, filter, glyphs, position, positions, work)) {
                return replay_records(rule);
            }
        }
        return 0;
    }
}
