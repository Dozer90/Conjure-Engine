#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Moves the C# scripts of a project made before scripts lay in the assets folder: <project>/scripts goes to
// assets/scripts and its Game.csproj to the project folder. A plan reads everything and changes nothing; carrying it
// out changes files alone, one after the other, with Game.csproj last: a project whose move was cut off is one that
// still has something to move. The records of the asset database are the caller's (project.move_scripts). Main thread.

namespace conjure::editor {

    /// <summary>
    /// The folders a move works on.
    /// </summary>
    struct script_move_folders {
        std::filesystem::path root = {};
        std::filesystem::path assets = {};
        std::string assetsFolder = "";          // 'assets' relative to 'root', with forward slashes ("assets")
    };

    /// <summary>
    /// What an old project has to move, for the question and the log.
    /// </summary>
    struct script_move_offer {
        std::vector<std::string> files = {};    // relative to the project folder: the sorted scripts, then Game.csproj
        usize scripts = 0;
        std::string projectFileFolder = "";     // where the Game.csproj lies ("scripts"); empty when there is none
    };

    /// <summary>
    /// The scripts and the Game.csproj of an old project; nullopt when there is neither. A folder that is a link counts
    /// as empty: nothing in it could be moved. IO_FAILURE (core) naming a folder that cannot be listed.
    /// </summary>
    [[nodiscard]] core::result<std::optional<script_move_offer>> find_script_move(const script_move_folders &folders);

    /// <summary>
    /// The sentence for an old scripts folder that is a link to scripts outside the assets, which no move takes; empty
    /// when it is not.
    /// </summary>
    [[nodiscard]] std::string linked_scripts_note(const script_move_folders &folders);

    /// <summary>
    /// "This project has 5 scripts in 'scripts'."
    /// </summary>
    [[nodiscard]] std::string script_move_summary(const script_move_offer &offer);

    /// <summary>
    /// The words of the question before a move.
    /// </summary>
    struct script_move_question {
        std::string title = "";
        std::string text = "";
        std::string confirm = "";
    };

    [[nodiscard]] script_move_question ask_script_move(const script_move_offer &offer, std::string_view assetsFolder);

    /// <summary>
    /// The text of an old Game.csproj for its place in the project's folder.
    /// </summary>
    struct moved_game_project {
        std::string text = "";
        std::vector<std::string> relativePaths = {};    // the person's own, which now start one folder higher
    };

    /// <summary>
    /// 'text' with what the editor once wrote replaced by what it writes now: the Compile line, the switch for
    /// default items, the comment that names the old folder and the import of Conjure.props. Everything else stays,
    /// byte for byte. INVALID_ARGUMENT (core) for a text with Compile lines of its own, and for one that is no whole
    /// project file. 'shownFile' is the file's name for these messages.
    /// </summary>
    [[nodiscard]] core::result<moved_game_project> move_game_project_text(
      std::string_view text,
      std::string_view assetsFolder,
      std::string_view shownFile
    );

    /// <summary>
    /// One file of a move, with paths relative to the project's folder.
    /// </summary>
    struct script_move_file {
        std::string from = "";
        std::string to = "";
        u64 hash = 0;                                       // of the bytes 'to' has after the move
        std::optional<std::string> oldText = std::nullopt;  // what 'from' held, when 'to' gets another text
        std::optional<std::string> newText = std::nullopt;  // that text
        std::optional<std::string> replaced = std::nullopt; // what lay at 'to' and gave way
        bool wasThere = false;                              // 'to' already had these bytes: only 'from' goes
    };

    /// <summary>
    /// A sentence for the Console about what a move leaves behind.
    /// </summary>
    struct script_move_note {
        std::string text = "";
        bool needsLook = false;                             // the person may have to do something about it
    };

    struct script_move_plan {
        std::vector<script_move_file> files = {};           // in the order they are moved
        std::vector<script_move_note> notes = {};
        usize scripts = 0;
    };

    struct script_move_conflict {
        std::string from = {};
        std::string to = {};
    };

    /// <summary>
    /// Everything a move of this project would do. An empty plan when there is nothing to move. INVALID_ARGUMENT
    /// (core) naming the files when it is refused: another file at a target, a name no script can have
    /// (engine::script_path_problem()), a target behind a link that leads out of the assets, a Game.csproj
    /// move_game_project_text() refuses. IO_FAILURE (core) for a file or folder that cannot be read. Targets are
    /// spelled as on disk where their folders are there already. A Game.csproj gets the reference to Conjure.Ui that
    /// the next build would add. A single occupied destination reports its exact pair for the editor.
    /// </summary>
    [[nodiscard]] core::result<script_move_plan> plan_script_move(
      const script_move_folders &folders,
      script_move_conflict *conflict = nullptr
    );

    /// <summary>
    /// Whether 'plan' makes the move again that took the files 'earlier' (their from, to and hash) and was undone. A
    /// file the undo left at its target may be missing. INVALID_ARGUMENT (core) naming the files that are new, changed
    /// or gone: the undo of the first move would not know them.
    /// </summary>
    [[nodiscard]] core::result<void> check_same_move(
      const script_move_folders &folders,
      const script_move_plan &plan,
      std::span<const script_move_file> earlier
    );

    /// <summary>
    /// A move that was made, for its undo.
    /// </summary>
    struct script_move_record {
        std::vector<script_move_file> files = {};
        std::vector<std::string> madeFolders = {};          // relative to the project's folder, parents first
    };

    /// <summary>
    /// Makes the move. After a failure everything done so far is taken back, 'outUnchanged' tells whether that worked,
    /// and the failure is answered.
    /// </summary>
    [[nodiscard]] core::result<script_move_record> carry_out_script_move(
      const script_move_folders &folders,
      const script_move_plan &plan,
      bool &outUnchanged
    );

    /// <summary>
    /// Takes a move back, the last file first. A file that changed since, or whose old place is taken, stays where it
    /// is. Answers the files that went back; 'outNotes' gets a sentence for each that stayed. The folders the move made
    /// stay for remove_made_folders(), since the .meta files of the scripts still lie in them.
    /// </summary>
    [[nodiscard]] std::vector<script_move_file> take_back_script_move(
      const script_move_folders &folders,
      const script_move_record &record,
      std::vector<std::string> &outNotes
    );

    /// <summary>
    /// Removes those of 'madeFolders' (of a record) that are empty.
    /// </summary>
    void remove_made_folders(const script_move_folders &folders, const script_move_record &record);
}
