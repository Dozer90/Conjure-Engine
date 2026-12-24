#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Undo as inverse commands (docs/design/04_editor.md D3, 2.2). An entry holds the inverses (applied in reverse
// by history.undo) and the replays (applied forwards by history.redo); the dispatcher records one entry per
// mutating command, or appends to the client's open transaction / the running batch. Depth 1024, about 256 MiB of
// arguments and 4 GiB with the files kept in the project's undo folder (oldest evicted first), coalescing of
// drag-style edits, frozen during play.

namespace conjure::editor {

    /// <summary>
    /// Who made an undo entry, told when the entry is pushed (a client that disconnects later keeps its kind): the
    /// editor's own UI (client 0), an agent (a TCP or stdio client of the AI protocol), or another client (an
    /// in-process one: the AI session panel, a test, a command file).
    /// </summary>
    enum class undo_source : u8 {
        EDITOR = 0,
        AGENT,
        CLIENT
    };

    /// <summary>
    /// What an undo step holds.
    /// </summary>
    struct undo_size {
        usize memory = 0;       // about what the label, the command names and the arguments take
        u64 disk = 0;           // the files its requests keep in the session's undo folder, each one once

        [[nodiscard]] u64 total() const noexcept {
            return u64{memory} + disk;
        }
    };

    struct CONJURE_API undo_entry {
        std::string label = "";
        std::vector<command_inverse> undo = {};             // applied in reverse order
        std::vector<command_request> redo = {};             // replays, applied forwards
        u64 coalesceKey = 0;
        u32 clientId = 0;
        usize byteSize = 0;                                 // approximate size of undo + redo (undo_stack::measure)
        u64 diskBytes = 0;                                  // files it keeps on disk (undo_stack::size_of)
        undo_source source = undo_source::EDITOR;           // set by the stack as the entry is pushed
        // false for an entry pushed without its replays (too large to keep for redo): history.undo drops the redo
        // tail once it has applied it, wholly or in part (drop_redo_tail), so a later redo never replays steps that
        // need its files. A bridge until F756 (batch 23) keeps big files' undo data on disk: the drop's task
        // (asset_drop.cpp, drop_import_task) is the one place that sets it
        bool redoable = true;
        // true for an entry whose inverses do not depend on each other (the files of a drop): history.undo goes on past
        // one that fails, names what stayed, and then lets the redo steps go (dispatch_independent_inverses)
        bool independent = false;

        /// <summary>
        /// The name of the only redo command, or "" when the entry holds several (coalescing needs one).
        /// </summary>
        [[nodiscard]] std::string_view single_command_name() const noexcept;

        /// <summary>
        /// Lets the files the entry keeps in the undo folder be deleted with it. Without this they are moved to the
        /// project's .conjure/recovered folder: an entry that goes because something failed loses no file.
        /// </summary>
        void expire_files() const noexcept;
    };

    class CONJURE_API undo_stack {
        public:
            static constexpr usize DEFAULT_MAX_DEPTH = 1024;
            static constexpr usize DEFAULT_BYTE_BUDGET = 256 * MIB;     // of memory
            static constexpr u64 DEFAULT_SIZE_LIMIT = 4 * u64{GIB};     // of memory and disk together

        private:
            std::deque<undo_entry> mEntries = {};
            std::vector<std::pair<u32, undo_entry>> mTransactions = {};    // one open transaction per client
            std::function<undo_source(u32)> mSourceOf = {};                 // a client's kind (set_source_resolver)
            usize mCursor = 0;                              // entries below the cursor can be undone
            usize mMaxDepth = DEFAULT_MAX_DEPTH;
            usize mByteBudget = DEFAULT_BYTE_BUDGET;
            u64 mSizeLimit = DEFAULT_SIZE_LIMIT;
            usize mBytes = 0;
            u64 mDiskBytes = 0;
            u64 mRevision = 0;                              // counts the changes of the entries and the cursor
            u64 mRetryRevision = 0;                         // revision of the next pop if nothing else changes
            bool mRetryUndo = false;
            bool mFrozen = false;

        public:
            undo_stack();
            ~undo_stack();

            undo_stack(const undo_stack &) = delete;
            undo_stack &operator=(const undo_stack &) = delete;

        public:
            /// <summary>
            /// Records one mutating command: appended to the client's open transaction when there is one
            /// (coalesced with the transaction's last record when the key and command match), coalesced into
            /// the top entry when the keys match (same non-zero key, same single command name: the new replay
            /// replaces the old, the first inverse is kept), otherwise pushed as a new entry after discarding
            /// the redo tail. Nothing is recorded while frozen.
            /// </summary>
            void record(
              command_request replay,
              command_inverse inverse,
              std::string_view label,
              u32 clientId,
              u64 coalesceKey
            );

            /// <summary>
            /// Pushes a complete entry (a batch). Empty entries are ignored.
            /// </summary>
            void push(undo_entry entry);

            /// <summary>
            /// How the stack tells who made an entry from its client id as the entry is pushed (undo_entry::source):
            /// the editor context asks its protocol server. Without one, client 0 is EDITOR and any other CLIENT.
            /// </summary>
            void set_source_resolver(std::function<undo_source(u32)> resolver);

            /// <summary>
            /// Opens a transaction for the client. INVALID_REQUEST when one is already open.
            /// </summary>
            [[nodiscard]] core::result<void> begin_transaction(std::string_view label, u32 clientId);

            /// <summary>
            /// Closes the client's transaction and pushes it when it recorded anything. INVALID_REQUEST
            /// when none is open.
            /// </summary>
            [[nodiscard]] core::result<void> end_transaction(u32 clientId);

            /// <summary>
            /// True while the client has an open transaction.
            /// </summary>
            [[nodiscard]] bool has_transaction(u32 clientId) const noexcept;

            /// <summary>
            /// True while any client has an open transaction (history.undo, redo and clear are refused then:
            /// ending the transaction would push past the cursor and drop the redo tail).
            /// </summary>
            [[nodiscard]] bool has_open_transaction() const noexcept {
                return !mTransactions.empty();
            }

            /// <summary>
            /// The entry to undo next (the cursor moves down); nullopt when nothing can be undone.
            /// </summary>
            [[nodiscard]] std::optional<undo_entry> pop_for_undo();

            /// <summary>
            /// The entry to redo next (the cursor moves up); nullopt when nothing can be redone.
            /// </summary>
            [[nodiscard]] std::optional<undo_entry> pop_for_redo();

            /// <summary>
            /// Removes the entry a failed undo or redo just popped (the one at the cursor for a failed undo,
            /// the one below it for a failed redo). False when there is no such entry.
            /// </summary>
            bool discard_at_cursor(bool afterUndo);

            /// <summary>
            /// Removes every entry from the cursor up (the redo tail), with the same bookkeeping as discard_at_cursor
            /// (the bytes they held, one revision step when anything went). history.undo calls it after applying an
            /// entry that cannot be redone (undo_entry::redoable). Returns how many entries were removed.
            /// </summary>
            usize drop_redo_tail();

            /// <summary>
            /// Counts the entry an undo or redo has just applied anew: an undone or redone step moves files into the
            /// undo folder or out of it. When it needs more room than before and the limits are passed, the redo steps
            /// furthest from the cursor go first (the undone entry itself can be the last of them), then the oldest
            /// undo steps. Returns how many redo steps were removed.
            /// </summary>
            usize settle_step(bool afterUndo);

            /// <summary>
            /// Immediately after a popped step failed without changing anything, put the cursor back and
            /// return true. A second consecutive failure in the same direction discards the step and returns
            /// false so history can continue. Any intervening change to the entries or cursor resets the retry.
            /// </summary>
            [[nodiscard]] bool keep_failed_step(bool afterUndo);

            void set_frozen(bool frozen) noexcept {
                mFrozen = frozen;
            }

            [[nodiscard]] bool frozen() const noexcept {
                return mFrozen;
            }

            [[nodiscard]] bool can_undo() const noexcept {
                return mCursor > 0;
            }

            [[nodiscard]] bool can_redo() const noexcept {
                return mCursor < mEntries.size();
            }

            /// <summary>
            /// Changes the budget of the entries' memory and evicts the oldest entries until it holds.
            /// </summary>
            void set_byte_budget(usize bytes) noexcept;

            /// <summary>
            /// Changes the limit of what the entries hold in memory and on disk together, and evicts the oldest
            /// entries until it holds.
            /// </summary>
            void set_size_limit(u64 bytes) noexcept;

            /// <summary>
            /// Changes the depth cap and evicts the oldest entries until it holds (at least 1).
            /// </summary>
            void set_max_depth(usize depth) noexcept;

            [[nodiscard]] usize byte_budget() const noexcept {
                return mByteBudget;
            }

            [[nodiscard]] u64 size_limit() const noexcept {
                return mSizeLimit;
            }

            [[nodiscard]] usize max_depth() const noexcept {
                return mMaxDepth;
            }

            /// <summary>
            /// Approximate bytes currently held in memory.
            /// </summary>
            [[nodiscard]] usize byte_size() const noexcept {
                return mBytes;
            }

            /// <summary>
            /// Bytes of the files the entries keep in the session's undo folder.
            /// </summary>
            [[nodiscard]] u64 disk_size() const noexcept {
                return mDiskBytes;
            }

            /// <summary>
            /// byte_size() and disk_size() together: what size_limit() limits.
            /// </summary>
            [[nodiscard]] u64 total_size() const noexcept {
                return u64{mBytes} + mDiskBytes;
            }

            /// <summary>
            /// Every entry, oldest first (entries below cursor() are undoable).
            /// </summary>
            [[nodiscard]] std::vector<const undo_entry *> entries() const;

            [[nodiscard]] usize cursor() const noexcept {
                return mCursor;
            }

            [[nodiscard]] usize size() const noexcept {
                return mEntries.size();
            }

            /// <summary>
            /// Counts every change of the entries or the cursor: a push, a record coalesced into the top entry, an
            /// undo, a redo, a discard, an eviction and clear(). A view that follows the stack compares it, as the
            /// cursor and the size alone stay the same when an edit at the depth cap evicts the oldest entry.
            /// </summary>
            [[nodiscard]] u64 revision() const noexcept {
                return mRevision;
            }

            /// <summary>
            /// Forgets every entry and every open transaction, and deletes the files they keep.
            /// </summary>
            void clear();

            /// <summary>
            /// The memory an entry accounts for: its label, its command names and about what their arguments would
            /// take as JSON text. Nothing is written out for it.
            /// </summary>
            [[nodiscard]] static usize measure(const undo_entry &entry);

            /// <summary>
            /// measure(), and the bytes of the files the entry's requests keep on disk now, each file once.
            /// </summary>
            [[nodiscard]] static undo_size size_of(const undo_entry &entry);

        private:
            void push_entry(undo_entry entry);
            void evict();
            void drop_last_redo(bool expires);
            [[nodiscard]] bool is_over_size() const noexcept;
            void add_size(undo_entry &entry);
            void subtract_size(const undo_entry &entry);
            [[nodiscard]] undo_entry *find_transaction(u32 clientId) noexcept;
    };

    /// <summary>
    /// RAII transaction: begins in the constructor (inactive when a transaction is already open) and ends in
    /// the destructor.
    /// </summary>
    class CONJURE_API transaction_scope {
        private:
            undo_stack *mStack = nullptr;
            u32 mClientId = 0;
            bool mActive = false;

        public:
            transaction_scope(undo_stack &stack, std::string_view label, u32 clientId);
            ~transaction_scope();

            transaction_scope(const transaction_scope &) = delete;
            transaction_scope &operator=(const transaction_scope &) = delete;

        public:
            [[nodiscard]] bool active() const noexcept {
                return mActive;
            }

            /// <summary>
            /// Ends the transaction now; the destructor then does nothing.
            /// </summary>
            void end();
    };
}
