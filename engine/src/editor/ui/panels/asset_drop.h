#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Files and folders dropped on the Assets panel (asset_browser_panel.h): the plan of a drop, made before anything is
// copied (what it copies where, the folders it creates, its count, its size, the free space, what is left out), the
// question's sentences, and the frame task that imports the planned files over several frames as one undo step.

namespace conjure::assets {
    class asset_database;
}

namespace conjure::editor::ui {

    /// <summary>
    /// One file of a planned drop.
    /// </summary>
    struct drop_file {
        std::string source = "";        // its path on disk, UTF-8, in the form that reads it (extended where needed)
        std::string assetPath = "";     // where it lands, "assets://Sprites/hero.png" (in place: the asset it is)
        u64 size = 0;                   // bytes, 0 when it cannot be read
        u32 rank = 0;                   // import_rank
        bool inPlace = false;           // inside the project's assets: imported where it is, nothing copied
    };

    /// <summary>
    /// What a drop will do, worked out before anything is written. A folder brings its files at every level under a
    /// folder of its name (sidecar .meta files, names starting with ".", Thumbs.db and desktop.ini left out); a folder
    /// inside the project's assets imports its files where they are; loose files land in the open folder.
    /// </summary>
    struct drop_plan {
        std::string folder = "";                    // where it copies to, under assets:// ("textures/ui", "" the top)
        std::vector<drop_file> files = {};          // to import: by rank, by asset path inside a rank
        std::vector<std::string> newFolders = {};   // asset paths of the folders to make, outermost first: those the
                                                    // copies need and the dropped folders that hold nothing
        std::vector<std::string> unreadable = {};   // folders that cannot be listed (a WARN says why)
        std::vector<std::string> folderLinks = {};  // links to folders, left out (never followed)
        std::vector<std::string> unnamable = {};    // files and folders left out because '#' is in their path
        usize unnamableFolders = 0;                // among unnamable, a whole folder is one skip
        std::vector<std::string> blockedFiles = {};    // the open destination contains '#'
        std::vector<std::string> blockedFolders = {};
        bool reported = false;                      // something of the drop was left out, and a WARN said so
        std::vector<std::string> reviewNames = {};  // the files in the folded list, only for a drop that asks
        std::vector<std::string> takenNames = {};   // occupied destinations, in the order seen
        std::vector<std::string> unavailable = {};  // neither files nor folders
        usize taken = 0;                            // files left out because their destination name is taken
        usize copied = 0;                           // files of 'files' copied in (not in place)
        u64 bytes = 0;                              // the size of 'files'
        u64 copiedBytes = 0;                        // the size of the copied ones, which the disk must take
        std::optional<u64> freeBytes = std::nullopt;    // free space on the assets folder's volume, when known
        bool stopped = false;                       // the walk stopped past the file cap: the plan is not whole
        bool single = false;                        // one dropped file alone: one asset.import, as a typed path
    };

    /// <summary>
    /// The order a drop imports its files in: 0 for everything else (plain data, images, files no importer reads),
    /// 1 for .gltf, .glb and .font.json, 2 for .ui.json, 3 for .uiregistry.json (these look the files they name up by
    /// their asset paths, so those must be imported first). Ignores letter case.
    /// </summary>
    [[nodiscard]] u32 import_rank(std::string_view path) noexcept;

    /// <summary>
    /// Plans a drop of 'paths' (UTF-8, files or folders). Folders are listed one at a time with
    /// core::vfs::list_native_directory (long paths read, links never followed): a subfolder that cannot be listed is
    /// left out and logged (WARN) with the reason, a link to a folder is left out and named. Each copied file's
    /// destination keeps the on-disk spelling of the project folders it lands in; a destination that is taken is left
    /// out (a drop never overwrites) and counted. Stops listing once more than 'fileCap' files are found (stopped).
    /// Without a project the plan is empty. What is copied goes into 'folder' under assets:// ("" for its top): the
    /// panel's open folder.
    /// </summary>
    [[nodiscard]] drop_plan plan_drop(
      editor_context &context,
      std::span<const std::string> paths,
      usize fileCap,
      std::string_view folder = {}
    );

    /// <summary>
    /// A path under assets:// as a person typed it (with or without the scheme), with the part of it that exists
    /// spelled as the disk spells it: "textures/stone.cmat" for "Textures/stone.cmat" where assets/textures is there
    /// and the disk ignores letter case. An asset registered under another spelling would show in a folder of its own.
    /// A full path, or one with another scheme, is given back as it is.
    /// </summary>
    [[nodiscard]] std::string spelled_asset_path(editor_context &context, std::string_view path);

    /// <summary>
    /// The asset.import destination that puts 'source' (a path as a person types it: full, or relative to assets://)
    /// into 'folder' under its own name; nullopt where import's own choice is right: 'folder' is the top of assets://,
    /// or the source is in the project's assets already and imports where it is.
    /// </summary>
    [[nodiscard]] std::optional<std::string> import_destination(
      editor_context &context,
      std::string_view source,
      std::string_view folder
    );

    /// <summary>
    /// What Use default sets an import setting to. The Collision of a model becomes Exact, as in a model a person
    /// brings in. Any other setting is left out of the sidecar, which JSON null stands for. A model whose sidecar
    /// names no Collision has none, so nothing changes in a project until somebody asks.
    /// </summary>
    [[nodiscard]] core::json::document default_import_value(std::string_view importer, std::string_view key);

    /// <summary>Give only a fresh model copied in by a person the Exact import option.</summary>
    void seed_model_collision(editor_context &context, core::json::document &args);

    /// <summary>
    /// False when the free space is known and the copies need more of it.
    /// </summary>
    [[nodiscard]] bool fits_on_disk(const drop_plan &plan) noexcept;

    /// <summary>
    /// The question a drop asks before it imports: whether it is needed (more than
    /// asset_browser_panel::IMPORT_QUESTION_THRESHOLD files or IMPORT_QUESTION_BYTES, past the file cap, or more than
    /// the disk has free), its sentences ("Import 240 files (3.1 MiB) into the project's assets?", then what is left
    /// out, or why it cannot import), the undo hint when files are copied, and whether its Import is offered (not
    /// past the cap, not without the disk space, not with nothing to import).
    /// </summary>
    struct drop_question {
        std::vector<std::string> lines = {};
        std::string hint = "";              // "One undo removes the files it copies.", or ""
        bool needed = false;
        bool canImport = true;
    };

    /// <summary>
    /// The question for 'plan'; 'fileCap' is the cap the plan was made with.
    /// </summary>
    [[nodiscard]] drop_question question_for(const drop_plan &plan, usize fileCap);

    /// <summary>
    /// Where a drop's import is: STARTING until its first tick created the folders, IMPORTING while files remain,
    /// then DONE (pushed as one undo step, or nothing to undo); after a Cancel, CANCELLING while what it did is taken
    /// back, then CANCELLED.
    /// </summary>
    enum class drop_phase : u8 {
        STARTING = 0,
        IMPORTING,
        CANCELLING,
        DONE,
        CANCELLED
    };

    /// <summary>
    /// What the import task and the panel's progress dialog share (the task writes, the dialog reads and asks to
    /// cancel). Main thread only.
    /// </summary>
    struct drop_progress {
        drop_phase phase = drop_phase::STARTING;
        usize done = 0;                 // files handled (imported, refused or skipped); falls while CANCELLING
        usize total = 0;
        usize copied = 0;               // files copied in: the undo step's
        bool cancelRequested = false;
        bool copies = true;             // false when every file is in the project already

        [[nodiscard]] bool running() const noexcept {
            return phase == drop_phase::STARTING || phase == drop_phase::IMPORTING || phase == drop_phase::CANCELLING;
        }
    };

    /// <summary>
    /// Imports one file as a typed path does (asset.import's own destination and in-project rule; a file no importer
    /// reads is refused, with a WARN), as one undo step.
    /// </summary>
    void import_single(editor_context &context, const drop_file &file);

    /// <summary>
    /// Imports a planned drop over several frames. The first tick holds the database's snapshot writes, creates the
    /// folders the copies need (asset.create_folder) and imports nothing, so a Cancel pressed as the progress shows
    /// lands before any file. Each later tick imports files in plan order for 'budgetSeconds' on 'clock' (at least
    /// one file): a copy through asset.import with keepUnclaimed (a file no importer reads stays as a NO_IMPORTER
    /// record), a file inside assets through asset.import in place (recording nothing; one whose record names no
    /// importer is skipped quietly). Every step is gathered into one undo entry (command_dispatcher::run_step) pushed
    /// once at the end, "Import N files" for the N files copied; while playing the pairs go to the play controller's
    /// file edits. The entry holds no file contents: its undo moves the files into the undo folder, where the redo
    /// finds them (undo_payload_store.h). A drop that copied nothing but made folders is a step of its own
    /// (folders_label); one that did neither pushes nothing. A cancel (drop_progress::cancelRequested) takes back
    /// every step within the same time a tick, newest first: the files, then the folders, deepest first. Its first
    /// tick only turns to CANCELLING, so the dialog can say so. release_engine while running takes back what is left
    /// at once; after the end it only lets go of what it holds.
    /// </summary>
    class drop_import_task final : public frame_task {
        private:
            std::shared_ptr<drop_progress> mProgress = {};
            drop_plan mPlan = {};
            undo_entry mEntry = {};
            const core::clock *mClock = nullptr;
            assets::asset_database *mHeld = nullptr;   // the database whose snapshot writes are held, or nullptr
            f64 mBudgetSeconds = 0.0;
            usize mNext = 0;                            // the next file of the plan

        public:
            drop_import_task(
              std::shared_ptr<drop_progress> progress,
              drop_plan plan,
              f64 budgetSeconds,
              const core::clock &clock
            );
            ~drop_import_task() override;

        public:
            [[nodiscard]] bool tick(editor_context &context) override;
            void release_engine(editor_context &context) override;

        private:
            void start(editor_context &context);
            void import_one(editor_context &context, const drop_file &file);
            void take_back(editor_context &context);
            void finish(editor_context &context);
            void cancel(editor_context &context);
            void release_snapshot();
    };

    /// <summary>
    /// "Import 1 file", "Import 12 files": the label of a drop's undo step.
    /// </summary>
    [[nodiscard]] std::string import_label(usize count);

    /// <summary>
    /// "Create folder 'assets://art'", "Create 3 folders": the label of a drop that made folders and copied no file.
    /// </summary>
    [[nodiscard]] std::string folders_label(std::span<const std::string> folders);
}
