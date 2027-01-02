#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// One undo step over several prefab and scene files (#395). A change of a prefab can rewrite other files with it: the
// older prefabs and scenes that hold it are converted, a model brings its generated prefab. All of them, and what the
// change does to the open scene's text, are one step.
//
// The step expects every file in place, before and after: it replaces contents, and neither makes nor removes a file.
// It writes the files in the order of its list, the containing files first and the changed prefab last, and Undo goes
// the other way. So at no moment an older file stands beside a newer version of the prefab it holds. Every file is read
// before the first is written, and one that is read-only fails the step there. When a write or the import fails, what
// was written is written back in reverse, and the step can be tried again. A file that holds already what a run would
// write is left alone.
//
// Whether a file is still what the step left is decided by its contents, and by where its asset lives. Undo and Redo
// do not touch a file that another program changed, moved, or deleted since: it is that program's now. The rest of the
// step still goes, and one WARN names the file and says how to take it along after all. The changed prefab, or a model
// and its prefab, are the change itself: when one of them is not touched, neither is the other, nor what the step did
// to the open scene's text, which fits the prefab as that file has it. A converted file is by itself: a file that names
// the prefabs in it reads right beside either version of them, and so does an older file, which holds its copies
// whole. Only Redo beside a converted file that is an older file once more is refused (STALE_STATE): it would write a
// newer prefab than the one that file was written for. The first run of a step stops at any file that is not what its
// plan read (STALE_STATE), as nothing is done yet.
//
// A model that renews its prefab takes the older files that hold the prefab along as well. Its step is the import's,
// which writes the model and the prefab its own way: the converted files are run inside it (convert_inside), and the
// prefab's record keeps them, so Undo and Redo of the import run them with the prefab.
//
// A step made while the game plays writes its files and leaves the scene alone: its rows are about the game's scene,
// and no copy follows a prefab there. Stop fits them to the scene of before Play and brings that scene to them
// (settle_after_play), and only then History gets the step.

namespace conjure::assets {

    class asset_database;
}

namespace conjure::editor {

    class editor_context;
    class undo_payload;
}

namespace conjure::editor::filing {

    enum class role : u8 {
        APPLIED,            // the prefab the person changed
        CONVERTED,          // an older prefab that holds it
        CONVERTED_SCENE,    // an older scene that holds it
        MODEL,              // a model's file
        GENERATED_PREFAB    // the prefab made from a model
    };

    /// <summary>
    /// The contents of a file at one end of the step: in memory, or in a file of the undo folder when the step's files
    /// together are more than undo_payload_store::INLINE_LIMIT.
    /// </summary>
    struct contents {
        std::string text = "";
        std::shared_ptr<undo_payload> stored = {};
        u64 digest = 0;
        u64 bytes = 0;
    };

    struct file {
        std::string path = "";      // "assets://props/car.prefab.json"
        assets::asset_id id = {};   // the asset the file was when the step was made; null: nobody recorded it
        contents before = {};
        contents after = {};
        role is = role::CONVERTED;
    };

    /// <summary>
    /// A part the step hands to a prefab, for the question about unsaved changes: until the scene is saved its file
    /// still has the part as its own.
    /// </summary>
    struct handed_part {
        std::string part = "";
        std::string prefab = "";
        core::uuid guid = {};       // the part's entity in the scene the step was made in
    };

    struct history {
        // In the order the step writes them: the containing files first, the changed prefab last.
        std::vector<file> files = {};
        // What the step changes in the open scene's text (the rows of scene.restore_text); an empty array when it
        // changes nothing there.
        core::json::document rows = core::json::document::array();
        // The open scene the rows are about, as editor_context::scene_generation() counts it; execute() sets it.
        // Not its path: a scene that was saved under another name is the same scene.
        u64 sceneGeneration = 0;
        std::string label = "";
        std::vector<handed_part> handed = {};
        // Converted files the record does not hold, as they did not fit: Undo leaves them converted.
        std::vector<std::string> left = {};
        usize rowsBytes = 0;                // what the rows take, for memory()
        // Whether the open scene's text has the rows. A run that did not touch the files of the change leaves the
        // text as well, so it can differ from the side History has the step on.
        bool rowsStand = false;
        // The step was made while the game played: the rows are about the game's scene, and nothing brought any
        // scene to them yet. settle_after_play() ends that.
        bool waitsForStop = false;

        [[nodiscard]] usize memory() const noexcept;
    };

    /// <summary>
    /// The older files a change of a prefab writes as files of today in the same step: the prefabs and scenes from
    /// before version 2 that hold the prefab, directly or through others, and the older prefabs with copies inside
    /// them. Each keeps the look it has, against the prefabs as they were before the change, and follows them from
    /// then on.
    /// </summary>
    struct older_files {
        std::string name = "";                      // the changed prefab, as the Console names it
        std::vector<file> files = {};               // the containing files first
        std::vector<std::string> prefabs = {};      // the asset paths of the converted prefabs
        std::vector<std::string> scenes = {};       // and of the converted scenes
        // The older files that hold it and stay as they are: each with its asset path and why it stays
        std::vector<std::pair<std::string, std::string>> stayed = {};
        // The files that hold it and can't be read, so nobody knows whether they are older files: each with its
        // asset path and what the reader said
        std::vector<std::pair<std::string, std::string>> unread = {};
    };

    /// <summary>
    /// The older files around 'prefab' as files of today, worked out with the prefabs as they are published and as
    /// their files say now: so before the change of 'prefab' is written. Nothing is written here.
    /// </summary>
    [[nodiscard]] older_files older_files_around(
      editor_context &context,
      const assets::asset_database &database,
      const assets::asset_id &prefab
    );

    /// <summary>
    /// Says in the Console what became of the older files around a changed prefab. 'done' opens each sentence and
    /// says what changed it: "Applied 'wheel'."
    /// </summary>
    void say_converted(std::string_view done, const older_files &converted);

    /// <summary>
    /// What convert_inside ran: the step, and whether undo has room for it.
    /// </summary>
    struct inside_step {
        std::shared_ptr<history> ran = {};
        bool kept = false;
    };

    /// <summary>
    /// Runs a step of converted files inside another command, before that command writes the prefab they hold.
    /// When undo has no room for them they stay converted, and one WARN names how many (as for execute()).
    /// STALE_STATE when a file is not what 'files' says it was, IO_ERROR naming the file when a write or the import
    /// fails: every file is as before then.
    /// </summary>
    [[nodiscard]] core::result<inside_step> convert_inside(
      command_invocation &invocation,
      std::vector<file> files,
      std::string label
    );

    /// <summary>
    /// Ends what convert_inside began, once the command around it wrote its prefab. With 'inverse' the step's
    /// record goes to it, together with the undo files it holds; without one, and for a step undo has no room for,
    /// the record is let go.
    /// </summary>
    void keep_inside(inside_step &step, command_inverse *inverse);

    /// <summary>
    /// Takes back what convert_inside wrote, when the command around it could not write its prefab after all.
    /// </summary>
    void take_back_inside(command_invocation &invocation, inside_step &step);

    /// <summary>
    /// Hands the converted files a model's prefab took along to the prefab's record 'inverse'.
    /// </summary>
    void hold_files(command_inverse &inverse, std::shared_ptr<history> saved);

    /// <summary>
    /// The converted files a model's prefab took along, kept on the prefab's record; null for any other record.
    /// </summary>
    [[nodiscard]] history *held_files(const asset_edit *edit) noexcept;

    /// <summary>
    /// Makes one side of a file from its text.
    /// </summary>
    [[nodiscard]] contents contents_of(std::string text);

    /// <summary>
    /// Runs the step in 'saved' for the first time and fills 'outcome' with its record. Before the first write it asks
    /// whether undo has room: for everything; else for the step without its converted files, which stay converted then
    /// (one WARN names them, and says that earlier undo steps on them no longer work); else UNDO_TOO_LARGE with
    /// invocation.errorDetails filled, or a run without a record when the request allows one. STALE_STATE when a file
    /// is not what 'saved' says it was, IO_ERROR naming the file when a write or the import fails: every file is as
    /// before then, and so is the scene.
    /// </summary>
    // The optional immediate draft rejoin participates in rollback. Neither its document
    // nor its callback becomes part of the history used later by Undo and Redo.
    using draft_rejoin = std::function<core::result<void>()>;

    [[nodiscard]] core::result<command_outcome> execute(
      command_invocation &invocation,
      command_outcome outcome,
      std::shared_ptr<history> saved,
      const draft_rejoin &rejoin = {}
    );

    /// <summary>
    /// History's half: takes the step back ('undo') or makes it again.
    /// </summary>
    [[nodiscard]] core::result<command_outcome> replay(command_invocation &invocation, history &saved, bool undo);

    /// <summary>
    /// Whether 'inverse' holds a step that was made while the game played and waits for Stop.
    /// </summary>
    [[nodiscard]] bool waits_for_stop(const command_inverse &inverse) noexcept;

    /// <summary>
    /// Stop, after the scene of before Play is back and the pins are its own changes: every step among 'kept' that
    /// waits (waits_for_stop) gets the rows that fit this scene (support::rows_after_play), and the scene is brought
    /// to them with the prefabs as they are published now. Undo and Redo of the step work on this scene from then
    /// on. With 'sceneStays' false the scene is thrown away next, and the steps keep their files alone; so does a
    /// step whose rows do not fit, with an ERROR that names it.
    /// </summary>
    void settle_after_play(editor_context &context, std::span<command_inverse> kept, bool sceneStays);

    /// <summary>
    /// Imports files a step just wrote, in one go and before it returns, and tells the editor about each. The first
    /// failure, with the file's name.
    /// </summary>
    [[nodiscard]] core::result<void> import_files(editor_context &context, std::span<const assets::asset_id> ids);

    /// <summary>
    /// Waits for every prefab of the open scene that is being read again, and for those that hold one of them. The
    /// scene's text can be joined with what the files say now afterwards. The wait ends at the first prefab that is
    /// not there in time, and after 30 seconds at the latest; such a prefab stays on its way.
    /// </summary>
    void wait_for_prefabs(editor_context &context);

    /// <summary>
    /// Hands 'saved' to the undo record 'inverse'.
    /// </summary>
    void keep_files(command_inverse &inverse, std::shared_ptr<history> saved);

    /// <summary>
    /// The step a record of history holds; null for any other record.
    /// </summary>
    [[nodiscard]] history *kept_files(const asset_edit *edit) noexcept;

}   // namespace conjure::editor::filing
