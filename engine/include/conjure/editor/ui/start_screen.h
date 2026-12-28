#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The start screen (docs/design/04_editor.md 3.14, code sweep F105): what the workspace shows instead of the dockspace
// and the panels while no project is open (an editor started without --project, or a windowed one whose --project
// could not be opened: the first draw shows why, editor_host::startup_problem, as the Open problem). It lists the
// recent projects of the user configuration (editor_user_settings::recentProjects, most recent first; a project whose
// folder no longer holds a project file is marked missing and can be removed from it) and offers Open (a folder
// path, project.open) and New (a name and the folder to create it in, project.create then project.open). Opening
// restarts the engine at the end of the frame (editor_application), which brings a new UI layer, a new workspace and a
// new start screen. It is drawn with the widget kit (docs/design/04b_editor_widget_kit.md 3.16.11), in a column centred
// in the work area: the version, Open, New, then the recent projects, each with Open and Remove under its index (the
// keys below) and its folder shown in the column's width with its end, which tells projects apart, kept (the start
// gives way to an ellipsis). Main thread only.

namespace conjure::editor::ui {
    namespace project_flow {
        class recent_files;
    }

    /// <summary>
    /// One recent project as the start screen lists it.
    /// </summary>
    struct start_screen_entry {
        std::filesystem::path root = {};    // the project's folder
        std::string name = "";              // its display name
        std::string rootText = "";          // the folder as UTF-8 with forward slashes
        std::string fileText = "";          // the project file; empty until the disk has said which one
        bool missing = false;
        bool ambiguous = false;             // choose a file instead of guessing a sibling
    };

    class CONJURE_API start_screen final {
        public:
            /// <summary>
            /// The ImGui window name of the screen.
            /// </summary>
            static constexpr const char *WINDOW_NAME = "Start###conjure_start_screen";

            /// <summary>
            /// The kit keys of the screen's fields and buttons, as the frame record lists them (a field's key is its
            /// hidden label, "##open_path"). A recent project's Open and Remove are RECENT_OPEN_KEY and
            /// RECENT_REMOVE_KEY under the id scope of its index (kit::id_scope).
            /// </summary>
            static constexpr std::string_view OPEN_PATH_KEY = "open_path";
            static constexpr std::string_view OPEN_KEY = "open_project";
            static constexpr std::string_view NEW_NAME_KEY = "new_name";
            static constexpr std::string_view NEW_FOLDER_KEY = "new_folder";
            static constexpr std::string_view CREATE_KEY = "create_project";
            static constexpr std::string_view RECENT_OPEN_KEY = "open";
            static constexpr std::string_view RECENT_REMOVE_KEY = "remove";

        private:
            std::vector<start_screen_entry> mEntries = {};
            std::vector<recent_project> mListedFrom = {};   // the recent list mEntries was built from
            std::unique_ptr<project_flow::recent_files> mFiles{};   // their project files, found by a job
            std::string mOpenPath = "";
            std::string mNewName = "";
            std::string mNewFolder = "";
            bool mEmptyScene = false;
            std::string mOpenProblem = "";
            std::string mNewProblem = "";
            std::string mRecentProblem = "";
            bool mListed = false;
            bool mStartupProblemTaken = false;              // the host's startup problem became mOpenProblem

        public:
            start_screen();
            ~start_screen();

            start_screen(const start_screen &) = delete;
            start_screen &operator=(const start_screen &) = delete;

        public:
            /// <summary>
            /// Draws the screen over the main viewport's work area (between the menu bar and the status bar). Does
            /// nothing outside an ImGui frame. The first draw in a frame takes the host's startup problem (why
            /// --project could not be opened) as the Open problem, so the screen says it until the next Open attempt,
            /// and the first draw after a question about renaming an old project takes it again (why the rename
            /// failed); drawing needs a current kit context, without which nothing is drawn.
            /// </summary>
            void draw(editor_context &context);

            /// <summary>
            /// Rebuilds the list from the context's recent projects and checks again which folders still hold a
            /// project. The list is also rebuilt by itself whenever the recent projects change; the disk is read only
            /// then, never every frame. A job reads it. The call waits a moment for the answers, and a drive that takes
            /// longer fills its entries in at a later draw().
            /// </summary>
            void refresh(editor_context &context);

            /// <summary>
            /// Brings entries() up to date for a list outside this screen (File > Recent projects), each frame that
            /// list is drawn. 'opens' in its first frame asks the disk again. What was known stays until the answers
            /// come.
            /// </summary>
            void follow_recent(editor_context &context, bool opens);

            /// <summary>
            /// The recent projects as listed (refresh(), follow_recent() or the last draw()).
            /// </summary>
            [[nodiscard]] std::span<const start_screen_entry> entries() const noexcept {
                return mEntries;
            }

            /// <summary>
            /// What Open does: checks the typed folder (a project's folder, or its .cnjr file; quotes around it are
            /// dropped) and sends project.open. On failure the sentence for the user is kept (open_problem()) and the
            /// error returned: INVALID_ARGUMENT or NOT_FOUND from the check, or the command's error.
            /// </summary>
            [[nodiscard]] core::result<void> open_project(editor_context &context, std::string_view folder);

            /// <summary>
            /// What New does: checks the name and the folder to create the project in, sends project.create for
            /// <parentFolder>/<name>, then project.open. On failure the sentence is kept (new_problem()) and the error
            /// returned: INVALID_ARGUMENT, NOT_FOUND or ALREADY_EXISTS from the check, or the failing command's error.
            /// </summary>
            [[nodiscard]] core::result<void> create_project(
              editor_context &context,
              std::string_view parentFolder,
              std::string_view name
            );

            /// <summary>
            /// Opens the recent project at 'index' of entries() as open_project() does. OUT_OF_RANGE for an index past
            /// the list; NOT_FOUND, and the problem kept (recent_problem()), for a project that is missing.
            /// </summary>
            [[nodiscard]] core::result<void> open_recent(editor_context &context, usize index);

            /// <summary>
            /// Removes a project from the recent list: from the context's settings and, when the editor has a user
            /// configuration folder, from editor_settings.json (a read-modify-write, update_user_settings, so the
            /// lists of other editors are kept). NOT_FOUND when the root is not listed; the file's error when it cannot
            /// be written (the project then leaves this session's list only, and the problem is kept).
            /// </summary>
            [[nodiscard]] core::result<void> remove_recent(editor_context &context, const std::filesystem::path &root);

            /// <summary>
            /// The last problem of Open, New and the recent list ("" when the last attempt worked).
            /// </summary>
            [[nodiscard]] const std::string &open_problem() const noexcept {
                return mOpenProblem;
            }

            [[nodiscard]] const std::string &new_problem() const noexcept {
                return mNewProblem;
            }

            [[nodiscard]] const std::string &recent_problem() const noexcept {
                return mRecentProblem;
            }

        private:
            void take_startup_problem(editor_context &context);
            void sync_entries(editor_context &context);
            void take_files();
            void draw_recent(editor_context &context);
            void draw_open(editor_context &context, bool busy);
            void draw_new(editor_context &context, bool busy);
    };
}
