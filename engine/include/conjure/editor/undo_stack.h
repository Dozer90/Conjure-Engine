#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Undo as inverse commands (docs/design/04_editor.md D3, 2.2). An entry holds the inverses (applied in reverse
// by history.undo) and the replays (applied forwards by history.redo); the dispatcher records one entry per
// mutating command, or appends to the client's open transaction / the running batch. Depth 1024, about 256 MiB of
// arguments and 4 GiB with the files kept in the project's undo folder, coalescing of drag-style edits, frozen during
// play. A new step drops as many of the oldest as it needs. One that has no room even alone is never recorded: the
// dispatcher refuses its command, or runs it unrecorded and starts the history new; a group becomes a step per command.

namespace conjure::editor {

    /// <summary>Session handles and their verified successors, owned by this history.</summary>
    struct link_history;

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

    /// <summary>
    /// What became of a record or a step handed to the stack.
    /// </summary>
    enum class undo_push : u8 {
        IGNORED = 0,    // frozen, or nothing to record
        RECORDED,       // a step, or a part of one: coalesced into the top step, staged in an open transaction
        SPLIT,          // a group too large for one step: a step per command
        TOO_LARGE       // a command of it has no room even alone: the history started new after that command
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
        // true for an entry whose inverses do not depend on each other (the files of a drop): history.undo goes on past
        // one that fails, names what stayed, and then lets the redo steps go (dispatch_independent_inverses)
        bool independent = false;
        // Only while collecting commands, so a longer group name cannot put a step over the limit.
        std::vector<std::string> recordedLabels = {};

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
            friend class command_dispatcher;
            friend struct prefab_view;
            friend struct link_history;
            std::shared_ptr<link_history> mLinks = {};
            std::shared_ptr<link_history> mBeforePlay = {};
            bool mLinksTrimmed = false;     // no row came since the last trim, and no step that held identities went
            bool mEdited = false;
            bool mLimitLowered = false;     // during Play: the steps above the limit go at Stop

            editor_context *mContext = nullptr;   // bound for the dispatcher's lifetime, absent on a standalone stack
            std::deque<std::shared_ptr<undo_entry>> mEntries = {};
            std::vector<std::pair<u32, undo_entry>> mTransactions = {};    // one open transaction per client
            // An interrupted group keeps its label for the next edit, but no longer blocks Undo.
            std::vector<u32> mInterrupted = {};
            std::function<undo_source(u32)> mSourceOf = {};                 // a client's kind (set_source_resolver)
            usize mCursor = 0;                              // entries below the cursor can be undone
            std::weak_ptr<undo_entry> mSaved = {};          // never keep the entry or its files alive
            bool mSavedAtStart = false;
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
            /// replaces the old, the first inverse is kept) and the merged entry fits, otherwise pushed as a new entry
            /// after discarding the redo tail. Nothing is recorded while frozen.
            /// </summary>
            undo_push record(
              command_request replay,
              command_inverse inverse,
              std::string_view label,
              u32 clientId,
              u64 coalesceKey
            );

            /// <summary>
            /// Pushes a complete entry (a batch). Empty entries are ignored. One that does not fit becomes an entry per
            /// command, "<label> (1 of 3)", so when room is needed its own first commands go like any oldest step.
            /// </summary>
            undo_push push(undo_entry entry);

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
            /// Closes the client's transaction and pushes it when it recorded anything (push). INVALID_REQUEST
            /// when none is open.
            /// </summary>
            [[nodiscard]] core::result<undo_push> end_transaction(u32 clientId);

            /// <summary>
            /// Forget a drag that restored a number, a rotation or the same volume's size and offset. Require
            /// the sole staged pair to match in both directions and session. The transaction stays open.
            /// Ending it empty keeps the cursor, the redo tail, and both history budgets untouched.
            /// </summary>
            [[nodiscard]] bool discard_restored_step(u32 clientId, u64 coalesceKey);

            /// <summary>
            /// What the client's open transaction has recorded so far; null when none is open.
            /// </summary>
            [[nodiscard]] const undo_entry *transaction_of(u32 clientId) const noexcept;

            /// <summary>
            /// True while the client has an open transaction.
            /// </summary>
            [[nodiscard]] bool has_transaction(u32 clientId) const noexcept;

            /// <summary>
            /// Interrupts groups before a local history or scene command. Their labels survive until their clients
            /// end them, and their next edits start fresh steps.
            /// </summary>
            void split_client_groups() {
                order_edits(0);
            }

            /// <summary>
            /// Before a person replaces the scene or project, split client groups unless a local edit is still open.
            /// Returns false when that local edit must finish first.
            /// </summary>
            [[nodiscard]] bool prepare_local_change() {
                if (!has_transaction(0)) {
                    split_client_groups();
                }
                return !has_transaction(0);
            }

            /// <summary>
            /// Local Undo also takes back a client's edits before that client ends its group.
            /// </summary>
            [[nodiscard]] bool can_undo_locally() const noexcept;

            /// <summary>
            /// A client's pending edits will replace the redo steps when the group is interrupted.
            /// </summary>
            [[nodiscard]] bool can_redo_locally() const noexcept;

            /// <summary>
            /// True while a client has a transaction that has not yet been interrupted.
            /// </summary>
            [[nodiscard]] bool has_open_transaction() const noexcept {
                return mTransactions.size() != mInterrupted.size();
            }

            /// <summary>
            /// Moves the cursor for Undo or Redo and holds the command data through dispatch, even if
            /// the row leaves the history. Null if there is no such step. File ownership stays with the stack.
            /// </summary>
            [[nodiscard]] std::shared_ptr<const undo_entry> begin_replay(bool undo);

            /// <summary>
            /// A value snapshot of the entry to undo next (the cursor moves down); nullopt when nothing can be undone.
            /// </summary>
            [[nodiscard]] std::optional<undo_entry> pop_for_undo();

            /// <summary>
            /// A value snapshot of the entry to redo next (the cursor moves up); nullopt when nothing can be redone.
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
            /// entry that cannot be redone (a file it needs could not be kept). The files of a drop are deleted, being
            /// copies of what was dropped; one that may be the only copy is moved to .conjure/recovered. A deletion
            /// whose undo is still blocked, because something else has the place, is the only one to have its file: it
            /// becomes the next step to undo. So it does wherever else the redo tail goes. Returns how many entries
            /// left the redo tail.
            /// </summary>
            usize drop_redo_tail();

            /// <summary>
            /// Counts the entry an undo or redo has just applied anew: an undone or redone step moves files into the
            /// undo folder or out of it. When it needs more room than before and the limits are passed, the redo steps
            /// furthest from the cursor go first (the undone entry itself can be the last of them), then the oldest
            /// undo steps. A redone entry stays whatever its size until the next one is pushed: it can hold the only
            /// copy of a file, and nobody was asked. Returns how many redo steps were removed.
            /// </summary>
            usize settle_step(bool afterUndo);

            /// <summary>
            /// Immediately after a popped step failed without changing anything, put the cursor back and
            /// return true. A second consecutive failure in the same direction discards the step and returns
            /// false so history can continue. Any intervening change to the entries or cursor resets the retry.
            /// </summary>
            [[nodiscard]] bool keep_failed_step(bool afterUndo);

            /// <summary>
            /// Puts the cursor back after a popped step that had to wait: nothing changed, and it is no failed try, so
            /// the step stays however often this happens.
            /// </summary>
            void put_back_step(bool afterUndo);

            /// <summary>
            /// Suspends recording during Play. Only the objects present at snapshot time acquire
            /// their restored handles when recording resumes. A size limit lowered in between takes effect then.
            /// </summary>
            void set_frozen(bool frozen) noexcept;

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
            /// Changes the budget of the entries' memory and evicts entries until it holds: the oldest undo steps,
            /// then, with none left, the redo steps furthest from the cursor (a redo needs those before it). A budget
            /// that is not lower than before evicts nothing, also not a redone entry above it (settle_step).
            /// </summary>
            void set_byte_budget(usize bytes) noexcept;

            /// <summary>
            /// Changes the limit of what the entries hold in memory and on disk together, and evicts like
            /// set_byte_budget.
            /// </summary>
            void set_size_limit(u64 bytes) noexcept;

            /// <summary>
            /// Changes the depth cap (at least 1) and evicts like set_byte_budget.
            /// </summary>
            void set_max_depth(usize depth) noexcept;

            [[nodiscard]] usize byte_budget() const noexcept {
                return mByteBudget;
            }

            [[nodiscard]] u64 size_limit() const noexcept {
                return mSizeLimit;
            }

            /// <summary>
            /// The most memory one entry may take: byte_budget(), or size_limit() when that is less.
            /// </summary>
            [[nodiscard]] usize memory_budget() const noexcept;

            /// <summary>
            /// Whether an otherwise empty history could hold an entry of this size.
            /// </summary>
            [[nodiscard]] bool fits(const undo_size &size) const noexcept;

            /// <summary>
            /// set_max_depth() and set_size_limit() in one, as the user's settings give them.
            /// </summary>
            void set_limits(usize steps, u64 sizeBytes) noexcept;

            [[nodiscard]] usize max_depth() const noexcept {
                return mMaxDepth;
            }

            /// <summary>
            /// Approximate bytes currently held in memory.
            /// </summary>
            [[nodiscard]] usize byte_size() const noexcept;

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
                return u64{byte_size()} + mDiskBytes;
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
            /// Remember the current clean document, separating the next drag from the last saved edit.
            /// </summary>
            void mark_saved() noexcept;

            /// <summary>True at the saved step, never at the same depth on a different branch.</summary>
            [[nodiscard]] bool at_save_point() const noexcept;

            /// <summary>An edit outside this history can no longer be undone back to the saved document.</summary>
            void forget_save_point() noexcept;

            /// <summary>
            /// Forgets every entry and every open transaction, and deletes the files they keep.
            /// </summary>
            void clear();

            /// <summary>
            /// Forgets every entry and what open transactions recorded; those stay open. For a change that was not
            /// recorded: nothing from before it can be taken back correctly any more.
            /// </summary>
            void start_new();

            /// <summary>
            /// The memory an entry accounts for: its label, its command names and about what their arguments would
            /// take as JSON text. Nothing is written out for it.
            /// </summary>
            [[nodiscard]] static usize measure(const undo_entry &entry);

            /// <summary>
            /// measure(), and the bytes of the files the entry's requests keep on disk now, each file once.
            /// </summary>
            [[nodiscard]] static undo_size size_of(const undo_entry &entry);

            /// <summary>
            /// size_of() an entry of this one command.
            /// </summary>
            [[nodiscard]] static undo_size size_of(
              std::string_view label,
              const command_request &replay,
              const command_inverse &inverse
            );

        private:
            [[nodiscard]] std::shared_ptr<link_history> retained_links(
              usize first,
              std::span<const command_inverse> inverses,
              std::span<const command_request> replays
            ) const;
            [[nodiscard]] undo_size with_links(
              undo_size size,
              std::span<const command_inverse> inverses,
              std::span<const command_request> replays,
              bool keepTop = false
            ) const;
            void order_edits(u32 clientId);
            void trim_links();
            void drop_oldest();
            [[nodiscard]] usize steps_over_size() const;
            undo_push push_entry(undo_entry entry);
            void append(undo_entry entry);
            void evict(bool byDepth = true, bool bySize = true);
            void drop_last_redo(usize blockedAt, bool expires);
            [[nodiscard]] bool is_over_size() const noexcept;
            void add_size(undo_entry &entry);
            void subtract_size(const undo_entry &entry);
            void release_unused_links() noexcept;
            [[nodiscard]] bool has_client_edits() const noexcept;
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
