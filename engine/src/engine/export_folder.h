#pragma once

#include "conjure/core/file_lock.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The folder an export is written to until it is complete (docs/design/06_engine_loop.md 3.6): .conjure_export in the
// folder the user chose, so on the same drive, where the final move only renames. It holds
//
//   new/         the export being written
//   previous/    what the move put aside: the files of the earlier export, and others the new one replaces
//   state.json   marks the folder as an export's own and says how far it is: "writing", "moving" with what moves, or
//                "moved" once only the removal is left (state.json.ended where the drive had no room to write that).
//                A path in it that leaves the chosen folder makes the file unreadable: nothing is moved or removed
//   lock         held for as long as the export runs, so that no other export takes its folder for a leftover
//
// Whatever ends an export early, the chosen folder is as it was before: a failed move is undone at once, and that of a
// killed process by repair_interrupted_export() (conjure/engine/export.h) from the names in state.json. While that says
// "moving", nothing in previous/ is deleted, and the new files are on the storage device before it stops saying so: a
// power cut costs neither game. The undo takes a file out of the chosen folder only when it is the one the export
// wrote, by its size and write time, or equals the one in previous/, as after a person copied that back. When any other
// is in the way it changes nothing. The files are renamed one by one, on Windows the earlier ones too: it refuses to
// rename a folder while anything holds a file or a folder in it, and a virus scanner holds freshly written files, an
// Explorer window or a terminal the folders it shows, neither of which stops the rename of a file. Elsewhere the
// earlier folders go aside whole, which needs the right to change such a folder, not the ones in it.

namespace conjure::engine {

    inline constexpr std::string_view EXPORT_WORK_DIRECTORY = ".conjure_export";

    /// <summary>
    /// A file of the new export: its path relative to the chosen folder, and by what the undo knows it again. Both are
    /// 0 for a link.
    /// </summary>
    struct export_file {
        std::filesystem::path path = {};
        u64 size = 0;                       // bytes
        u64 writeTime = 0;                  // core::vfs::file_stat::writeTimeNanoseconds
    };

    /// <summary>
    /// What the final move does, in this order; every path is relative to the chosen folder.
    /// </summary>
    struct export_move {
        std::vector<std::filesystem::path> aside = {};      // renamed into previous/: files, links and whole folders
        std::vector<std::filesystem::path> emptied = {};    // Windows: the earlier export's folders, each after its
                                                            // parent; removed deepest first, and one that is held stays
        std::vector<std::filesystem::path> folders = {};    // created, each after its parent
        std::vector<export_file> files = {};                // renamed out of new/
        // A case-only program rename uses the old spelling in the journal so an undo restores it exactly.
        // The forward move alone uses the new spelling. Both names address the same entry on this volume.
        std::filesystem::path programAlias = {};
        std::filesystem::path programName = {};
    };

    /// <summary>
    /// The folder .conjure_export of one running export. Destroying it removes the folder with what it holds, so an
    /// export that does not finish leaves nothing. Only a move that could not be undone stays, for the repair.
    /// </summary>
    class export_folder {
        private:
            std::filesystem::path mFolder = {};     // the chosen folder; empty once moved from or removed
            core::file_lock mLock = {};
            core::vfs::native_file_identity mIdentity = {};
            bool mKeepsEarlier = false;             // previous/ holds the earlier export: an undo failed

        public:
            export_folder() = delete;
            ~export_folder();

            export_folder(const export_folder &) = delete;
            export_folder &operator=(const export_folder &) = delete;
            export_folder(export_folder &&other) noexcept;
            export_folder &operator=(export_folder &&) = delete;

        public:
            /// <summary>
            /// Creates .conjure_export with an empty new/ in the existing folder 'folder', after what an earlier export
            /// left there was repaired or removed (repair_interrupted_export, whose errors these are too).
            /// </summary>
            [[nodiscard]] static core::result<export_folder> create(const std::filesystem::path &folder);

            /// <summary>
            /// Where the export writes: new/.
            /// </summary>
            [[nodiscard]] std::filesystem::path output() const;

            /// <summary>
            /// Whether the staging folder still belongs to this export after yielding to the editor.
            /// </summary>
            [[nodiscard]] bool owns_stage() const;

            /// <summary>
            /// The move that brings everything in new/ into the chosen folder. 'earlier' names the entries directly in
            /// that folder which the new export replaces whole. A file of the same name elsewhere is put aside too, and
            /// a folder of the same name is joined. Nothing changes on disk. ALREADY_EXISTS (core) naming the entry
            /// where one side has a file and the other a folder; IO_FAILURE when a folder cannot be listed or an entry
            /// not looked at.
            /// </summary>
            [[nodiscard]] core::result<export_move> plan_move(
              std::span<const std::filesystem::path> earlier,
              const std::filesystem::path &programAlias = {},
              const std::filesystem::path &programName = {}
            ) const;

            /// <summary>
            /// Has the storage device take the new files, does 'move' and removes .conjure_export. When any part fails,
            /// what was done is undone and the error names the part. Once the export is in place nothing fails any
            /// more: when what was put aside cannot be removed, 'warnings' names the folder, which the next export into
            /// the chosen folder removes.
            /// </summary>
            [[nodiscard]] core::result<void> move_into_place(
              const export_move &move,
              std::vector<std::string> &warnings
            );

        private:
            explicit export_folder(std::filesystem::path folder);
    };

    /// <summary>
    /// The first file of 'entries' (relative to 'folder'; a folder stands for every file in it) that something holds
    /// so that it cannot be replaced (core::vfs::is_file_in_use), as a path with 'folder'. Empty when there is none,
    /// as always on Linux and macOS. An entry that is missing or cannot be asked about is none.
    /// </summary>
    [[nodiscard]] std::optional<std::filesystem::path> find_file_in_use(
      const std::filesystem::path &folder,
      std::span<const std::filesystem::path> entries
    );

    /// <summary>
    /// The size of the regular files at 'path': of itself or, for a folder, of everything in it. Links are not
    /// followed, and what cannot be read counts as nothing.
    /// </summary>
    [[nodiscard]] u64 size_on_disk(const std::filesystem::path &path);

    /// <summary>
    /// IO_FAILURE (core) saying how much is missing when 'needed' bytes are more than 'available'. 'folder' is where
    /// they would be written.
    /// </summary>
    [[nodiscard]] core::result<void> check_free_space(u64 needed, u64 available, const std::filesystem::path &folder);

    /// <summary>
    /// True when an export into 'folder' was interrupted while it was moved into place, so that the folder holds parts
    /// of two exports until repair_interrupted_export() has put the earlier one back.
    /// </summary>
    [[nodiscard]] bool holds_interrupted_move(const std::filesystem::path &folder);
}
