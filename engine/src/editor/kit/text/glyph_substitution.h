#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <span>
#include <vector>

// The GSUB replay behind the kit's code ligatures (docs/design/04b_editor_widget_kit.md 3.16.2), written from the
// public OpenType specification (no other engine's code). It loads one feature (calt) under the DFLT script (latn
// when DFLT has none), default language system, and replays the lookups that feature lists, in lookup-list order,
// over a run of glyph ids in place.
//
// The subset is what Fira Code 6.2's calt uses (phase 0 listed it from the pinned file): single substitution (type 1,
// formats 1 and 2), chained contexts (type 6, formats 1, 2 and 3, backtrack read closest glyph first) whose records
// call nested lookups, and extension lookups (type 7) wrapping either. The lookup flags IgnoreBaseGlyphs,
// IgnoreLigatures and IgnoreMarks are honoured through the GDEF glyph classes. Every replayed substitution keeps the
// glyph count, so cell positions never move. A lookup the kit cannot replay (types 2, 3, 4, 5 and 8, a subtable format
// the specification does not define, mark filtering sets or mark attachment classes) is skipped: its glyphs stay as
// they were and the rest still apply; skipped() lists them so the caller can say so once.
//
// load() checks every structure a replayed lookup reads before anything is replayed: the script, feature and lookup
// lists, every subtable, coverage table, class definition, rule set, rule and lookup record, the lookups the records
// call (followed without recursion, each once, and only from a lookup that is itself replayed, so a cycle or a deep
// chain cannot overflow the stack), each substitute glyph against the font's glyph count, and each record's sequence
// index against its rule's input. A table that fails any check is INVALID_ARGUMENT, and the caller draws plain text;
// nothing here asserts. Replay reads stay bounds-checked all the same.
//
// Offsets are data a hostile font controls, and many of them may name one structure (a rule set listing one rule
// thousands of times, a lookup listing one subtable, a lookup list naming one lookup), so neither the table's size nor
// its structure bounds the work. Both stages therefore count it: load() refuses a table that needs more than
// MAX_LOAD_WORK to check (which also bounds what it allocates), and apply() stops a run that needs more than
// replay_work_budget() and says so, so the caller draws that run plainly. Private to conjure_editor_kit.

namespace conjure::editor::kit::text {

    /// <summary>
    /// The GSUB lookup types the kit replays.
    /// </summary>
    inline constexpr u16 GSUB_SINGLE = 1;
    inline constexpr u16 GSUB_CHAINED_CONTEXT = 6;
    inline constexpr u16 GSUB_EXTENSION = 7;

    /// <summary>
    /// How deep the records of chained rules may call lookups that call lookups; deeper calls do nothing.
    /// </summary>
    inline constexpr u32 MAX_NESTED_LOOKUPS = 8;

    /// <summary>
    /// The longest input sequence a chained rule may match; a longer rule never matches.
    /// </summary>
    inline constexpr u16 MAX_RULE_INPUT = 32;

    /// <summary>
    /// The most work load() may spend checking a table, in units: one per lookup and subtable it checks, per entry of
    /// each coverage table, class definition, rule set and rule (its sequences and records), per glyph of a coverage
    /// table it walks, per lookup index a feature lists, and per 64-bit word of the start-glyph bitsets it builds. A
    /// table that needs more is refused, so the time and memory a hostile font costs stay bounded however its offsets
    /// alias one structure (Fira Code 6.2's calt needs about 13 Ki).
    /// </summary>
    inline constexpr u64 MAX_LOAD_WORK = u64{1} << 22;

    /// <summary>
    /// The work apply() may spend on one run, in units: one per glyph a lookup's pass visits, per subtable and rule it
    /// tries, per glyph a rule's context reads or a lookup flag skips, and per record it replays. REPLAY_WORK_PER_GLYPH
    /// for each glyph of the run, and never less than MIN_REPLAY_WORK: the bundled code fonts spend at most about 350
    /// per glyph, even on a line of nothing but operators.
    /// </summary>
    inline constexpr u64 REPLAY_WORK_PER_GLYPH = 4096;
    inline constexpr u64 MIN_REPLAY_WORK = u64{1} << 16;

    /// <summary>
    /// The work apply() may spend on a run of 'glyphCount' glyphs (see REPLAY_WORK_PER_GLYPH).
    /// </summary>
    [[nodiscard]] constexpr u64 replay_work_budget(usize glyphCount) noexcept {
        if (glyphCount >= ~u64{0} / REPLAY_WORK_PER_GLYPH) {
            return ~u64{0};
        }
        const u64 work = static_cast<u64>(glyphCount) * REPLAY_WORK_PER_GLYPH;
        return work > MIN_REPLAY_WORK ? work : MIN_REPLAY_WORK;
    }

    /// <summary>
    /// Why a lookup the feature reaches is not replayed.
    /// </summary>
    enum class skip_reason : u8 {
        LOOKUP_TYPE = 0,    // a lookup type outside the subset
        SUBTABLE_FORMAT,    // a subtable format the specification does not define
        MARK_FILTERING      // a mark filtering set or a mark attachment class in its flags
    };

    /// <summary>
    /// A lookup the feature reaches that the kit does not replay.
    /// </summary>
    struct skipped_lookup {
        u16 index = 0;                              // in the lookup list
        u16 type = 0;                               // after extensions
        skip_reason reason = skip_reason::LOOKUP_TYPE;

        [[nodiscard]] bool operator==(const skipped_lookup &) const = default;
    };

    /// <summary>
    /// One glyph a single substitution among the replayed lookups turns into another (when its context matches).
    /// </summary>
    struct single_substitution {
        u16 input = 0;
        u16 output = 0;

        [[nodiscard]] bool operator==(const single_substitution &) const = default;
    };

    // What load() keeps track of while it checks the lookups, and the work one apply() call may still spend (both
    // defined in glyph_substitution.cpp).
    struct gsub_check_state;
    struct replay_work;

    /// <summary>
    /// One feature of a GSUB table, checked and ready to replay. Owns copies of the tables it reads. Movable, not
    /// copyable.
    /// </summary>
    class glyph_substitution {
        private:
            struct lookup_entry {
                u16 type = 0;                       // after extensions
                u16 flag = 0;
                bool replayed = false;              // reached, in the subset and checked
                u16 firstStartGlyph = 0;            // the glyph of the first bit of startGlyphs
                std::vector<u32> subtables = {};    // offsets from the start of the GSUB table
                std::vector<u64> startGlyphs = {};  // from firstStartGlyph, one bit per glyph a match can start on
            };

            std::vector<std::byte> mTable = {};             // the GSUB table
            std::vector<std::byte> mGlyphClasses = {};      // GDEF's glyph class definition; empty without one
            std::vector<lookup_entry> mLookups = {};        // indexed like the lookup list
            std::vector<u16> mFeatureLookups = {};          // the feature's lookups, in lookup-list order
            std::vector<skipped_lookup> mSkipped = {};      // in lookup-list order
            u32 mLookupList = 0;
            u16 mGlyphCount = 0;

        public:
            glyph_substitution();
            ~glyph_substitution();

            glyph_substitution(const glyph_substitution &) = delete;
            glyph_substitution &operator=(const glyph_substitution &) = delete;

            glyph_substitution(glyph_substitution &&) noexcept = default;
            glyph_substitution &operator=(glyph_substitution &&) noexcept = default;

        public:
            /// <summary>
            /// Loads 'feature' of a GSUB table (and the glyph classes of a GDEF table, which may be empty) for a font
            /// of 'glyphCount' glyphs. An empty table, a table without the script or the feature, or a feature without
            /// lookups gives an empty substitution. INVALID_ARGUMENT naming the first structure that does not fit (see
            /// the header comment) otherwise.
            /// </summary>
            [[nodiscard]] static core::result<glyph_substitution> load(
              std::span<const std::byte> gsub,
              std::span<const std::byte> gdef,
              u16 glyphCount,
              u32 feature
            );

            /// <summary>
            /// True when no lookup would change anything: the feature is absent, empty, or every lookup it reaches is
            /// skipped.
            /// </summary>
            [[nodiscard]] bool empty() const noexcept;

            /// <summary>
            /// The lookup-list indices the feature names, in lookup-list order.
            /// </summary>
            [[nodiscard]] std::span<const u16> feature_lookups() const noexcept {
                return mFeatureLookups;
            }

            /// <summary>
            /// The lookups the feature reaches (directly or through records) that are not replayed.
            /// </summary>
            [[nodiscard]] std::span<const skipped_lookup> skipped() const noexcept {
                return mSkipped;
            }

            /// <summary>
            /// Every input and output of the replayed single substitutions, lookup by lookup in lookup-list order,
            /// coverage order inside one: the glyphs the feature can put into a run, for the atlas and the advance
            /// check.
            /// </summary>
            [[nodiscard]] std::vector<single_substitution> single_substitutions() const;

            /// <summary>
            /// Replays the feature over a run of glyph ids in place (NO_GLYPH matches nothing), spending at most
            /// replay_work_budget() of the run's length. The run keeps its length. True when the replay finished;
            /// false when the run needed more work than that (a hostile table), and the run is then left part
            /// replayed: the caller draws its original glyphs.
            /// </summary>
            [[nodiscard]] bool apply(std::span<u16> glyphs) const noexcept;

            /// <summary>
            /// apply() with a budget of 'work' units instead of replay_work_budget().
            /// </summary>
            [[nodiscard]] bool apply(std::span<u16> glyphs, u64 work) const noexcept;

        private:
            [[nodiscard]] core::result<void> load_glyph_classes(std::span<const std::byte> gdef);
            [[nodiscard]] core::result<void> compile(std::span<const u16> roots, gsub_check_state &state);
            [[nodiscard]] core::result<void> compile_lookup(u16 index, gsub_check_state &state);
            [[nodiscard]] core::result<void> check_subtable(
              u16 index,
              u16 type,
              u32 subtable,
              bool &outSupportedFormat,
              gsub_check_state &state
            ) const;
            [[nodiscard]] core::result<void> check_rule_sets(
              u16 index,
              u32 subtable,
              u64 setCountOffset,
              gsub_check_state &state
            ) const;
            [[nodiscard]] core::result<void> mark_start_glyphs(lookup_entry &entry, gsub_check_state &state) const;

            [[nodiscard]] i32 coverage_index(u32 coverage, u16 glyph) const noexcept;
            [[nodiscard]] bool ignored(u16 flag, u16 glyph) const noexcept;
            [[nodiscard]] bool can_start(const lookup_entry &entry, u16 glyph) const noexcept;

            void apply_lookup(u16 index, std::span<u16> glyphs, replay_work &work) const noexcept;
            [[nodiscard]] bool apply_lookup_at(
              u16 index,
              std::span<u16> glyphs,
              usize position,
              u32 depth,
              replay_work &work
            ) const noexcept;
            [[nodiscard]] usize apply_subtable(
              const lookup_entry &entry,
              u32 subtable,
              std::span<u16> glyphs,
              usize position,
              u32 depth,
              replay_work &work
            ) const noexcept;
            [[nodiscard]] usize apply_single(u32 subtable, std::span<u16> glyphs, usize position) const noexcept;
            [[nodiscard]] usize apply_chain(
              u32 subtable,
              u16 flag,
              std::span<u16> glyphs,
              usize position,
              u32 depth,
              replay_work &work
            ) const noexcept;
    };
}
