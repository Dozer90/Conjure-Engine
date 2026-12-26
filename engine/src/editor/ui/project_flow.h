#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/core/result.h"

#include <filesystem>
#include <string_view>

// Opening and creating projects from the UI (docs/design/04_editor.md 3.14, code sweep F105): the start screen and
// the File menu check what the user typed before anything is sent, so a typo gets a sentence that says what to do
// instead of a command error, then send project.open (and project.create) from the UI client like any other request.
// Paths are typed, pasted or chosen with the system's folder dialog (kit::path_field), and both helpers accept a path
// copied from a file manager with quotes around it. Main thread only.

namespace conjure::editor::ui::project_flow {

    /// <summary>
    /// The project folder a typed path names, absolute and lexically normal. A path to the project.json file itself
    /// names its folder. INVALID_ARGUMENT for an empty or relative path and for a file; NOT_FOUND for a path that
    /// does not exist or a folder without project.json. The messages are sentences for the user.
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
    /// no scene is open; code sweep F103).
    /// </summary>
    [[nodiscard]] core::result<void> open_project(editor_context &context, const std::filesystem::path &folder);

    // Shared by the start screen and File > New project. Empty is the fallback in a stripped editor.
    void choose_scene(bool &empty);

    /// <summary>
    /// Sends project.create for the folder and name, then open_project (so a project made in a folder that was there
    /// already, untrusted, is asked about). The first command's error otherwise (a project created whose open failed
    /// stays on disk).
    /// </summary>
    [[nodiscard]] core::result<void> create_project(
      editor_context &context,
      const std::filesystem::path &folder,
      std::string_view name,
      bool empty
    );
}
