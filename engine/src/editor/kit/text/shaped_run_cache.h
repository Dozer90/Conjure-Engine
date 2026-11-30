#pragma once

#include "conjure/core/types.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The shaped runs of recent mono texts (docs/design/04b_editor_widget_kit.md 3.16.2): replaying Fira Code's calt over
// a 43-character code line takes about 30 microseconds in a Development build (phase 0), so 40 console lines shaped
// every frame would spend more than the kit's whole frame budget. A run is keyed by its role and a hash of its text
// and holds the text itself, so a hash collision is a miss, never a wrong run. The least recently used run makes room
// for a new one. A hit allocates nothing; a miss reuses the evicted entry's buffers. Main thread only. Private to
// conjure_editor_kit.

namespace conjure::editor::kit::text {

    /// <summary>
    /// How many runs a cache keeps unless told otherwise: a full console screen several times over.
    /// </summary>
    inline constexpr u32 DEFAULT_SHAPED_RUNS = 1024;

    /// <summary>
    /// What a cached run holds: the text it was shaped from and, when the rules changed it, the cells to draw.
    /// </summary>
    struct shaped_run {
        std::string source = {};
        std::string cells = {};             // the shaped cells (UTF-8); empty when 'changed' is false
        bool changed = false;               // false: the text draws as it is
    };

    /// <summary>
    /// A fixed-capacity least-recently-used cache of shaped runs. Not copyable or movable (entries are reached by
    /// index from the map).
    /// </summary>
    class shaped_run_cache {
        private:
            static constexpr u32 NO_ENTRY = ~u32{0};

            struct entry {
                shaped_run run = {};
                u64 key = 0;                // the role and the text hash, combined
                u32 newer = NO_ENTRY;       // towards the most recently used; NO_ENTRY at the head
                u32 older = NO_ENTRY;       // towards the least recently used; NO_ENTRY at the tail
            };

            std::vector<entry> mEntries = {};
            std::unordered_multimap<u64, u32> mIndex = {};
            u32 mCapacity = DEFAULT_SHAPED_RUNS;
            u32 mNewest = NO_ENTRY;
            u32 mOldest = NO_ENTRY;
            u64 mHits = 0;
            u64 mMisses = 0;
            u64 mEvictions = 0;

        public:
            /// <summary>
            /// A cache of 'capacity' runs (at least one).
            /// </summary>
            explicit shaped_run_cache(u32 capacity = DEFAULT_SHAPED_RUNS);
            ~shaped_run_cache();

            shaped_run_cache(const shaped_run_cache &) = delete;
            shaped_run_cache &operator=(const shaped_run_cache &) = delete;
            shaped_run_cache(shaped_run_cache &&) = delete;
            shaped_run_cache &operator=(shaped_run_cache &&) = delete;

        public:
            /// <summary>
            /// The key of a text in a role: the 64-bit FNV-1a hash of the text, seeded by the role.
            /// </summary>
            [[nodiscard]] static u64 key_of(u32 role, std::string_view text) noexcept;

            /// <summary>
            /// The run of 'text' under 'key' (from key_of), made the most recently used; nullptr (a miss) when there
            /// is none. Counts a hit or a miss.
            /// </summary>
            [[nodiscard]] const shaped_run *find(u64 key, std::string_view text) noexcept;

            /// <summary>
            /// Stores the run of 'text' under 'key' as the most recently used, evicting the least recently used run
            /// when the cache is full, and returns it for the caller to fill in ('source' is set, 'cells' cleared and
            /// 'changed' false). The reference is valid until the next insert() or clear().
            /// </summary>
            [[nodiscard]] shaped_run &insert(u64 key, std::string_view text);

            /// <summary>
            /// Forgets every run (the atlas or the rules changed); the counters stay.
            /// </summary>
            void clear() noexcept;

            [[nodiscard]] u32 size() const noexcept {
                return static_cast<u32>(mEntries.size());
            }

            [[nodiscard]] u32 capacity() const noexcept {
                return mCapacity;
            }

            [[nodiscard]] u64 hits() const noexcept {
                return mHits;
            }

            [[nodiscard]] u64 misses() const noexcept {
                return mMisses;
            }

            [[nodiscard]] u64 evictions() const noexcept {
                return mEvictions;
            }

        private:
            void unlink(u32 index) noexcept;
            void link_newest(u32 index) noexcept;
    };
}
