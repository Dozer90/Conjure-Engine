#include "editor/core/export_note.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/result.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace conjure::editor {

    namespace {

        constexpr std::string_view NOTE_FILE = ".conjure/export.json";

        [[nodiscard]] std::string to_utf8(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        void remove_note(const std::filesystem::path &file) {
            std::error_code error = {};
            std::filesystem::remove(core::native_path(file), error);
            if (error) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "the note '{}' could not be removed: {}",
                  to_utf8(file),
                  core::system_error_message(error)
                );
            }
        }

        /// <summary>
        /// Repairs 'folder'; false when that failed and has to be tried again.
        /// </summary>
        [[nodiscard]] bool repair(
          const std::filesystem::path &folder, std::vector<std::filesystem::path> &restored
        ) {
            const core::result<bool> repaired = engine::repair_interrupted_export(folder);
            if (repaired.has_value()) {
                if (repaired.value() && std::ranges::find(restored, folder) == restored.end()) {
                    restored.push_back(folder);
                }
                return true;
            }
            const core::error_code code = repaired.get_error().generic_code();
            if (code == core::error_code::ALREADY_EXISTS) {
                // The folder there was not made by an export, so there is nothing to repair.
                return true;
            }
            if (code != core::error_code::INVALID_STATE) {
                // INVALID_STATE: another export runs there, which is no trouble; the note waits for its end.
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "what an export left in '{}' could not be removed yet: {}",
                  to_utf8(folder),
                  repaired.get_error().message()
                );
            }
            return false;
        }
    }

    export_note::export_note(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &folder,
      std::shared_ptr<std::vector<std::filesystem::path>> restored
    ) :
        mFile(projectRoot / NOTE_FILE),
        mFolder(folder),
        mRestored(std::move(restored)) {
        // The note of another folder that still waits for its repair would be lost: this one takes its place.
        repair_noted_export(projectRoot, *mRestored);
        std::error_code ignored = {};
        std::filesystem::create_directories(core::native_path(mFile.parent_path()), ignored);
        core::json::document note = core::json::document::object();
        note.set("directory", to_utf8(folder));
        const core::result<void> written = note.write_file(mFile, true);
        if (!written.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "the note of the running export could not be written: {}",
              written.get_error().message()
            );
        }
    }

    export_note::~export_note() {
        // Nothing to do after an export that ended by itself, except one whose move could not be undone.
        if (repair(mFolder, *mRestored)) {
            remove_note(mFile);
        }
    }

    void repair_noted_export(
      const std::filesystem::path &projectRoot, std::vector<std::filesystem::path> &restored
    ) {
        const std::filesystem::path file = projectRoot / NOTE_FILE;
        std::error_code ignored = {};
        if (!std::filesystem::exists(core::native_path(file), ignored)) {
            return;
        }
        const core::result<core::json::document> note = core::json::document::parse_file(file);
        const std::string directory(note.has_value() ? note.value().root()["directory"].as_string("") : "");
        const std::filesystem::path folder(std::u8string(directory.begin(), directory.end()));
        if (!folder.is_absolute()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "the note '{}' names no folder and was removed", to_utf8(file));
            remove_note(file);
            return;
        }
        if (std::filesystem::exists(core::native_path(folder), ignored) && repair(folder, restored)) {
            remove_note(file);
        }
    }
}
