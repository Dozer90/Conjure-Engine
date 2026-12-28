#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The folders under the project's assets as they are on the disk, for the Assets panel: a folder without an asset in it
// is no record of the asset database, yet it shows (the owner, 2026-12-23: a folder structure made first and filled
// later). They are listed by a job, never on the main thread: once a second while the panel draws, so a folder made or
// removed outside the editor shows by itself, and at once after a command that made or removed one or after another
// project was opened, whose list begins empty.

namespace conjure::editor::ui {

    /// <summary>
    /// Remaps a moved root or any descendant. Returns whether the path changed.
    /// </summary>
    bool follow_folder_move(std::string &path, const editor_context::asset_folder_moves &moves);

    /// <summary>
    /// The folders under assets:// on the disk. Main thread only; the job it runs holds what it needs, so the list may
    /// go while a pass runs.
    /// </summary>
    class asset_folder_list final {
        private:
            struct pass;

            std::shared_ptr<pass> mPass;                // what the job and the list share; each assets folder its own
            std::filesystem::path mAssets = {};         // the assets folder the list is for; empty without a project
            std::vector<std::string> mFolders = {};
            std::vector<std::string> mLinks = {};
            std::vector<std::string> mWithFiles = {};   // one entry per folder with files, including the root
            u64 mFilesRevision = 0;                     // database revision when the last finished pass began
            u64 mRequestedRevision = 0;                 // database revision at the latest request
            bool mListed = false;                       // no claim of an empty folder before the first result
            f64 mPassStart = 0.0;                       // when the last pass began, on the default clock
            u64 mPassRevision = 0;                      // editor_context::asset_folder_revision() then
            u64 mListedRevision = 0;                    // the same when the pass the folders are from began
            u64 mSceneGeneration = 0;                   // editor_context::scene_generation() at the last update
            bool mStarted = false;                      // a pass for mAssets ever began

        public:
            asset_folder_list();
            ~asset_folder_list();

            asset_folder_list(const asset_folder_list &) = delete;
            asset_folder_list &operator=(const asset_folder_list &) = delete;

        public:
            /// <summary>
            /// Takes over what a finished pass found and starts the next when it is due. Each frame the panel draws.
            /// With another project's assets folder than last time the list is empty, whatever a pass for the old one
            /// still finds, and the first pass for the new one is due. True when the folders are other ones than
            /// before.
            /// </summary>
            [[nodiscard]] bool update(editor_context &context, u64 databaseRevision);

            /// <summary>The last listing, excluding results from before the last asset in this folder went.</summary>
            [[nodiscard]] bool has_files(std::string_view path, u64 sinceRevision) const;

            /// <summary>No wait when there is no project to list.</summary>
            [[nodiscard]] bool awaiting_first_pass() const noexcept {
                return mStarted && !mListed;
            }

            /// <summary>
            /// Every folder at any depth, relative to assets:// with '/' ("textures/ui"), sorted. Hidden names (".git")
            /// and what they hold are left out. Links are leaves, never traversed.
            /// </summary>
            [[nodiscard]] std::span<const std::string> folders() const noexcept {
                return mFolders;
            }

            /// <summary>
            /// A link can be removed but never opened as a destination for imports.
            /// </summary>
            [[nodiscard]] bool is_link(std::string_view path) const;

            /// <summary>
            /// Forget the removed tree and discard any pass begun before its removal.
            /// </summary>
            void removed(std::string_view path, u64 revision);

            /// <summary>
            /// Forgets a listing from before 'revision' (editor_context::asset_folder_revision()), and any pass begun
            /// before it, so the next update() lists the folders as the first one did. For a list that is shown now and
            /// then: its rows would else move once the folders made in between turn up.
            /// </summary>
            void forget_before(u64 revision);

            /// <summary>
            /// Follow moved folders immediately, discarding any pass started under the old names.
            /// </summary>
            void moved(const editor_context::asset_folder_moves &moves, u64 revision);
    };
}
