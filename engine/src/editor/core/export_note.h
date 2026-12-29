#pragma once

#include "conjure/engine/export.h"

#include <filesystem>
#include <memory>
#include <vector>

// The note an editor leaves while it exports: <project>/.conjure/export.json names the folder the export writes to. An
// editor that is killed while it moves an export into place leaves that folder with parts of two games, and nothing in
// the project says where it is. The next opening of the project reads the note and has the earlier game put back
// (engine::repair_interrupted_export). The note is a help only: the next export into the folder repairs it too.

namespace conjure::editor {

    /// <summary>
    /// The note of one export: written by the constructor, removed by the destructor unless the folder still needs the
    /// repair. A note that cannot be written is a warning in the log, not a reason to refuse the export.
    /// </summary>
    class export_note {
        private:
            std::filesystem::path mFile = {};
            std::filesystem::path mFolder = {};
            std::shared_ptr<std::vector<std::filesystem::path>> mRestored = {};

        public:
            export_note() = delete;
            /// <summary>
            /// 'projectRoot' is the open project's folder, 'folder' the absolute one the export writes to.
            /// </summary>
            export_note(
              const std::filesystem::path &projectRoot,
              const std::filesystem::path &folder,
              std::shared_ptr<std::vector<std::filesystem::path>> restored
            );
            ~export_note();

            export_note(const export_note &) = delete;
            export_note &operator=(const export_note &) = delete;
            export_note(export_note &&) = delete;
            export_note &operator=(export_note &&) = delete;
    };

    /// <summary>
    /// Repairs the folder a note in the project at 'projectRoot' names and removes the note. Says so in the log when an
    /// earlier game was put back, and what is in the way when it could not be; the note stays then, as it does without
    /// a word while the folder is missing (a drive that is not connected).
    /// </summary>
    void repair_noted_export(
      const std::filesystem::path &projectRoot, std::vector<std::filesystem::path> &restored
    );
}
