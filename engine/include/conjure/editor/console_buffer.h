#pragma once

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The console ring (docs/design/04_editor.md 2.6): 65,536 entries and 16 MiB of text fed by a log sink that
// may be called from any thread, read on the main thread by the console panel, the `log` event and the
// console.read command. The mutex is never held across an allocation: the text ring is preallocated.

namespace conjure::editor {

    /// <summary>
    /// One captured line as readers see it (copies; the ring may overwrite the original meanwhile).
    /// </summary>
    struct console_record {
        u64 seq = 0;
        u64 frame = 0;
        std::chrono::system_clock::time_point time = {};    // when the line was logged (log_message::timestamp)
        core::log_level level = core::log_level::INFO;
        std::string category = "";
        std::string text = "";
        core::log_subject subject = {};                     // what the line is about (log_message::subject)
    };

    /// <summary>
    /// When a line was logged, in whole milliseconds since the Unix epoch (UTC), floored: the timeMs of the
    /// console.read entries and of the log event.
    /// </summary>
    [[nodiscard]] inline i64 console_time_ms(const console_record &record) noexcept {
        const auto since = std::chrono::floor<std::chrono::milliseconds>(record.time.time_since_epoch());
        return static_cast<i64>(since.count());
    }

    /// <summary>
    /// A filter for read().
    /// </summary>
    struct console_query {
        u64 sinceSeq = 0;                                   // entries with seq > sinceSeq
        core::log_level minLevel = core::log_level::TRACE;
        std::string category = "";                          // "" = every category
        bool categoryPart = false;                          // category is a part of the entry's, in any letter case
        usize limit = 1000;
        bool newest = false;                                // more than limit match: keep the newest, not the oldest
    };

    class CONJURE_API console_buffer {
        public:
            static constexpr usize DEFAULT_ENTRY_CAPACITY = 65536;
            static constexpr usize DEFAULT_TEXT_CAPACITY = 16 * MIB;

        private:
            struct entry {
                u64 seq = 0;
                u64 frame = 0;
                std::chrono::system_clock::time_point time = {};
                usize textOffset = 0;
                u32 textLength = 0;
                u32 categoryLength = 0;
                core::log_level level = core::log_level::INFO;
                core::log_subject subject = {};
            };

            class sink;

            mutable std::mutex mMutex = {};
            std::vector<entry> mEntries = {};               // ring, capacity fixed
            std::vector<char> mText = {};                   // ring of category + text bytes
            usize mEntryHead = 0;                           // index the next entry is written to
            usize mEntryCount = 0;
            usize mTextHead = 0;
            u64 mNextSeq = 1;
            u64 mDropped = 0;                               // entries whose text no longer fits (truncated)
            u64 mWarnings = 0;                              // WARN, ERR and FATAL entries pushed since the last clear
            std::atomic<u64> mFrame = 0;
            std::shared_ptr<sink> mSink = nullptr;

        public:
            explicit console_buffer(
              usize entryCapacity = DEFAULT_ENTRY_CAPACITY,
              usize textCapacity = DEFAULT_TEXT_CAPACITY
            );

            /// <summary>
            /// Removes the sink from the logger when install_sink() added it.
            /// </summary>
            ~console_buffer();

            console_buffer(const console_buffer &) = delete;
            console_buffer &operator=(const console_buffer &) = delete;

        public:
            /// <summary>
            /// Appends one line stamped with the current wall-clock time. Thread-safe. Text longer than the text ring
            /// is truncated.
            /// </summary>
            void push(core::log_level level, std::string_view category, std::string_view text);

            /// <summary>
            /// Appends one line stamped with 'time', when it was logged: the log sink passes the message's own
            /// timestamp, so a line keeps the time it was logged at, not the time the ring took it, and what the
            /// message is about. Thread-safe.
            /// </summary>
            void push(
              core::log_level level,
              std::string_view category,
              std::string_view text,
              std::chrono::system_clock::time_point time,
              const core::log_subject &subject = {}
            );

            /// <summary>
            /// Registers a core::log sink that forwards every message into push(). Idempotent.
            /// </summary>
            void install_sink();

            /// <summary>
            /// Removes the sink registered by install_sink().
            /// </summary>
            void remove_sink();

            /// <summary>
            /// The frame index stamped on new entries (set once per frame by the editor).
            /// </summary>
            void set_frame(u64 frame) noexcept {
                mFrame.store(frame, std::memory_order_relaxed);
            }

            /// <summary>
            /// Entries matching the query, oldest first, at most query.limit: the oldest matches by default (a
            /// reader paging forwards with sinceSeq), the newest ones with query.newest (a view of the tail).
            /// </summary>
            [[nodiscard]] std::vector<console_record> read(const console_query &query) const;

            /// <summary>
            /// Appends to 'out' the sequence numbers of the entries matching 'query' (its sinceSeq, minLevel, category
            /// and categoryPart; limit and newest are not read), oldest first, walking only the entries after
            /// sinceSeq, and returns the newest sequence number it looked at (sinceSeq when the ring holds nothing
            /// newer). A view that keeps the matches of its filter adds those of the entries pushed since it last
            /// looked, then reads the lines it shows by number (read_one), so a frame's work follows the new entries
            /// and the visible lines, never the ring. Copies no text; allocates only as 'out' grows.
            /// </summary>
            u64 match(const console_query &query, std::vector<u64> &out) const;

            /// <summary>
            /// Copies the entry numbered 'seq' into 'out', assigning its strings, so a reader that reuses one record
            /// for the lines it shows allocates nothing once the record holds its longest line; false, with 'out' left
            /// as it is, when the ring no longer holds that entry (overwritten, cleared, or not pushed yet).
            /// </summary>
            [[nodiscard]] bool read_one(u64 seq, console_record &out) const;

            /// <summary>
            /// The sequence number of the oldest entry the ring holds; last_seq() + 1 while it holds none.
            /// </summary>
            [[nodiscard]] u64 first_seq() const;

            /// <summary>
            /// The most recent sequence number handed out (0 before the first push).
            /// </summary>
            [[nodiscard]] u64 last_seq() const;

            /// <summary>
            /// Entries currently in the ring.
            /// </summary>
            [[nodiscard]] usize size() const;

            /// <summary>
            /// The warnings, errors and fatal errors pushed since the last clear(), also those the ring has overwritten
            /// since: what the Console's tab badge counts (docs/design/04b_editor_widget_kit.md 3.16.3). Thread-safe;
            /// reading it costs one lock, never a walk of the ring.
            /// </summary>
            [[nodiscard]] u64 warning_count() const;

            [[nodiscard]] usize entry_capacity() const noexcept {
                return mEntries.size();
            }

            [[nodiscard]] usize text_capacity() const noexcept {
                return mText.size();
            }

            /// <summary>
            /// Forgets every entry and the warning count; sequence numbers keep counting.
            /// </summary>
            void clear();

        private:
            void push_locked(
              core::log_level level,
              std::string_view category,
              std::string_view text,
              std::chrono::system_clock::time_point time,
              const core::log_subject &subject
            );
            [[nodiscard]] std::string_view text_at(usize offset, u32 length) const noexcept;
    };
}
