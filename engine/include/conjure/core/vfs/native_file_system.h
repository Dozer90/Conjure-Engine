#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace conjure::core::vfs {

    /// <summary>
    /// A directory on disk exposed as a file_system. Every path is resolved under the root;
    /// anything that would escape it ("../x", "/../x", "C:/x", "//server/x") is PERMISSION_DENIED.
    /// Stateless apart from the root, so one instance may be used from any number of threads.
    /// Files are read through handles that share deletion, so an open reader never makes a
    /// write_file_atomic, rename or remove of the same file fail. write_file_atomic is durable:
    /// the new contents are flushed to the storage device (FlushFileBuffers, fsync) before they
    /// replace the old ones, at the cost of one device flush per call. Two limits: a volume whose
    /// driver has no flush at all still takes the write, without this guarantee, and logs one
    /// warning per process; on macOS the flush is fsync, which hands the data to the drive without
    /// waiting for the drive's own write cache, so the guarantee there is only as strong as that
    /// cache. Neither write_file_atomic nor a rename onto an existing file replaces a read-only file
    /// (IO_FAILURE, as write_native_file_atomic describes).
    /// </summary>
    class CONJURE_API native_file_system final : public file_system {
        private:
            std::filesystem::path mRoot = {};
            bool mReadOnly = false;

        public:
            /// <summary>
            /// Wraps 'rootPath'. The directory does not have to exist yet: the first write
            /// creates it. A read-only instance rejects every mutating call.
            /// </summary>
            explicit native_file_system(std::filesystem::path rootPath, bool readOnly = false);
            ~native_file_system() override;

        public:
            /// <summary>
            /// The root every path is resolved against, as given to the constructor (lexically
            /// normalised, without a trailing separator).
            /// </summary>
            [[nodiscard]] const std::filesystem::path &root() const noexcept {
                return mRoot;
            }

            /// <summary>
            /// The on-disk path a backend-relative path maps to; "" and "/" map to the root itself.
            /// Checked exactly like every file method: a path that would leave the root ("../x",
            /// "/../x", "C:/x", "//server/x") is PERMISSION_DENIED, so the result is always the
            /// root or below it and is safe to hand to code outside the file system (a process, a
            /// dynamic library). Purely lexical: the path does not have to exist, and a read-only
            /// instance maps paths like any other. On Windows a path beyond the classic length
            /// limit, or one with a name that is not portable (path_utils::is_portable_name), comes
            /// back in the extended-length form, the one that addresses it.
            /// </summary>
            [[nodiscard]] result<std::filesystem::path> to_native(std::string_view path) const;

            [[nodiscard]] result<std::vector<std::byte>> read_file(std::string_view path) override;
            [[nodiscard]] result<void> write_file(std::string_view path, std::span<const std::byte> data) override;
            /// <summary>
            /// Writes in pieces of at most 'limit' bytes. The callback gets the cumulative byte count after
            /// each piece. Returning false stops with CANCELLED. Use a temporary path as a prefix may remain.
            /// </summary>
            [[nodiscard]] result<void> write_file_in_pieces(
              std::string_view path,
              std::span<const std::byte> data,
              usize limit,
              const std::function<bool(usize)> &progress
            );
            [[nodiscard]] result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override;
            [[nodiscard]] result<file_stat> stat(std::string_view path) override;
            [[nodiscard]] result<void> enumerate(
              std::string_view directory,
              enumerate_flags flags,
              const enumerate_callback &callback
            ) override;
            [[nodiscard]] result<void> rename(std::string_view from, std::string_view to) override;
            [[nodiscard]] result<void> remove(std::string_view path) override;
            [[nodiscard]] result<void> remove_all(std::string_view path) override;
            [[nodiscard]] result<void> create_directories(std::string_view path) override;
            [[nodiscard]] result<std::unique_ptr<file>> open_read(std::string_view path) override;
            [[nodiscard]] bool is_read_only() const noexcept override;

        private:
            /// <summary>
            /// Maps a path that resolve_backend_path already accepted (normalised, relative, inside
            /// the root) to its on-disk path. Unchecked: only the checked entry points call it.
            /// </summary>
            [[nodiscard]] std::filesystem::path native_path_of(std::string_view relative) const;
            [[nodiscard]] result<std::filesystem::path> resolve(std::string_view path) const;
            [[nodiscard]] result<std::filesystem::path> resolve_writable(std::string_view path) const;
            [[nodiscard]] result<void> write_bytes(
              const std::filesystem::path &nativePath,
              std::string_view displayPath,
              std::span<const std::byte> data,
              usize limit,
              const std::function<bool(usize)> &progress
            ) const;
    };

    /// <summary>
    /// Copies a regular file to an owned staging path in an existing directory. Reports bytes done
    /// and total before copying and after each MiB or final fraction. Returning false stops with
    /// CANCELLED. A failure may leave a partial copy. A successful copy preserves execution permissions.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> copy_native_file_in_pieces(
      const std::filesystem::path &source,
      const std::filesystem::path &destination,
      const std::function<bool(u64, u64)> &progress
    );

    /// <summary>
    /// Replaces the file at the on-disk path 'path' with 'data' in one step, the way
    /// native_file_system::write_file_atomic does inside its root: the data goes into a new file beside 'path'
    /// ("&lt;name&gt;.tmp-&lt;uuid&gt;") that is flushed to the storage device (FlushFileBuffers, fsync) and
    /// then renamed over 'path'. After a failure, a crash or a power cut the path holds the old contents (none,
    /// for a file that did not exist) or the new ones, never a part. The cost is one device flush per call. The
    /// limits of write_file_atomic's flush apply: a volume whose driver has no flush at all takes the write
    /// without the guarantee and logs one warning per process, and on macOS fsync does not wait for the drive's
    /// own write cache. Missing parent directories are created. A relative path is resolved against the working
    /// directory, and a bare file name is written there. No VFS rule applies: the path is not normalised,
    /// confined to a root or checked for portable names; the caller owns it. INVALID_ARGUMENT, with nothing
    /// written, for an empty path, a path that ends in a separator and a directory at the path (a symbolic link
    /// to a directory counts as one); IO_FAILURE for everything else (a parent that is a file, a refused open,
    /// write, flush or rename). Every message names the file: the path as given, except a refused rename's, which
    /// names it in the form handed to the system ("./save.json" for a bare name; on Windows the extended-length
    /// form, "//?/C:/...", where the path needed or already had it) beside the temporary. A failure removes the
    /// new file again; should that removal fail as well, it stays beside 'path'.
    ///
    /// Replacing is not writing through. A read-only file is not replaced on any platform (IO_FAILURE naming the
    /// file "read-only", the file and the folder left as they were): on POSIX a regular file whose mode has
    /// no write bit for anyone, whoever the process runs as (root included), on Windows a file with the read-only
    /// attribute. POSIX: the file at 'path' afterwards is a new one with mode 0666 less the umask; the old file's
    /// custom mode, access control lists, extended attributes and hard links are not kept; a symbolic link to a
    /// file (or a dangling one) at 'path' is replaced by a regular file and the file it named is not written,
    /// whatever its mode. Windows: a file that another program holds open without sharing deletion is not
    /// replaced either (IO_FAILURE); the new file takes the access control list the folder hands down, not the
    /// old file's.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> write_native_file_atomic(
      const std::filesystem::path &path,
      std::span<const std::byte> data
    );

    /// <summary>
    /// What an entry on disk is by itself, a link not followed: list_native_directory reports it.
    /// </summary>
    enum class native_entry_kind : u8 {
        REGULAR_FILE,
        DIRECTORY,
        // A symbolic link (to a file or a folder, whether or not that still exists) or, on Windows, a junction.
        LINK,
        // Anything else: a device, a pipe, a socket, or an entry whose kind could not be read.
        OTHER,
    };

    /// <summary>
    /// One entry of an on-disk folder: its path (the folder as given to list_native_directory, then the
    /// entry's name) and its kind.
    /// </summary>
    struct native_entry {
        std::filesystem::path path = {};
        native_entry_kind kind = native_entry_kind::OTHER;
    };

    /// <summary>
    /// The entries directly in the folder at the on-disk path 'directory', in the order the operating system
    /// lists them, without "." and "..", each with its own kind: a link is reported as LINK and never
    /// followed, so a link to a folder is not listed as a folder. 'directory' itself may be a link to a
    /// folder, whose entries are listed. No VFS rule applies: the path is not normalised or confined to a
    /// root; the caller owns it. On Windows a path beyond the classic length limit is read in the
    /// extended-length form, and the entries still carry the form given. NOT_FOUND when nothing is at
    /// 'directory'; IO_FAILURE naming it when it is not a folder or cannot be read. A path that goes through
    /// a file (a file where one of its folders should be) is reported as each system reports it: NOT_FOUND on
    /// Windows, IO_FAILURE on POSIX.
    /// </summary>
    [[nodiscard]] CONJURE_API result<std::vector<native_entry>> list_native_directory(
      const std::filesystem::path &directory
    );

    /// <summary>
    /// What is at the on-disk path 'path' itself: a link is reported as LINK and not followed, a broken one too.
    /// NOT_FOUND only when the operating system says that nothing is there; whatever keeps it from looking (a drive or
    /// a share that does not answer, a folder that refuses it) is IO_FAILURE. No VFS rule applies: the path is not
    /// normalised or confined to a root; the caller owns it.
    /// </summary>
    [[nodiscard]] CONJURE_API result<native_entry_kind> native_kind_of(const std::filesystem::path &path);

    /// <summary>
    /// Makes the one folder 'path' names, whose parent must exist. ALREADY_EXISTS when anything has the name, so
    /// whoever gets success made the folder and may remove it again. The path rules of native_kind_of apply.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> create_native_directory(const std::filesystem::path &path);

    /// <summary>
    /// What remove_native_entry does about a read-only file, and on POSIX about a folder its owner may not change.
    /// </summary>
    enum class read_only_files : u8 {
        // The operating system decides: some versions of Windows end the removal at such a file, POSIX at the first
        // entry in such a folder (IO_FAILURE).
        REFUSE,
        // Windows: the attribute is cleared and the file removed. POSIX: the folder's owner gets every right on it,
        // and what is in it is removed.
        REMOVE,
    };

    /// <summary>
    /// Removes the entry at the on-disk path 'path' and, for a folder, everything in it, deepest first. A link (a
    /// symbolic link, a junction on Windows, a broken one too) is removed as a link: what it points at stays, and a
    /// link met inside a folder is never followed either. Nothing at 'path' is success. The first entry that cannot be
    /// removed (on Windows, a file another program holds open without sharing deletion; on POSIX, one in a folder
    /// without write permission, see 'readOnly') ends it with IO_FAILURE whose message names that entry and the
    /// operating system's reason ("remove '&lt;entry&gt;': ..."; "list '&lt;folder&gt;': ..." for a folder that cannot
    /// be read); what was removed before it stays removed, nothing after it is touched. Messages name entries in the
    /// form given (the path, then the names below it; never the extended-length form), with '/' separators. Each link
    /// is judged when the walk reaches it, so the removal is not safe against another program that replaces a folder in
    /// the tree with a link while it runs: what that link points at would then be removed. No VFS rule applies: the
    /// path is not normalised or confined to a root; the caller owns it. INVALID_ARGUMENT, with nothing removed, for a
    /// path that names no entry: an empty one, one that ends in a separator, and one whose last part is "." or "..".
    /// 'readOnly' says what happens to a read-only file on Windows, where some versions refuse to delete one, and to
    /// what is in a folder without its owner's write permission on POSIX, where a file's own mode never matters.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> remove_native_entry(
      const std::filesystem::path &path,
      read_only_files readOnly = read_only_files::REFUSE
    );

    /// <summary>
    /// Moves the entry at the on-disk path 'from' (a file, a folder with what is in it, or a link, which moves as a
    /// link whether or not it names anything) to 'to' on the same volume, creating the folders above 'to'. Nothing is
    /// ever replaced or copied. Windows: a program that has the entry open without sharing deletion prevents the move,
    /// and so does one that has anything below a folder open; since a virus scanner or an indexer does that for a
    /// moment, the move is tried again for about half a second. No VFS rule applies: the paths are not normalised or
    /// confined to a root, and their names not checked; the caller owns them. NOT_FOUND when nothing is at 'from',
    /// ALREADY_EXISTS when anything is at 'to', a broken link too (where a POSIX system or drive has no rename that
    /// spares what is there, NFS for example, a file that another program puts there between that look and the move is
    /// replaced), IO_FAILURE for everything else, another volume included. Nothing has moved after an error.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> move_native_entry(
      const std::filesystem::path &from,
      const std::filesystem::path &to
    );

    /// <summary>
    /// CHECK inspects the route and volume without writing. COMMIT moves a project entry.
    /// STORE also permits the ordinary rename fallback into a private, checked store slot.
    /// </summary>
    enum class native_move : u8 {
        CHECK,
        COMMIT,
        STORE,
    };

    /// <summary>
    /// Moves one entry between relative names below the trusted folder 'root'. No copy.
    /// The leaf may be a link. An absolute name, an empty name, "." or ".." or a parent link
    /// (including a junction) is INVALID_ARGUMENT. ALREADY_EXISTS at an occupied target.
    /// Parents below the trusted root must not cross a detectable mount boundary.
    /// CHECK allows missing destination parents and checks the nearest existing folder
    /// without creating anything. COMMIT and STORE require both parents. On systems without
    /// exclusive rename, only real directories and STORE may fall back to rename after checking
    /// the target again. A racing empty directory or a racing writer to a store slot may lose its name.
    /// Assumes no concurrent replacement of a checked parent with a link during the call.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> move_native_entry_below(
      const std::filesystem::path &root,
      const std::filesystem::path &from,
      const std::filesystem::path &to,
      native_move mode = native_move::COMMIT
    );

    /// <summary>
    /// ENTRY removes a single name, refusing a nonempty directory. TREE also removes the contents of
    /// real directories and allows undo cleanup to clear read-only files.
    /// </summary>
    enum class native_cleanup : u8 {
        ENTRY,
        TREE,
    };

    /// <summary>
    /// Cleans up a kept entry below a trusted root. The name rules of move_native_entry_below apply.
    /// Missing entries succeed. Links and junctions are removed as links. POSIX uses open parent
    /// directories. Windows rechecks the route before removal but cannot prevent a concurrent swap.
    /// Returns the first failure. Earlier removals stand.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> remove_native_entry_below(
      const std::filesystem::path &root,
      const std::filesystem::path &relative,
      native_cleanup how
    );

    /// <summary>
    /// Removes a relative entry below the trusted folder 'root', deepest first. The same parent and name
    /// rules as move_native_entry_below. Removes links and Windows junctions themselves. A missing entry
    /// is success. Stops at the first failure and names the entry. Earlier removals stand. Rechecks
    /// parents while walking, without locking them against concurrent replacement during a system call.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> remove_native_entry_below(
      const std::filesystem::path &root,
      const std::filesystem::path &relative
    );

    /// <summary>
    /// Has the operating system push the contents of the file at the on-disk path 'path', whoever wrote them, to its
    /// storage device (FlushFileBuffers, fsync): once this returns, a power cut no longer loses them. The file, its
    /// times included, stays as it is. The limits of write_file_atomic's flush apply: a volume whose driver has no
    /// flush at all is a success with one warning per process, and on macOS fsync does not wait for the drive's own
    /// write cache. The name is not flushed. Windows: a file that another program keeps from being written, as a virus
    /// scanner can for a moment, is tried again for about two seconds, and a read-only one is writable until this
    /// returns. A link stands for what it names. No VFS rule applies: the path is not normalised or confined to a root;
    /// the caller owns it. NOT_FOUND when nothing is at 'path'; IO_FAILURE naming it when it cannot be opened or the
    /// device reports an error.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> flush_native_file(const std::filesystem::path &path);

    /// <summary>
    /// Which file it is and which state of it, as far as that shows without reading it (identify_native_file).
    /// </summary>
    struct native_file_identity {
        u64 volume = 0;                     // the volume's serial number (Windows) or device number (POSIX)
        std::array<u64, 2> file = {};       // the file on that volume, subject to stableFileNumber below
        u64 size = 0;                       // bytes
        u64 writeTime = 0;                  // of the last write, in the operating system's own unit
        u64 changeTime = 0;                 // of the last change of any kind, which no program can set; 0 if unknown
        bool stableFileNumber = true;       // false for a legacy index that can change on a move (e.g. FAT)

        /// <summary>
        /// Whether both are the same file with the same size and write time. A move, a new hard link or an attribute
        /// changes changeTime alone, so it is left out.
        /// </summary>
        [[nodiscard]] bool same_file_and_time(const native_file_identity &other) const noexcept {
            return volume == other.volume && file == other.file && size == other.size && writeTime == other.writeTime;
        }
    };

    /// <summary>
    /// What tells the file at the on-disk path 'path' and its present state from another file and from a later state,
    /// however large it is. A program that sets the write time back after its write shows in 'changeTime' alone. A
    /// write within the resolution of the volume's times, two seconds on FAT, does not show; read the contents where
    /// that matters. A link stands for what it names. No VFS rule applies: the path is not normalised or confined to
    /// a root; the caller owns it. NOT_FOUND when nothing is at 'path'; IO_FAILURE naming it when it is no regular
    /// file or cannot be looked at.
    /// </summary>
    [[nodiscard]] CONJURE_API result<native_file_identity> identify_native_file(const std::filesystem::path &path);

    /// <summary>
    /// The identity of a directory itself for a guarded rename. Check links and mount boundaries
    /// separately. Moving the directory keeps its volume and file number. Editing its children
    /// can change its size and times.
    /// </summary>
    [[nodiscard]] CONJURE_API result<native_file_identity> identify_native_directory(const std::filesystem::path &path);

    /// <summary>
    /// Whether another program, or this one, holds the file at the on-disk path 'path' in a way that keeps it from
    /// being replaced or removed: ask before replacing a folder of files, rather than failing halfway. Windows: true
    /// while any handle to the file is open, whatever it shares, and while the file runs as a program or is loaded as
    /// a library; of a read-only file only the open handles are seen. POSIX: always false, since a file that is open
    /// or running there can be renamed and removed, and who uses it keeps the old contents. The file is opened for a
    /// moment and nothing in it changes, its times included. The answer holds for the moment of the call only. A
    /// link is judged itself, not what it names; a folder is never in use, whatever is open inside it. No VFS rule
    /// applies: the path is not normalised or confined to a root; the caller owns it. NOT_FOUND when nothing is at
    /// 'path'; IO_FAILURE when the file cannot be opened to look (an access control list that refuses it).
    /// </summary>
    [[nodiscard]] CONJURE_API result<bool> is_file_in_use(const std::filesystem::path &path);

    /// <summary>
    /// Writes 'data' to the file at the on-disk path 'path' so that only the user the process runs as may
    /// open it: the place for a secret that other accounts of the machine must not read. The data goes
    /// into a new file beside 'path' that is created with the restriction already in place (POSIX: mode
    /// 0600; Windows: an access control list that names that user alone, inherits nothing from the folder
    /// and makes the user the owner), and that file then takes the place of 'path' in one step. A reader
    /// therefore sees the old contents or the new ones, never a part, and what was at 'path' before (a
    /// file with wider permissions, a symbolic link) is replaced, not written through; a read-only file
    /// there is not replaced (IO_FAILURE, as at write_native_file_atomic). The folder must
    /// exist. 'path' must name a file: an empty path, one that ends in a separator and one that is a
    /// directory are INVALID_ARGUMENT, and nothing is created.
    ///
    /// Limits. UNSUPPORTED, with nothing written, when the volume cannot restrict a file to its owner:
    /// FAT and exFAT, and POSIX mounts whose owner and mode are fixed by mount options. Accounts the
    /// operating system lets pass any permission still read the file (root; on Windows administrators
    /// and backup operators). Access control lists beyond the mode bits are not examined on POSIX
    /// (macOS). The folder is the caller's business: an account that may write it can replace or delete
    /// the file, though not read it. The data is not flushed to the device, so a power cut may lose it.
    /// Every other failure is IO_FAILURE with the operating system's text. The data is written only once
    /// the restriction was checked on the new file, and a failure removes that file again; should the
    /// removal fail as well, it stays beside 'path' as "&lt;name&gt;.tmp-&lt;uuid&gt;", either holding
    /// none of the data or restricted to its owner.
    /// </summary>
    [[nodiscard]] CONJURE_API result<void> write_private_file(
      const std::filesystem::path &path,
      std::span<const std::byte> data
    );

    /// <summary>
    /// Whether the entry at the on-disk path 'path' is a regular file that only the user the process runs
    /// as may open, by the rule write_private_file establishes. POSIX: a regular file (a symbolic link is
    /// not followed and is never private) owned by the effective user with no permission bit for its
    /// group or for others. Windows: a file that is not a reparse point, on a volume that keeps access
    /// control lists, owned by the process user, whose list is protected from inheritance and holds
    /// nothing but entries allowing that user. The limits of write_private_file apply (privileged
    /// accounts, access control lists on POSIX). NOT_FOUND when nothing is at 'path', IO_FAILURE when the
    /// entry cannot be inspected. A file another user made private is IO_FAILURE on Windows, where it
    /// cannot be opened to look, and false on POSIX.
    /// </summary>
    [[nodiscard]] CONJURE_API result<bool> is_private_file(const std::filesystem::path &path);
}
