#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Opening and creating projects from the UI (docs/design/04_editor.md 3.14, code sweep F105): the start screen and
// the File menu check what the user typed before anything is sent, so a typo gets a sentence that says what to do
// instead of a command error, then send project.open (and project.create) from the UI client like any other request.
// Paths are typed, pasted, or chosen in the system's file window (pick_project, kit::path_field), and both helpers
// accept a path copied from a file manager with quotes around it. Main thread only.

namespace conjure::editor::ui::project_flow {

    /// <summary>
    /// What the first scene of a new project holds.
    /// </summary>
    enum class project_template : u8 {
        SIMPLE = 0,     // ground, a sun, a sky and a camera (needs the renderer and physics)
        EMPTY,          // no objects
        GAME_2D,
        FIRST_PERSON
    };

    /// <summary>
    /// The name project.create uses for this template in the current build.
    /// </summary>
    [[nodiscard]] std::string_view template_id(project_template start) noexcept;

    /// <summary>
    /// The project file a typed path names: a .cnjr file, or the one in a folder. INVALID_ARGUMENT for an empty or
    /// relative path and for another file; NOT_FOUND for a path that does not exist or a folder without a project file;
    /// PROJECT_INVALID for a folder with several. The messages are sentences for the user.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> resolve_project_folder(std::string_view text);

    /// <summary>
    /// The folder a new project called 'name' gets inside 'parentFolder' (parentFolder/name). INVALID_ARGUMENT for
    /// an empty name, a name that cannot be a folder name (path_utils::is_portable_name), an empty or relative parent
    /// and a parent that is a file; NOT_FOUND for a parent that does not exist; ALREADY_EXISTS when parentFolder/name
    /// is a file, a project or a folder that is not empty.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> resolve_new_project(
      std::string_view parentFolder,
      std::string_view name
    );

    /// <summary>
    /// Sends project.open for the folder from the UI client: the engine restarts over it at the end of the frame.
    /// Success too, with nothing opened yet, when the project is refused as untrusted while the window asks about it
    /// (PROJECT_NOT_TRUSTED and editor_context::trust_prompt names the folder, D27): the trust question is the answer,
    /// and Trust and open completes the open. The command's error otherwise (WRONG_PLAY_STATE while playing,
    /// NOT_AVAILABLE without a host, PROJECT_NOT_TRUSTED where nobody can be asked). It sends discard: true, because
    /// every caller settles the open scene first (the workspace's unsaved-changes prompt, or the start screen, where
    /// no scene is open; code sweep F103). With SAFE_MODE the project opens without its scripts and modules, trusted
    /// or not, so there is no trust question.
    /// </summary>
    [[nodiscard]] core::result<void> open_project(
      editor_context &context,
      const std::filesystem::path &folder,
      project_open_mode mode = project_open_mode::TRUSTED
    );

    /// <summary>
    /// Sends project.create for the folder, the name and the template (EMPTY where a build cannot make SIMPLE's
    /// objects), then open_project (so a project made in a folder that was there already, untrusted, is asked about).
    /// The first command's error otherwise (a project created whose open failed stays on disk). Once the project is
    /// made its parent folder is the one the next new project starts with (editor_user_settings::newProjectLocation),
    /// in this session and in the user configuration.
    /// </summary>
    [[nodiscard]] core::result<void> create_project(
      editor_context &context,
      const std::filesystem::path &folder,
      std::string_view name,
      std::string_view start,
      std::span<const std::string> starterItems = {}
    );

    [[nodiscard]] inline core::result<void> create_project(
      editor_context &context,
      const std::filesystem::path &folder,
      std::string_view name,
      project_template start,
      std::span<const std::string> starterItems = {}
    ) {
        return create_project(context, folder, name, template_id(start), starterItems);
    }

    /// <summary>
    /// What the disk says about one recent project.
    /// </summary>
    struct recent_file {
        std::string path = "";      // the project file, UTF-8; empty while nothing is known and when none can be opened
        bool missing = false;       // the folder holds no project anymore
        bool ambiguous = false;     // it holds several project files, and somebody has to choose one

        [[nodiscard]] bool operator==(const recent_file &) const = default;
    };

    /// <summary>
    /// The files of the recent projects, for the start screen and File > Recent projects. A folder can lie on a drive
    /// or a share that takes many seconds to answer, so jobs look into one after the other, and a list shows the
    /// folder until the answer is there. Main thread only.
    /// </summary>
    class recent_files final {
        private:
            struct pass;

            std::shared_ptr<pass> mPass = nullptr;          // shared with its jobs, until every answer is taken
            std::vector<recent_project> mProjects = {};     // what mFiles is about, one for one
            std::vector<recent_file> mFiles = {};
            bool mChanged = false;                          // since the last update()

        public:
            recent_files();
            ~recent_files();

            recent_files(const recent_files &) = delete;
            recent_files &operator=(const recent_files &) = delete;

        public:
            /// <summary>
            /// Asks the disk about the context's recent projects. files() keeps what it knows of them until an update()
            /// finds the answers. Nothing while an earlier question about the same ones is still open.
            /// </summary>
            void ask(editor_context &context);

            /// <summary>
            /// ask(), and waits a moment for the answers. What takes longer comes with a later update().
            /// </summary>
            void refresh(editor_context &context);

            /// <summary>
            /// For every frame that draws them: takes the answer that came, and asks about the next project. True when
            /// files() changed since the last call.
            /// </summary>
            [[nodiscard]] bool update(editor_context &context);

            /// <summary>
            /// One for each recent project of the last ask() or refresh(), in their order.
            /// </summary>
            [[nodiscard]] std::span<const recent_file> files() const noexcept {
                return mFiles;
            }

        private:
            void take();
            void ask_next(editor_context &context);
    };

    /// <summary>
    /// The folder a new project is offered in, the first of these that is there: the one the last new project went
    /// into, the open project's parent, the parent of the project opened last, and the folder a person keeps their own
    /// files in (platform::user_documents_directory). Empty when none is. A job looks, and the call waits a moment for
    /// each answer: a folder on a drive that takes longer counts as gone, so that the editor never freezes over it.
    /// </summary>
    [[nodiscard]] std::filesystem::path default_location(const editor_context &context);

    /// <summary>
    /// Whether the system has a file window to ask with (kit::path_picker). It has none on a Linux desktop without
    /// zenity or kdialog, and in a session that scripts drive.
    /// </summary>
    [[nodiscard]] bool can_pick_project();

    /// <summary>
    /// Asks for a project file in the system's file window, which opens at default_location(). The frame stands still
    /// until the person is done. Nothing when they chose none, or when there is no such window.
    /// </summary>
    [[nodiscard]] std::optional<std::string> pick_project(const editor_context &context);
}
