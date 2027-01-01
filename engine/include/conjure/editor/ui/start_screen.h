#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The start screen (docs/design/04_editor.md 3.14, code sweep F105, #469): what the workspace shows instead of the
// dockspace, the panels and the status bar while no project is open (an editor started without --project, or a windowed
// one whose --project could not be opened: the first draw shows why, editor_host::startup_problem, as the Open
// problem). Under Conjure's wordmark and the version are three tabs. Recent Projects lists the recent projects of the
// user configuration (editor_user_settings::recentProjects, most recent first), each with its icon (the picture its
// file names, or Conjure's), its file and when it was last opened; one whose folder no longer holds a project file is
// dimmed and marked missing. A click or Enter opens a project; its context menu also shows it in the file manager or
// takes it off the list. Example Projects offers games to start from. New Project holds the form that File > New
// Project shows too (project.create, then
// project.open). Open Project... beside the tabs asks the system's file dialog for a .cnjr file. Opening restarts the
// engine at the end of the frame (editor_application), which brings a new UI layer, a new workspace and a new start
// screen. It is drawn with the widget kit (docs/design/04b_editor_widget_kit.md 3.16.11), in a column centred in the
// work area. Main thread only.

namespace conjure::editor::kit {
    class wordmark;
}

namespace conjure::editor::ui {
    class new_project_form;
    class example_projects;
    class recent_icons;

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
        std::string shownPath = "";         // the file, or the folder where there is none, as the system writes it
        i64 lastOpened = 0;                 // seconds since 1970, 0 when not known (recent_project::lastOpened)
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
            /// The kit keys of the screen's widgets, as the frame record lists them (a field's key is its hidden label,
            /// "##name"). A recent project's row is RECENT_ROW_KEY and its context menu RECENT_MENU_KEY under the id
            /// scope of its index (kit::id_scope), and the menu's items follow.
            /// </summary>
            static constexpr std::string_view RECENT_TAB_KEY = "recent_tab";
            static constexpr std::string_view EXAMPLES_TAB_KEY = "examples_tab";
            static constexpr std::string_view NEW_TAB_KEY = "new_tab";
            static constexpr std::string_view OPEN_KEY = "open_project";
            static constexpr std::string_view RECENT_ROW_KEY = "recent";
            static constexpr std::string_view RECENT_MENU_KEY = "recent_menu";
            static constexpr std::string_view MENU_OPEN_KEY = "open";
            static constexpr std::string_view MENU_SHOW_KEY = "show_in_folder";
            static constexpr std::string_view MENU_REMOVE_KEY = "remove";
            static constexpr std::string_view NEW_NAME_KEY = "name";
            static constexpr std::string_view NEW_FOLDER_KEY = "folder";
            static constexpr std::string_view CREATE_KEY = "create_project";

        private:
            enum class tab : u8 {
                RECENT = 0,
                EXAMPLES,
                NEW
            };

        private:
            std::vector<start_screen_entry> mEntries = {};
            std::vector<recent_project> mListedFrom = {};   // the recent list mEntries was built from
            std::unique_ptr<project_flow::recent_files> mFiles{};   // their project files, found by a job
            std::unique_ptr<recent_icons> mIcons{};         // the pictures of the rows that are drawn, read by a job
            std::unique_ptr<kit::wordmark> mWordmark{};         // keeps the flame's mesh between frames
            std::unique_ptr<new_project_form> mNewProject{};    // the New Project tab's fields
            std::unique_ptr<example_projects> mExamples{};
            std::string mPickerReason = {};
            std::string mPickerHint = {};
            std::string mOpenProblem = "";
            std::string mNewProblem = "";
            std::string mRecentProblem = "";
            tab mTab = tab::RECENT;
            bool mStarted = false;                          // the first draw chose the tab and filled the form in
            // The recent project that is lit, one at most, and the one the pointer was on in the last frame. The
            // keyboard is on the lit one, so Enter opens it: whichever of the pointer and the keys moved last chose it.
            std::optional<usize> mChosen = std::nullopt;
            std::optional<usize> mPointed = std::nullopt;
            bool mListed = false;
            bool mStartupProblemTaken = false;              // the host's startup problem became mOpenProblem

        public:
            start_screen();
            ~start_screen();

            start_screen(const start_screen &) = delete;
            start_screen &operator=(const start_screen &) = delete;

        public:
            /// <summary>
            /// Draws the screen over the main viewport's work area (below the menu bar). Does nothing outside an ImGui
            /// frame. The first draw in a frame takes the host's startup problem (why --project could not be opened) as
            /// the Open problem, so the screen says it until the next Open attempt, and starts on New Project when
            /// there is no recent one. The first draw after a question about renaming an old project takes the problem
            /// again (why the rename failed). Drawing needs a current kit context, without which nothing is drawn.
            /// </summary>
            void draw(editor_context &context);

            /// <summary>
            /// Rebuilds the list from the context's recent projects and checks again which folders still hold a
            /// project. The next draw() also does it by itself when the recent projects changed or one was asked for
            /// (opened, or shown in its folder); the disk is read only then, never every frame. A job reads it. The
            /// call waits a moment for the answers, and a drive that takes longer fills its entries in at a later
            /// draw(). The projects' own icons are read again too, each when its row is drawn.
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
            /// What Open Project... does with the file it was given: checks the path (a project's folder, or its .cnjr
            /// file; quotes around it are dropped) and sends project.open. On failure the sentence for the user is kept
            /// (open_problem()) and the error returned: INVALID_ARGUMENT or NOT_FOUND from the check, or the command's
            /// error.
            /// </summary>
            [[nodiscard]] core::result<void> open_project(editor_context &context, std::string_view folder);

            /// <summary>
            /// What Create does: checks the name and the folder to create the project in, sends project.create for
            /// <parentFolder>/<name> and the template chosen on the screen (Simple until one was), then project.open.
            /// On failure the sentence is kept (new_problem()) and the error returned: INVALID_ARGUMENT, NOT_FOUND or
            /// ALREADY_EXISTS from the check, or the failing command's error.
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
            /// The last problem of Open, New and the recent list ("" when the last attempt worked). Opening a project
            /// one way takes back what the other way said.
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

            /// <summary>
            /// The three tabs from the left of 'row' and Open Project... at its right end.
            /// </summary>
            void draw_tabs(editor_context &context, const kit::rect &row, bool busy);

            void ask_for_project(editor_context &context);

            /// <summary>
            /// A tab's content, across 'area' from its top down; its bottom is not read.
            /// </summary>
            void draw_recent(editor_context &context, const kit::rect &area);
            void draw_new(editor_context &context, const kit::rect &area);
    };
}
