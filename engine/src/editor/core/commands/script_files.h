#pragma once

#include "editor/core/path_text.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/project_scripts.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The files of a project's C# scripts, for every command that touches them (script.*, ui.generate). A script is an
// asset: whatever writes or removes one also keeps its record and its .meta, so the Assets panel, the build and the
// export see the same files. Private to the editor. Main thread.

namespace conjure::engine {
    class project;
}

namespace conjure::editor::support {

    /// <summary>
    /// Whether a script template can declare a class of this name without a C# escape.
    /// </summary>
    [[nodiscard]] bool valid_script_class(std::string_view name);

    /// <summary>Why a class of this name breaks the selected template, or an empty string if it fits.</summary>
    [[nodiscard]] std::string_view script_template_problem(std::string_view name, std::string_view templateName);

    /// <summary>
    /// The open project as the script commands see it.
    /// </summary>
    struct script_project {
        engine::project *project = nullptr;
        assets::asset_database *database = nullptr;
        std::filesystem::path root = {};
        std::filesystem::path assets = {};      // the folder of assets://
        std::string assetsFolder = "";          // the same relative to 'root', with forward slashes ("assets")

        [[nodiscard]] std::filesystem::path project_file() const {
            return engine::game_project_file(root);
        }

        [[nodiscard]] std::vector<engine::project_script> scripts() const {
            return engine::find_project_scripts(*database, assets);
        }
    };

    /// <summary>
    /// PROJECT_NOT_OPEN without a project; NOT_AVAILABLE without an asset database, or when the assets folder does not
    /// lie inside the project's folder (engine::script_assets_folder()).
    /// </summary>
    [[nodiscard]] core::result<script_project> require_script_project(editor_context &context);

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>Whether the project sources alone identify this class as a script.</summary>
    [[nodiscard]] bool declares_script(editor_context &context, std::string_view name);

    /// <summary>
    /// Connects every entry of the lost class in the open scene to the chosen script. 'from' may be empty for
    /// an old, hash-only entry. After a confirmed copy, pass the absolute source and target too. Importing
    /// the file and changing the entries then share an undo step.
    /// </summary>
    [[nodiscard]] core::result<void> locate_script(
      editor_context &context,
      u64 fromHash,
      std::string_view from,
      std::string_view to,
      const std::filesystem::path &source = {},
      const std::filesystem::path &target = {}
    );
#endif

    /// <summary>
    /// A C# file in the project's assets; it need not exist.
    /// </summary>
    struct script_place {
        std::filesystem::path file = {};
        std::string assetPath = "";             // assets://scripts/Swing.cs, spelled as on disk
        bool exists = false;
        std::string problem = "";               // engine::script_path_problem(); empty for a new script
    };

    /// <summary>
    /// The file 'text' names: an asset path, an absolute path, or a path relative to assets/scripts. INVALID_ARGS for
    /// one outside the assets folder, also through a link; for a relative one that leads out of assets/scripts or
    /// starts with the assets folder's own name, naming the form to use; for a file that does not end in .cs; and for
    /// a new one the build would leave out or refuse. With 'isPutBack' a file that is gone is not a new one: undo
    /// returns it to where it was.
    /// </summary>
    [[nodiscard]] core::result<script_place> find_script_place(
      const script_project &project,
      std::string_view text,
      bool isPutBack = false
    );

    /// <summary>
    /// True when the project's file system could create a file at 'assetPath', whether or not one is there.
    /// </summary>
    [[nodiscard]] bool has_portable_names(std::string_view assetPath);

    /// <summary>
    /// A file's bytes as text; nullopt when nothing is there. IO_ERROR when it cannot be read.
    /// </summary>
    [[nodiscard]] core::result<std::optional<std::string>> read_file_if_there(const std::filesystem::path &file);

    /// <summary>
    /// Gives the scripts at 'assetPaths' that have no record one, and finds those that are back after they were
    /// deleted outside the editor. One that is gone is passed over. INVALID_STATE (core) naming each that cannot have
    /// a record, with the reason: no panel would show it.
    /// </summary>
    [[nodiscard]] core::result<void> add_script_records(
      const script_project &project,
      std::span<const std::string> assetPaths
    );

    /// <summary>
    /// add_script_records() for every script on disk that a build takes (engine::find_scripts()): one may have been
    /// saved a moment ago, before the editor noticed it.
    /// </summary>
    [[nodiscard]] core::result<void> add_new_scripts(const script_project &project);

    /// <summary>
    /// Deletes the script at 'place' with its .meta and its record, as far as it has them.
    /// </summary>
    [[nodiscard]] core::result<void> remove_script_file(const script_project &project, const script_place &place);

    /// <summary>
    /// Writes the project file when there is none; true when this call created it. An undo that fails here tells
    /// history that nothing changed.
    /// </summary>
    [[nodiscard]] core::result<bool> ensure_game_project(
      command_invocation &invocation,
      const script_project &project
    );

    /// <summary>
    /// Removes a project file ensure_game_project() wrote, as long as it still holds that text: the game maker may
    /// have added references since, or put a link there. False when it stays or was gone.
    /// </summary>
    bool remove_generated_project(const script_project &project);

    /// <summary>
    /// Writes 'text' as the source at 'assetPath', registers it when the database does not know it and imports it
    /// when an importer reads it. A replacement also refreshes the asset in the asset manager.
    /// On a failure the file gets 'previous' back (or is removed, with the record and .meta its registration made,
    /// when there was none) and the failure is answered. 'outUnchanged' then tells whether that worked.
    /// </summary>
    [[nodiscard]] core::result<assets::asset_id> write_asset_source(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath,
      std::string_view text,
      const std::optional<std::string> &previous,
      bool *outUnchanged = nullptr
    );

    /// <summary>
    /// Writes a source whose record may be impossible to make: undo returns one that had one only a scan can make, as
    /// for a copy with the .meta of another; the Console says so then. One with a script_path_problem() never has a
    /// record.
    /// </summary>
    [[nodiscard]] core::result<void> put_back_source(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath,
      std::string_view text
    );

    /// <summary>
    /// Brings the record and .meta of 'assetPath' in line with a file that was just written or removed there by other
    /// means. A failure is named in the Console: the file itself is as it should be.
    /// </summary>
    void follow_source_change(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath
    );
}
