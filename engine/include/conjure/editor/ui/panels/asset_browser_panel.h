#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The asset browser (docs/design/04_editor.md 3.14; docs/design/04b_editor_widget_kit.md 3.16.11), drawn with the
// widget kit: a tree of the project's folders (kit::tree_view) beside what the open one holds, its folders first, then
// its primary assets, as a list (kit::table_view: Name in the code font, Type, Status; Type and Status resizable by
// the grips before them (their leading edges; Name takes what they leave), a double click on one giving it its width
// back) or as tiles (kit::grid_view), a divider between the two that drags (kit::split_view), under a tool strip with
// the filter, List and Tiles, the file to import and Import; all through asset.*, prefab.instantiate and script.open,
// with scenes opened through the workspace (scene.open behind its unsaved-changes question).
//
// - List and Tiles switch the view; the choice is kept per user (editor_user_settings::assetsView). A tile shows its
//   file type by a filled icon and a colour band (asset_tile.h) and its name without the ending that says the type,
//   which a file without a type of its own keeps; while a filter is typed, a second line names the folder it lies in;
//   an asset with a problem (a missing source) is dimmed and marked. A texture shows its own picture, which a job reads
//   small once its tile is on screen, and again after a reimport; the icon stands in until then (asset_pictures.h). An
//   audio clip has the icon of its kind, music or sound, and the list's Type column names it (clip_kinds.h, #383).
//   Selection, opening, menu, tooltip and filter are the list's. A switch brings the selected row into view.
// - The panel opens on the top of assets://. A click on a folder in the tree, or a double click on one in the list (or
//   Enter on it), opens it, and so does collapsing a folder above the open one. Links are leaves, never opened.
//   Hidden folders (".git") without an asset stay hidden. A folder's icon is an outline while the panel shows no
//   asset in it or below it but ones whose file is gone, and filled otherwise. A folder made or removed outside the
//   editor shows within a second or two (asset_folders.h). An open folder that goes gives way to the nearest one above
//   it that is still there; one that holds nothing says so.
// - The filter searches the open folder at every depth, as it is typed: it lists each asset whose path below that
//   folder holds its text, by that path, ignoring case for every letter that has one (Unicode simple case folding,
//   core::str::icontains_unicode): "player" finds Player.prefab.json and "écran" finds Écran.png. No locale rules
//   and no folds to several letters: "STRASSE" does not find straße.
// - What is imported from here, by the field, by a drop or by Assets > Import..., lands in the open folder
//   (import_folder), also while a filter is typed. The import field takes a file (absolute, or relative to assets://);
//   Enter in it, or Import, sends asset.import and clears it. Import is disabled while the field is empty.
// - An asset whose file is gone keeps its row (Missing source), unless another asset has its path now: that one's row
//   stands there alone. Rows, tiles and the selection go by the asset's uuid, never by its path.
// - The rows are kept between draws and built again only when the database's records (asset_database::revision),
//   the registered asset types (a module loaded or unloaded), the open folder or the filter change (code sweep F530).
// - A click selects a row (the selection is the panel's), and so do the arrow keys, in List as in Tiles. Del deletes
//   the selected file or folder while the view has the keyboard. The tree takes Del for its selected folder.
//   A folder offers Delete alone. Its files share one question, including the warning if Undo cannot keep them.
// - The pointer resting on a row shows its whole path and, for an asset, its uuid. A double click on a row, or Enter on
//   the row the keyboard is on (kit::table_row::activated), opens its asset: a scene is asked of the workspace
//   (take_open_scene_request), which opens it as File > Open scene does, asking first while the open scene has unsaved
//   changes. A prefab opens for editing (a model's prefab read-only). Pictures, sounds and models open in their
//   own tabs. A script opens by path (script.open).
//   Other files request Properties. A selection follows in that tab only while it is open and unlocked.
// - An asset's context menu (the right button released over it, which also selects it) starts with Properties.
//   Scripts then have Open script and Show in folder, followed by a separator. The usual items are Reimport, Change
//   to music or Change to sound (an audio clip, the kind it is not; one undo step), Open scene (a scene, as a double
//   click opens it), Instantiate (a prefab; disabled without an open scene), Copy UUID, then Delete. It closes when
//   rows that come or go would put another asset in its place.
// - List and Tiles carry a primary asset's uuid to the Scene view or the Hierarchy. A model's menu
//   also offers Create prefab, the file-only form of prefab.create.
// - Deleting the file behind the open scene asks first: a dialog, "Delete open scene", whose Close and delete closes
//   the scene and deletes its file (code sweep F656; disabled while playing, as the command refuses it then; a press
//   of it alone confirms, never Enter, as it destroys); every other asset is deleted at once and comes back with
//   undo. When that file is gone the open scene is the only copy left: the dialog says so, that Save writes the file
//   back and that undo cannot bring the scene back, and its button is Remove.
// - Without an asset database (no project, or a cooked one), or without an asset or a folder, the panel says so; a
//   filter that matches nothing shows an empty state whose Clear filter brings the rows back.
// - Files dropped on the editor window from the system (the workspace hands them over, offer_drop) are imported when
//   they were dropped on this panel: the pointer over its window as the panel next draws (kit::window_takes_drop: a
//   text field still being edited does not stop a drop, an open menu or dialog does). A drop anywhere else is left
//   for the workspace, which says so in the Console.
// - One dropped file is one asset.import, as a typed path is: a file no importer reads is refused with its reason. A
//   dropped folder brings its files at every level (not its sidecar .meta files, hidden names such as .git, Thumbs.db
//   or desktop.ini) under a folder of its name in the open one, as the system's file manager would copy it: with
//   textures open, Sprites/idle.png becomes assets://textures/Sprites/idle.png, and a file no importer reads (a
//   glTF's .bin) is kept as a record with no importer; several loose files dropped together land in the open folder.
//   A folder inside the project's assets imports its files where they are (recording nothing to undo). A destination
//   name already taken is left out (a drop never overwrites); destination folders keep the spelling the disk has for
//   them; subfolders that cannot be read and links to folders are left out and named in a WARN. Files that read
//   others by asset path import after them: .gltf, .glb and .font.json after the rest, .ui.json after those,
//   .uiregistry.json last.
// - The files are copied and imported over several frames (IMPORT_FRAME_BUDGET_SECONDS a frame), under a progress
//   dialog ("n of N") whose Cancel takes back everything the drop did; meanwhile the workspace's global shortcuts
//   wait. The drop is one undo step, "Import N files", that removes the files it copied and the folders it made. A
//   quit or a project open during the import cancels it.
// - More than IMPORT_QUESTION_THRESHOLD files or IMPORT_QUESTION_BYTES ask once, with the count and the size, before
//   anything is copied; so does a drop the disk has no room for (no Import then). Past IMPORT_COUNT_CAP files or
//   folders the listing stops and the question asks for smaller folders instead.

namespace conjure::editor::ui {

    /// <summary>
    /// A file selection for Properties or a file tab. An explicit Properties action overrides its lock.
    /// </summary>
    struct properties_request {
        std::string uuid = {};
        bool open = false;
        bool picture = false;
        bool sound = false;
        bool model = false;
    };

    class asset_folder_list;
    class asset_pictures;
    class clip_kinds;
    enum class clip_kind_shown : u8;
    struct drop_plan;
    struct drop_progress;
    class prompt;

    class CONJURE_API asset_browser_panel final : public editor_panel {
        public:
            /// <summary>
            /// The panel's registry name (the workspace's Window menu and layout key).
            /// </summary>
            static constexpr const char *REGISTRY_NAME = "assets";

            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): the filter
            /// and import fields (their edits' ids are kit::field_id of the key), the List and Tiles switch, Import,
            /// the table, the tiles, a row's context menu (keyed under the row's index in the table's rows) and a
            /// tile's, their items, the delete dialog and the empty states.
            /// </summary>
            static constexpr std::string_view FILTER_KEY = "filter";
            static constexpr std::string_view IMPORT_FIELD_KEY = "import_path";
            static constexpr std::string_view IMPORT_KEY = "import";
            static constexpr std::string_view TABLE_KEY = "asset_rows";
            static constexpr std::string_view VIEW_KEY = "view";
            static constexpr std::string_view TILES_KEY = "asset_tiles";
            static constexpr std::string_view MENU_KEY = "asset_menu";
            static constexpr std::string_view TILE_MENU_KEY = "tile_menu";
            static constexpr std::string_view PROPERTIES_ITEM = "properties";
            static constexpr std::string_view OPEN_SCRIPT_ITEM = "open_script";
            static constexpr std::string_view SHOW_IN_FOLDER_ITEM = "show_in_folder";
            static constexpr std::string_view REIMPORT_ITEM = "reimport";
            static constexpr std::string_view CLIP_KIND_ITEM = "clip_kind";
            static constexpr std::string_view OPEN_SCENE_ITEM = "open_scene";
            static constexpr std::string_view CREATE_PREFAB_ITEM = "create_prefab";
            static constexpr std::string_view INSTANTIATE_ITEM = "instantiate";
            static constexpr std::string_view COPY_PATH_ITEM = "copy_path";
            static constexpr std::string_view COPY_RELATIVE_ITEM = "copy_relative_path";
            static constexpr std::string_view COPY_UUID_ITEM = "copy_uuid";
            static constexpr std::string_view DELETE_ITEM = "delete";
            static constexpr std::string_view MISSING_DIALOG_KEY = "remove_missing";
            static constexpr std::string_view FOLDER_DIALOG_KEY = "delete_folder";
            static constexpr std::string_view DELETE_DIALOG_KEY = "delete_open_scene";
            static constexpr std::string_view NO_DATABASE_KEY = "no_database";
            static constexpr std::string_view FOLDERS_KEY = "tree";
            static constexpr std::string_view NO_ASSETS_KEY = "no_assets";
            static constexpr std::string_view NO_MATCH_KEY = "no_match";
            static constexpr std::string_view EMPTY_FOLDER_KEY = "empty_folder";
            static constexpr std::string_view IMPORT_DIALOG_KEY = "import_many";
            static constexpr std::string_view PROGRESS_DIALOG_KEY = "import_progress";

            /// <summary>
            /// The most files a drop imports without asking: more ask once, with the count and the size (a folder
            /// dropped by mistake can hold thousands).
            /// </summary>
            static constexpr usize IMPORT_QUESTION_THRESHOLD = 200;

            /// <summary>
            /// The most bytes a drop imports without asking, 100 MiB: more ask once, as more files do.
            /// </summary>
            static constexpr u64 IMPORT_QUESTION_BYTES = 100 * MIB;

            /// <summary>
            /// A drop stops listing past this many files, so a dropped drive root cannot hold the editor up: the
            /// question then has no Import and asks for smaller folders.
            /// </summary>
            static constexpr usize IMPORT_COUNT_CAP = 10000;

            /// <summary>
            /// How long a frame's share of a drop's import may run: files are imported until it is used up, at least
            /// one a frame.
            /// </summary>
            static constexpr f64 IMPORT_FRAME_BUDGET_SECONDS = 0.008;

            /// <summary>
            /// While imports the start put off run, every frame changes the records. The rows follow no more often than
            /// this many seconds apart then, and at once when the last import is done.
            /// </summary>
            static constexpr f64 IMPORTING_ROWS_SECONDS = 0.25;

        private:
            /// <summary>
            /// One row of the table: a primary asset of the database, or a folder in the open one.
            /// </summary>
            struct asset_row {
                std::string path = "";                  // the whole path ("assets://textures/cell.png")
                std::string name = "";                  // as listed: its path below the open folder
                std::string type = "";
                std::string status = "";
                std::string uuid = "";                  // "" for a folder
                u64 key = 0;                            // what a view knows it by: its uuid's hash, a folder's path's
                std::string hint = "";                  // the row's tooltip
                std::string_view tileIcon = {};         // the tile's icon and band, by the type (asset_tile.h)
                kit::colour_token tileBand = kit::colour_token::CLEAR;
                assets::asset_id picture = {};          // the texture its tile shows a picture of; null: none
                u64 payloadHash = 0;                    // of its last import, which tells a new picture is due
                assets::asset_id clip = {};             // the audio clip it is, whose kind the tile shows; null: none
                u64 settingsHash = 0;                   // of its import settings, where a chosen kind is
                bool model = false;                     // an imported glTF, not another use of the extension
                bool script = false;                    // by importer, even before the first successful import
                bool folder = false;
                bool empty = false;                     // a folder with no asset in it or below it
                bool problem = false;                   // its status is one to act on (a missing source)
                bool waiting = false;                   // the start put its import off and it has not had its turn

                // Two missing sources can have the same path. Only folders use a path as their identity.
                [[nodiscard]] const std::string &selection_key() const noexcept {
                    return folder ? path : uuid;
                }
            };

            /// <summary>
            /// One folder of the tree.
            /// </summary>
            struct folder_row {
                std::string full = "assets://";
                std::string path = "";                  // under assets:// ("textures/ui"), "" for its top
                std::string name = "";
                usize parent = 0;                       // its index in mFolders (the top's own: 0)
                u16 depth = 0;
                bool hasChildren = false;
                bool empty = true;                      // no asset in it or below it whose file is there
                bool holdsMissing = false;              // one whose file is gone
                bool link = false;
            };

            /// <summary>
            /// A missing source with surviving users waiting for a replacement or an explicit clear.
            /// </summary>
            struct missing_delete;

            /// <summary>
            /// An asset the panel may list: its path below assets://, its record's index, and whether its file is gone.
            /// </summary>
            struct listed_asset {
                std::string path = "";
                usize record = 0;
                bool missing = false;
            };

            /// <summary>
            /// A type's registered name or a status's name and its title as the Type or Status column shows it
            /// (display::asset_type_title, display::asset_status_title).
            /// </summary>
            struct worded_title {
                std::string name = "";
                std::string title = "";
            };

            std::vector<asset_row> mRows = {};          // folders, then assets, each by path, kept between draws
                                                        // (collect_rows)
            std::vector<folder_row> mFolders = {};      // the tree: the top first, each folder before those in it
            std::set<std::string, std::less<>> mLinkedFiles = {};    // listed as assets only
            std::vector<usize> mShownFolders = {};      // the tree's rows this frame: indices into mFolders
            std::vector<usize> mFolderRows = {};        // each folder's row in mShownFolders (NO_VIEW_ROW: hidden)
            std::set<std::string, std::less<>> mExpanded = {""};    // the folders whose folders the tree shows
            std::string mFolder = "";                   // the open folder, "" for the top of assets://
            std::optional<std::string> mTreeSelection = {};   // Del needs an explicit selection, never a fallback
            std::string mTreeMenuPath = "";
            math::vec2 mTreeMenuAt = math::vec2(0.0f, 0.0f);
            std::unique_ptr<asset_pictures> mPictures{};    // the pictures on the tiles of textures
            std::unique_ptr<clip_kinds> mClipKinds{};       // whether the audio clips shown are music or sounds
            std::unique_ptr<asset_folder_list> mDiskFolders{};  // the folders on the disk, empty ones included
            std::vector<worded_title> mTypeTitles = {};     // each type's title, worded once (a project has few)
            std::vector<worded_title> mStatusTitles = {};   // each status's title, worded once
            // What mRows was built from: the next draw builds them again only when one of these differs.
            const assets::asset_database *mBuiltDatabase = nullptr;
            u64 mBuiltRevision = 0;                     // asset_database::revision()
            u64 mFilesSince = 0;                        // discard hints predating the last asset leaving this folder
            u64 mBuiltTypes = 0;                        // the registered asset types' key
            u64 mBuiltScene = 0;                        // editor_context::scene_generation()
            f64 mBuiltAt = 0.0;                         // when, by the clock of the imports
            std::string mBuiltFilter = "";              // mFilter at the build
            std::string mBuiltFolder = "";              // mFolder at the build
            bool mRowsBuilt = false;                    // false before a build, and after a draw with no database
            std::string mFilter = "";
            std::string mImportPath = "";
            std::string mSelectedPath = "";
            u64 mSelectedKey = 0;                       // the selected row's asset_row::key: two assets may have one
                                                        // path (both files gone), and an asset may move
            std::unique_ptr<missing_delete> mPendingMissing{};  // an asset whose file is gone and that is still used
            struct folder_delete;
            std::unique_ptr<folder_delete> mPendingFolder{};
            struct move_state;
            std::unique_ptr<move_state> mMove{};
            bool mAskMissingRequested = false;          // its question opens at the panel's own level on the next draw
            std::string mPendingDeleteUuid = "";        // the open scene's asset, waiting for the confirmation
            std::string mPendingDeletePath = "";
            bool mPendingDeleteGone = false;            // its file is gone: the question says what Remove costs
            // The records a waiting question was last checked against: the disk is read again when they change.
            const assets::asset_database *mAskedDatabase = nullptr;
            u64 mAskedRevision = 0;
            std::optional<properties_request> mPropertiesRequest = std::nullopt;
            std::optional<std::string> mOpenSceneRequest = std::nullopt;   // a scene to open, for the workspace
            std::vector<std::string> mDropOffer = {};   // the paths dropped on the window, for the next draw
            std::unique_ptr<drop_plan> mPendingPlan{};      // a drop that asks first, kept for its answer
            std::shared_ptr<prompt> mImportList = {};       // what its question lists, put together once
            std::shared_ptr<drop_progress> mImport = {};    // the running (or just ended) drop import's progress
            std::string mMenuTarget = "";               // the asset's uuid or the folder's path, "" without a menu
            usize mMenuRow = 0;                         // its row then
            math::vec2 mTileMenuAt = math::vec2(0.0f, 0.0f);    // where a tile's menu was asked for
            bool mViewWarned = false;                   // the chosen view could not be saved, and the log says so
            bool mMenuDrawn = false;                    // this draw drew the row menu
            u32 mRowsDrawn = 0;
            bool mFolderOpened = false;                 // another folder was opened: the view goes to its top
            bool mRevealSelected = false;               // the view was switched: it shows the selected row
            bool mRevealFolder = false;                 // the tree scrolls to the open folder on the next draw
            bool mConfirmOpenRequested = false;         // the confirmation dialog opens on the next draw
            bool mImportQuestionRequested = false;      // the import question opens on the next draw
            bool mProgressRequested = false;            // the progress dialog opens on the next draw
            bool mDropTaken = false;                    // this draw took the offered drop

        public:
            asset_browser_panel();
            ~asset_browser_panel() override;

        public:
            /// <summary>
            /// The body begins at the window's edges (kit::panel_shell::set_flush): the strip and the table run across
            /// the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The Delete action of a row (tests call it directly). An asset is deleted at once through asset.delete.
            /// The file behind the open scene is not: it becomes the pending delete, and the next draw opens the
            /// confirmation dialog whose buttons are confirm_pending_delete() and cancel_pending_delete().
            /// An asset whose file is gone leaves the list, at once when no scene or prefab uses it and after a
            /// question that names them otherwise (confirm_missing_delete, cancel_missing_delete). A question that
            /// already waits is dropped for the new one.
            /// </summary>
            void request_delete(editor_context &context, std::string_view uuid, std::string_view path);

            /// <summary>
            /// True while the confirmation for deleting the open scene waits for an answer.
            /// </summary>
            [[nodiscard]] bool has_pending_delete() const noexcept {
                return !mPendingDeleteUuid.empty();
            }

            /// <summary>
            /// The asset path the confirmation asks about, "" when none is pending.
            /// </summary>
            [[nodiscard]] const std::string &pending_delete_path() const noexcept {
                return mPendingDeletePath;
            }

            /// <summary>
            /// The dialog's "Close and delete": one asset.delete with closeOpenScene, which deletes the scene's
            /// file and closes the scene (unsaved changes are dropped). Nothing happens when no delete is pending.
            /// While playing or paused the command refuses closeOpenScene, so nothing is sent and the delete stays
            /// pending: the dialog disables the button and asks to stop playing first. When the file went away or came
            /// back since the question was put, nothing is sent either and the dialog asks about what is there now.
            /// A scene whose file is gone and that others use turns into the question that names them.
            /// </summary>
            void confirm_pending_delete(editor_context &context);

            /// <summary>
            /// True while the question for removing an asset whose file is gone waits for an answer.
            /// </summary>
            [[nodiscard]] bool has_pending_missing_delete() const noexcept {
                return mPendingMissing != nullptr;
            }

            /// <summary>
            /// Remove References clears editable fields and removes the missing asset in one step. Remove Anyway, its
            /// name when some places can't be cleared, leaves those as dead links.
            /// Closing an open scene also requires its separate confirmation.
            /// Nothing without a pending one, or when the file is back. When something else uses the asset by now, the
            /// question stays and names what does. It also stays, with the reason, when the command refuses.
            /// </summary>
            void confirm_missing_delete(editor_context &context);

            /// <summary>
            /// The question's "Cancel": the asset stays listed.
            /// </summary>
            void cancel_missing_delete() noexcept;

            /// <summary>
            /// The dialog's "Cancel": forgets the pending delete; the scene and its file stay.
            /// </summary>
            void cancel_pending_delete() noexcept;

            /// <summary>
            /// Opens an asset as a double click on its row does: a scene (".scene.json") becomes the request the
            /// workspace takes (take_open_scene_request), a prefab opens in a separate view, and a script opens
            /// by path through script.open. Other files ask for Properties. Returns whether an open was requested.
            /// </summary>
            bool open_asset(editor_context &context, std::string_view path, std::string_view uuid);

            /// <summary>Instantiate places a copy in the level, waiting for outstanding imports when needed.</summary>
            bool instantiate(editor_context &context, std::string_view uuid);

            /// <summary>
            /// Takes the scene the panel last asked to open (its asset path), once: the workspace opens it through
            /// request_open_scene, which asks first while the open scene has unsaved changes (scene.open drops them and
            /// clears the undo stack). nullopt when none is waiting.
            /// </summary>
            [[nodiscard]] std::optional<std::string> take_open_scene_request() noexcept;

            /// <summary>
            /// Takes this frame's file selection or explicit Properties request once. Folders send neither.
            /// </summary>
            [[nodiscard]] std::optional<properties_request> take_properties_request() noexcept;

            /// <summary>
            /// Paths dropped on the editor window (UTF-8, files or folders), copied in place of any offered before. The
            /// panel's next draw imports them (import_files) when they land on its window (kit::window_takes_drop),
            /// and leaves them for withdraw_drop() otherwise.
            /// </summary>
            void offer_drop(std::span<const std::string> paths);

            /// <summary>
            /// Takes the offer back once the panels drew (the workspace's step): true when this panel's draw took it
            /// to import, false when it was not taken (dropped elsewhere, the panel closed or behind another tab, a
            /// menu or dialog open). Either way nothing is kept for a later draw.
            /// </summary>
            [[nodiscard]] bool withdraw_drop() noexcept;

            /// <summary>
            /// Imports dropped paths (see the header comment). The drop is planned first (plan_drop: every file
            /// listed, counted and sized before anything is copied). A single file is one asset.import; anything else
            /// starts the import over several frames, whose progress dialog the next draw opens. A drop past
            /// IMPORT_QUESTION_THRESHOLD files or IMPORT_QUESTION_BYTES, past IMPORT_COUNT_CAP, or larger than the free
            /// disk space waits instead for the question the next draw opens, with its plan kept for the answer; a
            /// drop while one waits replaces it. Refused (a WARN) while an import runs.
            /// </summary>
            void import_files(editor_context &context, std::span<const std::string> paths);

            /// <summary>
            /// True while the question about a drop waits for an answer.
            /// </summary>
            [[nodiscard]] bool has_pending_import() const noexcept {
                return mPendingPlan != nullptr;
            }

            /// <summary>
            /// True while a drop's files are being imported (the progress dialog is up).
            /// </summary>
            [[nodiscard]] bool importing() const noexcept;

            /// <summary>
            /// The running import's files handled so far and its files in all, (0, 0) when none runs.
            /// </summary>
            [[nodiscard]] std::pair<usize, usize> import_progress() const noexcept;

            /// <summary>
            /// The progress dialog's Cancel: the import stops at its next frame and takes back everything it did.
            /// Nothing when no import runs.
            /// </summary>
            void cancel_import() noexcept;

            /// <summary>
            /// The rows the last draw drew (the list's or the tiles' visible ones).
            /// </summary>
            [[nodiscard]] u32 rows_drawn() const noexcept {
                return mRowsDrawn;
            }

            /// <summary>
            /// The path of the selected row's asset, "" when none is selected.
            /// </summary>
            [[nodiscard]] const std::string &selected_path() const noexcept {
                return mSelectedPath;
            }

            /// <summary>
            /// The folder under assets:// an import from the editor goes to ("textures/ui", "" for the top): the open
            /// one, or the nearest above it that is still on the disk.
            /// </summary>
            [[nodiscard]] std::string import_folder(editor_context &context) const;

            /// <summary>
            /// The filter's text: an asset is listed when its path below the open folder holds it, ignoring case by
            /// Unicode simple case folding ("écran" finds Écran.png; no locale rules).
            /// </summary>
            [[nodiscard]] const std::string &filter() const noexcept {
                return mFilter;
            }

        private:
            void draw_strip(editor_context &context);

            /// <summary>
            /// Builds the rows again when the database (its address, or the engine bound since: scene_generation), its
            /// records (asset_database::revision), the registered asset types, the open folder or the filter changed
            /// since the last build, and keeps them otherwise (code sweep F530). An open folder that is gone gives way
            /// to the nearest one above it.
            /// </summary>
            void collect_rows(const editor_context &context, const assets::asset_database &database);

            friend class editor_workspace;
            void reveal_file(editor_context &context, const assets::asset_id &id);

            /// <summary>
            /// Shows a file or folder by its place from the assets folder on ("assets/textures/door.png").
            /// </summary>
            void reveal_path(editor_context &context, std::string_view place);

            /// <summary>
            /// Builds mFolders from the folders the listed paths (relative to assets://) lie in and those on the disk.
            /// </summary>
            void collect_folders(std::span<const listed_asset> listed, std::span<const std::string_view> pending);

            /// <summary>
            /// True when mFolders holds the disk's folders as they are now: each of them, and no empty one that went.
            /// </summary>
            [[nodiscard]] bool shows_disk_folders() const;

            /// <summary>
            /// Opens a folder under assets:// ("" for its top). 'reveal' also opens the tree down to it.
            /// </summary>
            void open_folder(std::string folder, bool reveal);

            /// <summary>
            /// The tree of folders, 'width' wide, and what a click or a key in it asks for.
            /// </summary>
            void draw_folders(editor_context &context, f32 width, bool deletePressed);

            /// <summary>
            /// Shows the clicked entry in the file manager or copies the selected paths or identifiers.
            /// </summary>
            void draw_location(editor_context &context, const std::string &path, const asset_row *file);

            /// <summary>
            /// One folder action for the tree, the table and the tiles. The preview supplies the token and the
            /// reason for asking. Only a confirmed permanent deletion may bypass the history budget.
            /// </summary>
            void draw_folder_delete(editor_context &context, const std::string &path);
            void request_folder_delete(editor_context &context, const std::string &path);
            void draw_folder_question(editor_context &context);
            void confirm_folder_delete(editor_context &context);

            /// <summary>
            /// The title of a type's registered name (or an importer's id), worded the first time it is asked for and
            /// kept, so steady frames word nothing.
            /// </summary>
            [[nodiscard]] std::string_view title_of_type(std::string_view name);

            /// <summary>
            /// The title of a record's status ("Missing source" of MISSING_SOURCE), worded once as a type's is.
            /// </summary>
            [[nodiscard]] std::string_view title_of_status(std::string_view name);

            /// <summary>
            /// Selects a row; nullptr clears the selection.
            /// </summary>
            void select(const asset_row *row);
            void select_for_move(usize index, kit::select_mode mode);
            [[nodiscard]] bool is_selected(const asset_row &row) const noexcept;

            /// <summary>
            /// The selected row's index once after the view was switched, for the new view to scroll to.
            /// </summary>
            [[nodiscard]] std::optional<usize> row_to_reveal();
            /// <summary>
            /// Draws the open folder as a list; true while the list has the keyboard.
            /// </summary>
            [[nodiscard]] bool draw_table(editor_context &context);

            /// <summary>
            /// The open folder as tiles (#183): the rows of draw_table, with its selection, opening and menu.
            /// </summary>
            [[nodiscard]] bool draw_tiles(editor_context &context);

            /// <summary>
            /// Del takes the same path as the selected row's Delete. Nothing once it is no longer listed.
            /// </summary>
            void delete_selected(editor_context &context);
            void draw_row_menu(editor_context &context, const asset_row &row, usize index);

            /// <summary>
            /// The menu asked for on a tile: it stays with its asset, and closes when that is no longer listed.
            /// </summary>
            void draw_tile_menu(editor_context &context);

            /// <summary>
            /// The kind of a row's audio clip as far as it is read (clip_kinds.h); UNKNOWN for any other asset.
            /// </summary>
            [[nodiscard]] clip_kind_shown kind_of(editor_context &context, const asset_row &row);

            /// <summary>
            /// The items of an asset's menu, for its row and its tile.
            /// </summary>
            void draw_menu_items(editor_context &context, const asset_row &row);

            /// <summary>
            /// Opens what a double click or Enter chose: a folder in the panel, an asset through open_asset.
            /// </summary>
            void open_row(editor_context &context, usize index);

            /// <summary>
            /// Shows the open folder in another view and keeps the choice in the user settings.
            /// </summary>
            void choose_view(editor_context &context, assets_view view);
            void draw_delete_confirmation(editor_context &context);
            void draw_missing_question(editor_context &context);

            /// <summary>
            /// Asks what happens to an asset's references when others use it, else deletes it if that is confirmed.
            /// False when neither happened.
            /// </summary>
            bool send_delete(
              editor_context &context,
              std::string_view uuid,
              std::string_view path,
              bool closesScene,
              bool confirmed
            );

            /// <summary>
            /// Remembers the records the waiting question was checked against.
            /// </summary>
            void note_question_checked(editor_context &context);

            /// <summary>
            /// True once for each change of the asset records since then: the disk is read again only for one, not
            /// every frame.
            /// </summary>
            [[nodiscard]] bool question_is_stale(editor_context &context);

            /// <summary>
            /// False once the asset is gone from the records or its file is back while the question for it waits. Reads
            /// the disk (support::presence_of, the test of asset.delete), and updates what the question says.
            /// </summary>
            [[nodiscard]] bool missing_delete_applies(editor_context &context);
            void draw_import_question(editor_context &context);
            void draw_import_progress();
            void cancel_pending_import() noexcept;

            /// <summary>
            /// Runs a planned drop: one asset.import for a single file, else the import task and its progress dialog.
            /// </summary>
            void start_import(editor_context &context, drop_plan plan);
    };
}
