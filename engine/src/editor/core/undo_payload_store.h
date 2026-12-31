#pragma once

#include "conjure/core/file_lock.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"

#include <array>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The files undo keeps on disk instead of in memory (docs/design/04_editor.md D3, F756). They lie in
// <project>/.conjure/undo/s<process>-<8 hex digits>/, one folder per editor session, which a lock file marks as in use.
// The folder goes when the store does; one a crashed editor left goes when the project is opened next on the same
// computer. It says which one that was: another computer that shares the project may not see the lock.
//
// A file is moved in when a command takes it out of the project, and moved back when a step brings it back: the disk
// holds it once, and on the project's own drive a move takes no time, whatever the size. A payload is therefore a place
// for one file, empty while the file is in the project. The requests of the undo step that name it hold it.
//
// Deleting such a file is always an act of its own (undo_payload::expire, discard): the undo limits push its step
// out, the history is cleared or starts anew, a new edit drops the redo steps, the editor closes, or the project has
// the file again. A payload that goes in any other way, because a step failed for example, moves its file to
// <project>/.conjure/recovered/ under its own name and says so in the Console. Nothing in the editor removes a file
// from there. A file that cannot be moved there gets a name in the session's folder that no clean-up deletes, and every
// later one tries again.

namespace conjure::editor {

    /// <summary>
    /// What an undo step needs the file of a payload for.
    /// </summary>
    enum class undo_payload_use : u8 {
        UNDO,   // to be undone: the change and its redo move the file in, the undo moves it out
        REDO,   // to be redone: the undo moves the file in, the redo moves it out
        COPY    // to be undone, and the redo does not bring the file again: it stays in, the undo copies it out
    };

    /// <summary>
    /// What became of a payload's file (undo_payload_store::state_of).
    /// </summary>
    enum class undo_file_state : u8 {
        INTACT,         // it is there, in the size it was stored with, or its contents are in memory
        GONE,           // the file is not there, and the project's folder answers
        CHANGED,        // something else has the file's name, or another program wrote on it
        UNREACHABLE     // nobody can tell: the drive or the share does not answer
    };

    /// <summary>
    /// What a store and its payloads share, so that a payload can rescue its file.
    /// </summary>
    struct undo_session;

    /// <summary>
    /// The place of one file in the session's undo folder. Destroying the last handle moves a file it still has to the
    /// project's .conjure/recovered folder, with a WARN, unless expire() was called. Main thread only, like the store
    /// that makes and fills it.
    /// </summary>
    class undo_payload {
        private:
            std::shared_ptr<undo_session> mSession = {};
            std::filesystem::path mFile = {};       // set while the file is stored
            std::string mName = "";                 // "0000000000000001.tmp"
            std::string mAsset = "";                // "assets://props/stone.png"
            std::optional<std::vector<std::byte>> mMemory = std::nullopt;   // undo_payload_store::remember
            std::optional<u64> mContents = std::nullopt;
            u64 mByteSize = 0;
            undo_payload_use mUse = undo_payload_use::UNDO;
            bool mCopied = false;
            bool mExpired = false;

            friend class undo_payload_store;

        public:
            undo_payload(
              std::shared_ptr<undo_session> session,
              std::string name,
              std::string_view asset,
              undo_payload_use use
            );
            ~undo_payload();

            undo_payload(const undo_payload &) = delete;
            undo_payload &operator=(const undo_payload &) = delete;

        public:
            /// <summary>
            /// The name a request's arguments give (undo_payload_store::find).
            /// </summary>
            [[nodiscard]] std::string_view name() const noexcept {
                return mName;
            }

            /// <summary>
            /// The asset path of the file, for messages; a rescued file gets its last part as its name.
            /// </summary>
            [[nodiscard]] std::string_view asset() const noexcept {
                return mAsset;
            }

            [[nodiscard]] undo_payload_use use() const noexcept {
                return mUse;
            }

            /// <summary>
            /// False while the file is in the project, and when it could not be kept.
            /// </summary>
            [[nodiscard]] bool stored() const noexcept {
                return !mFile.empty();
            }

            /// <summary>
            /// Whether undo_payload_store::give_back has something to give: the file, or its contents in memory.
            /// </summary>
            [[nodiscard]] bool holds_contents() const noexcept {
                return stored() || mMemory.has_value();
            }

            /// <summary>
            /// The bytes it takes in the undo folder: 0 while it is not stored.
            /// </summary>
            [[nodiscard]] u64 byte_size() const noexcept {
                return mByteSize;
            }

            /// <summary>
            /// Whether undo_payload_store::take() copied the file that is stored, so that the original was still in its
            /// place then. One it moved exists nowhere else.
            /// </summary>
            [[nodiscard]] bool copied() const noexcept {
                return stored() && mCopied;
            }

            /// <summary>
            /// The number of the contents it has or had last (undo_payload_store::contents_at): give_back() notes the
            /// file under it.
            /// </summary>
            [[nodiscard]] std::optional<u64> contents() const noexcept {
                return mContents;
            }

            /// <summary>
            /// Whoever takes a file out of the project says which contents it has: by the time it gets here it may have
            /// another name, and another file its place. undo_payload_store::take() keeps the number.
            /// </summary>
            void set_contents(u64 contents) noexcept {
                mContents = contents;
            }

            /// <summary>
            /// The undo step is over by an act of its own: the last handle now deletes the file.
            /// </summary>
            void expire() noexcept {
                mExpired = true;
            }

            /// <summary>
            /// Deletes the file at once, if it has one: the project has the same contents.
            /// </summary>
            void discard() noexcept;

            /// <summary>
            /// Moves the file, if it has one, to the project's .conjure/recovered folder, as the last handle does.
            /// </summary>
            void rescue();
    };

    /// <summary>
    /// Makes the project's .conjure folder, which holds what the editor keeps for this machine alone (undo files, the
    /// import cache, the agents' tokens), with a .gitignore that keeps all of it out of the game's repository. A
    /// .gitignore that is there stays as it is. IO_ERROR when the folder cannot be made.
    /// </summary>
    [[nodiscard]] core::result<void> make_state_folder(const std::filesystem::path &projectRoot);

    /// <summary>
    /// A free name beside 'path' for contents that take its place once they are complete. Every scan passes such a file
    /// over.
    /// </summary>
    [[nodiscard]] std::string name_beside(std::string_view path);

    /// <summary>
    /// Renames the complete file at 'beside' to 'path' of 'files', where nothing may be, and removes it when that
    /// fails.
    /// </summary>
    [[nodiscard]] core::result<void> place_beside(
      core::vfs::file_system &files,
      std::string_view beside,
      std::string_view path
    );

    /// <summary>
    /// Whether the file at 'path' of 'files' is one nobody may write. A replacement refuses such a file, which a
    /// move would not. False for a file system that is no folder on disk.
    /// </summary>
    [[nodiscard]] bool is_read_only_file(const core::vfs::file_system &files, std::string_view path);

    /// <summary>
    /// Which file is at 'path' of 'files' and which state of it, without reading it. std::nullopt when nothing is
    /// there or it cannot be told, and for a file system that is no folder on disk.
    /// </summary>
    [[nodiscard]] std::optional<core::vfs::native_file_identity> identify_file(
      const core::vfs::file_system &files,
      std::string_view path
    );

    /// <summary>
    /// After a deletion that failed: deletes the file of 'payload' when nobody can need it, because take() has copied
    /// it and the original is seen at 'path' of 'files' in the same size. False, with nothing done, when that is not
    /// certain, also when the place cannot be looked at. The payload's file may then be the only one there is.
    /// </summary>
    [[nodiscard]] bool discard_if_redundant(
      undo_payload &payload,
      core::vfs::file_system &files,
      std::string_view path
    );

    class undo_payload_store {
        public:
            static constexpr usize INLINE_LIMIT = 1 * MIB;      // of one request: more goes to files
            static constexpr usize REMEMBERED_FILE_LIMIT = 16 * KIB;    // of one file (remember)
            static constexpr usize REMEMBERED_LIMIT = 1 * MIB;          // of the session
            static constexpr usize REMEMBERED_COUNT = 256;              // of the session

        private:
            /// <summary>
            /// A file as the editor put it in its place, or saw it there, and the number of its contents.
            /// </summary>
            struct placed_file {
                core::vfs::native_file_identity identity = {};
                u64 contents = 0;
            };

            /// <summary>
            /// What tells a file from any other, whatever its name: its volume and its id there.
            /// </summary>
            using file_key = std::array<u64, 3>;

            [[nodiscard]] static file_key file_key_of(const core::vfs::native_file_identity &identity) noexcept {
                return {identity.volume, identity.file[0], identity.file[1]};
            }

            std::filesystem::path mProject = {};    // empty without a project
            std::shared_ptr<undo_session> mSession = {};
            std::weak_ptr<std::string> mDuplicateProgress = {};
            core::file_lock mLock = {};             // on the session folder's lock file
            std::unordered_map<std::string, std::weak_ptr<undo_payload>> mLive = {};    // by name
            usize mPruneAt = 64;                    // how many of them let reserve() drop those that are gone
            std::deque<std::weak_ptr<undo_payload>> mRemembered = {};       // the oldest first
            std::unordered_map<std::string, placed_file> mPlaced = {};      // by the path on disk (note_placed)
            std::map<file_key, std::string> mPlaces = {};       // the path in mPlaced where a file was noted last
            u64 mNextIndex = 1;

        public:
            /// <summary>
            /// Removes the folders that editors of this computer which are gone left in the project's undo folder, with
            /// a line in the log, and creates nothing. A file such an editor was moving when it ended is rescued. An
            /// empty 'projectRoot' makes a store that is not available.
            /// </summary>
            explicit undo_payload_store(const std::filesystem::path &projectRoot);

            /// <summary>
            /// Removes the session's folder with the files in it.
            /// </summary>
            ~undo_payload_store();

            /// <summary>Finish this session before reopening a project, leaving pending moves for startup.</summary>
            void close_session();

            undo_payload_store(const undo_payload_store &) = delete;
            undo_payload_store &operator=(const undo_payload_store &) = delete;

        public:
            /// <summary>
            /// False without a project: undo then keeps everything in memory.
            /// </summary>
            [[nodiscard]] bool available() const noexcept {
                return !mProject.empty();
            }

            /// <summary>
            /// Makes the session's folder unless it is there with its lock file. IO_ERROR naming it and the cause when
            /// it cannot be made; the next call tries again.
            /// </summary>
            [[nodiscard]] core::result<void> prepare();

            /// <summary>The checked, locked session for an asset move and its recovery note.</summary>
            [[nodiscard]] core::result<std::filesystem::path> move_session();

            // Duplicate has exclusive use of its own slot while copying. Only one job per project.
            [[nodiscard]] std::shared_ptr<std::string> duplicate_progress() const {
                return mDuplicateProgress.lock();
            }

            void track_duplicate(const std::shared_ptr<std::string> &progress) {
                mDuplicateProgress = progress;
            }

            void set_copy_parked(undo_payload &slot, u64 bytes, bool parked);

            /// <summary>Repair interrupted moves before scanning. Deliver warnings once the Console is ready.</summary>
            [[nodiscard]] static core::result<bool> repair_moves(
              const std::filesystem::path &project,
              const std::filesystem::path &assets,
              std::vector<std::string> &warnings
            );

            /// <summary>
            /// Whether an editor that ended while it moved files left its note for repair_moves(). Only looks: neither
            /// this nor a store of the project touches the note, or the files it names.
            /// </summary>
            [[nodiscard]] static bool has_interrupted_move(const std::filesystem::path &project);

            /// <summary>Checks the route to the undo volume without creating a session.</summary>
            [[nodiscard]] core::result<void> check_folder(std::string_view path) const;

            /// <summary>
            /// Checks that the actual session can still receive a folder. Creates and removes an
            /// empty directory without reserving a slot. Only for the question and first execution.
            /// </summary>
            [[nodiscard]] core::result<void> prepare_folder();

            /// <summary>
            /// Moves a whole folder to one reserved slot, or returns it to its free name.
            /// 'path' is relative to the project. Never copies and never replaces an occupant.
            /// </summary>
            [[nodiscard]] core::result<void> move_folder(
              undo_payload &payload,
              std::string_view path,
              u64 bytes,
              bool restore
            );

            /// <summary>
            /// A new, empty payload for the file of 'asset' (undo_payload::asset). Touches no file.
            /// </summary>
            [[nodiscard]] std::shared_ptr<undo_payload> reserve(undo_payload_use use, std::string_view asset);

            /// <summary>
            /// The payload of that name while a request holds it; null for any other name. The text is compared, never
            /// made into a path.
            /// </summary>
            [[nodiscard]] std::shared_ptr<undo_payload> find(std::string_view name) const;

            /// <summary>
            /// Whether give_back() has something to give, and why not. A payload without a file is GONE.
            /// </summary>
            [[nodiscard]] undo_file_state state_of(const undo_payload &payload) const;

            [[nodiscard]] bool is_intact(const undo_payload &payload) const {
                return state_of(payload) == undo_file_state::INTACT;
            }

            /// <summary>
            /// Keeps 'bytes', the contents of a small file that is in the project, in memory as well: the redo of an
            /// import then works even if the file was deleted outside the editor, before the undo could keep it. Only
            /// the files remembered last stay (the limits above); nothing for one above REMEMBERED_FILE_LIMIT.
            /// </summary>
            void remember(const std::shared_ptr<undo_payload> &payload, std::vector<std::byte> bytes);

            /// <summary>
            /// Writes 'bytes' as the payload's file; one it has is rescued. IO_ERROR, the payload then empty, when the
            /// file cannot be written.
            /// </summary>
            [[nodiscard]] core::result<void> store(undo_payload &payload, std::span<const std::byte> bytes);

            /// <summary>
            /// Moves the file at 'path' of 'files' into the payload (one it has is rescued) and answers true. When it
            /// cannot be moved (the assets are on another drive, or it is a link) it is copied, and the answer is
            /// false: the caller removes the original. A COPY payload that has its file keeps it: false, with nothing
            /// done. A payload that knows no number of the contents yet (set_contents) gets the noted one of the file,
            /// or a new one. IO_ERROR, the original untouched and the payload empty, when it can neither be moved nor
            /// copied.
            /// </summary>
            [[nodiscard]] core::result<bool> take(
              undo_payload &payload,
              core::vfs::file_system &files,
              std::string_view path
            );

            /// <summary>
            /// Moves the payload's file to 'path' of 'files', where nothing may be. A COPY payload's file is copied, as
            /// is one that belongs on another drive, which then goes from the undo folder: the copy has reached the
            /// drive by then. IO_ERROR, the file still in the payload and nothing at 'path', when it cannot; also when
            /// the payload has no intact file (state_of).
            /// </summary>
            [[nodiscard]] core::result<void> give_back(
              undo_payload &payload,
              core::vfs::file_system &files,
              std::string_view path
            );

            /// <summary>
            /// The slow part of a give_back() to a 'path' that still has a file, so that its place is empty only
            /// between two renames: writes the copy beside 'path' and answers where it is, for place_copy(). "" when
            /// give_back() will move the file.
            /// </summary>
            /// <summary>
            /// The bytes of the file 'payload' has, which stays where it is. IO_ERROR naming the asset at 'path' when
            /// the file is gone, another program changed it, or the undo folder cannot be reached.
            /// </summary>
            [[nodiscard]] core::result<std::vector<std::byte>> read(
              const undo_payload &payload,
              std::string_view path
            ) const;

            [[nodiscard]] core::result<std::string> copy_beside(
              const undo_payload &payload,
              core::vfs::file_system &files,
              std::string_view path
            );

            /// <summary>
            /// The end of a give_back() that copy_beside() began: renames the copy at 'beside' to 'path', where nothing
            /// may be. IO_ERROR, the copy removed, when it cannot.
            /// </summary>
            [[nodiscard]] core::result<void> place_copy(
              undo_payload &payload,
              core::vfs::file_system &files,
              std::string_view beside,
              std::string_view path
            );

            /// <summary>
            /// Notes that the editor itself has just put the file at 'path' of 'files' there, with contents of the
            /// number 'contents': the one they had before, or their hash for new contents that were in memory. A note
            /// of the same file under a name it no longer has goes. To be called after every write of an
            /// asset's source that history can undo, because several steps may know one file, and each undo and redo of
            /// any of them writes it anew. give_back() does so itself.
            /// </summary>
            void note_placed(const core::vfs::file_system &files, std::string_view path, u64 contents);

            /// <summary>
            /// The number of the contents that the file at 'path' of 'files' has now: the noted one while the file is
            /// as it was noted, otherwise a new one, which is noted. So a file too large to read is told from another
            /// one, and from itself once it has changed.
            /// </summary>
            [[nodiscard]] u64 contents_at(const core::vfs::file_system &files, std::string_view path);

            /// <summary>
            /// The noted number of the contents of the file at 'path' of 'files', by the rule of is_placed() without
            /// 'strict', also when the file was noted under another name. std::nullopt when nothing is noted that
            /// fits it.
            /// </summary>
            [[nodiscard]] std::optional<u64> noted_contents(
              const core::vfs::file_system &files,
              std::string_view path
            ) const;

            /// <summary>
            /// Whether the file at 'path' of 'files' is noted there with the contents 'contents' and was not written to
            /// since: told from size, write time and file id, without reading it. 'strict' is for a caller that can
            /// compare the contents otherwise: then any change of the file makes it false, so that a write whose time
            /// was set back is not missed, and so does a volume that does not tell when a file changed. An error when
            /// the file cannot be looked at.
            /// </summary>
            [[nodiscard]] core::result<bool> is_placed(
              const core::vfs::file_system &files,
              std::string_view path,
              u64 contents,
              bool strict
            ) const;

        private:
            [[nodiscard]] core::result<std::string> write_beside(
              const undo_payload &payload,
              core::vfs::file_system &files,
              std::string_view path
            );
            [[nodiscard]] core::result<void> make_session();
            void note_move(const undo_payload &payload) const;
            [[nodiscard]] bool file_is_intact(const undo_payload &payload) const;
            [[nodiscard]] std::filesystem::path file_of(const undo_payload &payload) const;
            [[nodiscard]] core::result<bool> visit_dead_sessions(
              const std::filesystem::path &assets,
              std::vector<std::string> *startupWarnings = nullptr
            ) const;

            friend class undo_move_scope;
    };

    /// <summary>
    /// While one lives, a note in the undo folder names the files that are moved in and out of it. Should the editor
    /// end before it does, the next start rescues those files: the command that moved them did not get to its end. The
    /// dispatcher holds one around each command; the store opens its own around a move outside of any.
    /// </summary>
    class undo_move_scope {
        private:
            std::shared_ptr<undo_session> mSession = {};

        public:
            explicit undo_move_scope(const undo_payload_store &store);
            ~undo_move_scope();

            undo_move_scope(const undo_move_scope &) = delete;
            undo_move_scope &operator=(const undo_move_scope &) = delete;
    };
}
