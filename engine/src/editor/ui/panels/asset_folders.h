#pragma once

#include "conjure/core/types.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

// The folders under the project's assets as they are on the disk, for the Assets panel: a folder without an asset in it
// is no record of the asset database, yet it shows (the owner, 2026-12-23: a folder structure made first and filled
// later). They are listed by a job, never on the main thread: once a second while the panel draws, so a folder made or
// removed outside the editor shows by itself, and at once after a command that made or removed one.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// <summary>
    /// The folders under assets:// on the disk. Main thread only; the job it runs holds what it needs, so the list may
    /// go while a pass runs.
    /// </summary>
    class asset_folder_list final {
        private:
            struct pass;

            std::shared_ptr<pass> mPass;                // what the job and the list share
            std::vector<std::string> mFolders = {};
            f64 mPassStart = 0.0;                       // when the last pass began, on the default clock
            u64 mPassRevision = 0;                      // editor_context::asset_folder_revision() then
            bool mStarted = false;                      // a pass ever began

        public:
            asset_folder_list();
            ~asset_folder_list();

            asset_folder_list(const asset_folder_list &) = delete;
            asset_folder_list &operator=(const asset_folder_list &) = delete;

        public:
            /// <summary>
            /// Takes over what a finished pass found and starts the next when it is due. Each frame the panel draws.
            /// True when the folders are other ones than before.
            /// </summary>
            [[nodiscard]] bool update(editor_context &context);

            /// <summary>
            /// Every folder at any depth, relative to assets:// with '/' ("textures/ui"), sorted. Hidden names (".git")
            /// and what they hold, and links to folders, are left out, as a drop leaves them out.
            /// </summary>
            [[nodiscard]] std::span<const std::string> folders() const noexcept {
                return mFolders;
            }
    };
}
