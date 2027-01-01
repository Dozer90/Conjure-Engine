#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/ui/panels/toolbar_panel.h"
#include "conjure/editor/ui/prompt.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/editor/ui/start_screen.h"
#include "conjure/editor/ui/status_bar.h"

#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The workspace (docs/design/04_editor.md 3.14, D12, D17): what the editor window shows.
//
//   menu bar     File, Edit, Assets, Entity, Play, Window, and Help. The Hierarchy marks the unsaved scene.
//   toolbar      a fixed strip drawn with the widget kit (toolbar_panel): tools, space, snap, play controls, layout
//                (undo and redo are the Edit menu's and Ctrl+Z / Ctrl+Y)
//   dockspace    the panels, docked; a pass-through central node
//   status bar   a fixed strip drawn with the widget kit (status_bar): the AI port and clients (only while a
//                transport is open), build and GPU, fps
//
// While no project is open the start screen (start_screen) takes the place of everything below the menu bar: no
// toolbar, panel or status bar is drawn (the Theme editor and the Preferences window are, over it).
//
// The panels' tabs are the widget kit's dock chrome (docs/design/04b_editor_widget_kit.md 3.16.8): the workspace keeps
// it on its ImGui context (kit::dock_chrome), submits the dockspace inside a kit::dockspace_scope, and paints every
// open panel's decoration at the end of its draw, over ImGui's tab bars, which draw no ink of their own. Tabs have no
// close button: a right click on a panel's tab (its header when it is alone in its node, its title bar while it is
// loose) opens the tab's context menu at the pointer, a kit menu with Close, Close others (the other panels of its
// node), Undock (into a floating node of its own) and Reset layout, each disabled where it cannot act; the Window menu
// shows and hides panels too.
//
// The layout (where every panel is docked, and which panels are open) is kept in the project's
// .conjure/editor_layout.ini through the project:// mount, never through ImGui's own file I/O (io.IniFilename stays
// null): it is loaded when the UI layer attaches (or before the first dockspace), saved whenever ImGui reports a
// change (io.WantSaveIniSettings) and when the layer detaches. A project without that file, or whose file holds no
// dock state for the workspace's dockspace, gets the default layout of 3.14, built with ImGui's DockBuilder on the
// first draw whose display is not degenerate; until then nothing is saved. Window > Reset layout and
// editor.layout.reset rebuild that default.
//
// Shift+F1 takes the mouse back even over a modal. F5 plays, pauses, and resumes unless a game holds both the mouse
// and keyboard. Other global shortcuts wait while a modal is up, including Ctrl+Z, Ctrl+Y, Ctrl+S, and Shift+F5.
// Ctrl+D (Duplicate) and F (Focus) also wait during text input. Ctrl+Z and Edit > Undo in Properties take the
// displayed file's waiting edits first. Opening or creating a project, Quit, and closing the window ask about
// stopping a running export, then about unapplied import settings. Those actions, opening a scene, and New Scene
// ask about unsaved scene changes before going on (Save, Discard, Cancel). Every action goes through the
// command dispatcher as the UI client (client 0); only UI state (which panels are open, the layout, the gizmo tools)
// is written directly. Main thread only.
//
// The project trust question (decision D27: "Do you trust the authors of this project?") is a kit dialog shown while
// the context's trust_prompt() names a project, over the start screen or the panels. It waits for an action held
// by another question or Save scene as, and closes when the person answers it or a client trusts the project.
//
// A change of the UI that is too large to undo asks "Continue without undo?" while the context's unrecorded_prompt()
// names it; nothing was changed when the dialog comes. It opens after the trust question and after a drop's import, and
// closes a dialog that is up (the one that sent the request). The Undo History page of the Preferences window
// (Edit > Preferences...) sets the limits, and turns the question back on once its Don't Ask Again was ticked. That
// window works on the start screen too; it and Project Settings are windows of their own, which no layout holds.
//
// Assets > Create > Script... and Assets > Compile scripts (code sweep W5-EDITOR-MENUS-B) send script.create, and
// script.compile followed by script.reload, from the UI client; the compile's answer arrives frames later through a
// support::tracked_command (editor/ui/ui_common.h, private), which this header only names. A build that failed with
// an error among its diagnostics opens the Script errors dialog with them; any other refusal is a message, except a
// compile the engine cancelled as it went away (a project switch, the editor closing), which shows nothing.
//
// Entity > Attach script... lists the scripts among script.list's classes and the loaded ones and attaches to each
// selected object missing the class. Create prefab acts on the primary selection alone (code sweep W5-EDITOR-MENUS-C).
// It sends prefab.create, whose answer arrives through a second
// tracked request once the new prefab loaded: a refusal stays in the dialog while it is up, and is a message once it
// was cancelled (unless the engine cancelled the request as it went away).

namespace conjure::editor::ui {
    struct layout_menu_state;
    struct layout_snapshot;
    class new_project_form;
    class prefab_screen;

    namespace support {
        class folder_picker;
        struct prompt_tree;
        class tracked_command;
    }

    /// <summary>
    /// A command the menu bar fires with a fixed argument set.
    /// </summary>
    struct menu_request {
        std::string command = "";
        core::json::document args = core::json::document::object();
    };

    /// <summary>
    /// The project's layout file (D12), through the project:// mount.
    /// </summary>
    inline constexpr std::string_view LAYOUT_FILE = "project://.conjure/editor_layout.ini";

    /// <summary>
    /// The default layout's sizes at 100 % UI scale (3.14): the left column (Hierarchy), the right column
    /// (Inspector, Properties), the bottom row and the share of its width the left half takes (Assets, Persist,
    /// Profiler, History; Console and AI session take the rest), the mockup's "1.45fr 1fr" either side of the 1 px
    /// splitter (946 of the 1599 px a 1600 px row leaves). They scale with the UI (the font size over 13 px).
    /// </summary>
    inline constexpr f32 DEFAULT_LEFT_WIDTH = 262.0f;
    inline constexpr f32 DEFAULT_RIGHT_WIDTH = 340.0f;
    inline constexpr f32 DEFAULT_BOTTOM_HEIGHT = 236.0f;
    inline constexpr f32 DEFAULT_BOTTOM_LEFT_SHARE = 1.45f / 2.45f;

    /// <summary>
    /// An answer to the unsaved-changes prompt.
    /// </summary>
    enum class unsaved_choice : u8 {
        SAVE = 0,       // save the scene (Save scene as first when it has no file yet), then go on
        DISCARD,        // go on and lose the changes
        CANCEL          // do nothing
    };

    class CONJURE_API editor_workspace {
        friend class editor_layer;

        public:
            /// <summary>
            /// How many draws a drop waits for the pointer's position while the platform has not told it (Wayland
            /// gives none with a drop, only with the next motion): past them the drop is let go.
            /// </summary>
            static constexpr u32 DROP_POSITION_WAIT_FRAMES = 6;

            /// <summary>
            /// The Console line (INFO) of a drop the editor did not import: dropped elsewhere than on the Assets
            /// panel, with the panel closed or behind another tab, with a menu or dialog open, or held past
            /// DROP_POSITION_WAIT_FRAMES without a pointer position.
            /// </summary>
            static constexpr std::string_view DROP_NOT_TAKEN_LINE = "Drop files on the Assets panel to import them.";

        private:
            struct panel_instance {
                std::string name = "";
                std::unique_ptr<editor_panel> panel = nullptr;
                bool lastOpen = true;                   // open state at the last draw (a change marks the layout dirty)
            };

            /// <summary>
            /// What raises the unsaved-changes prompt: an action that replaces the open scene or ends the session, held
            /// while the prompt asks, and before that while questions about an export or imports do (ends_engine).
            /// </summary>
            enum class pending_kind : u8 {
                OPEN_PROJECT = 0,   // File > Open project, File > Recent projects, the trust question's Trust and open
                CREATE_PROJECT,     // File > New project
                OPEN_SCENE,         // File > Open scene, a scene opened from the Assets panel
                NEW_SCENE,          // File > New scene
                CLOSE_PROJECT,      // File > Show Start Screen
                QUIT                // File > Quit, closing the window (request_close)
            };

            enum class import_step : u8 {
                ASK = 0,
                SHOW_PROGRESS,  // one frame naming the file before the synchronous import
                APPLY,
                DISCARD         // only once the action succeeds, in case the next question is cancelled
            };

            struct CONJURE_API pending_action {
                explicit pending_action(pending_kind trigger);

                pending_kind kind;                      // no default: an action is held only with the trigger the
                                                        // prompt names, which the constructor takes
                std::string path = "";                  // project folder (UTF-8) or scene path
                std::string name = "";                  // CREATE_PROJECT: the project's name
                std::shared_ptr<const project_rename> rename = {};
                std::vector<std::string> starterItems = {};            // CREATE_PROJECT: optional IDs
                std::string projectTemplate = {};  // CREATE_PROJECT: stable ID, also across the save prompt
                project_open_mode mode = project_open_mode::TRUSTED;    // OPEN_PROJECT: with or without its code
                bool trustsFirst = false;               // OPEN_PROJECT: Trust and Reload, which trusts it on the way
                bool mayStopExport = false;             // the person chose Stop export
                import_step imports = import_step::ASK;
                bool sceneSettled = false;              // the person saved the open scene or chose Discard
            };

            /// <summary>
            /// The workspace's modal dialogs; one is up at a time (Save scene as has its own).
            /// </summary>
            enum class dialog_kind : u8 {
                NONE = 0,
                OPEN_PROJECT,
                NEW_PROJECT,
                OPEN_SCENE,
                IMPORT_ASSET,
                CREATE_FOLDER,
                CREATE_MATERIAL,
                CREATE_UI,
                IMPORT_MUSIC,
                IMPORT_SOUND,
                NEW_SCRIPT,
                SCRIPT_ERRORS,
                ATTACH_SCRIPT,
                WHICH_SCRIPT,
                COPY_SCRIPT,
                CREATE_PREFAB,
                UNSAVED_CHANGES,
                STOP_EXPORT,
                IMPORT_SETTINGS,
                ABOUT,
                MESSAGE
            };

            /// <summary>
            /// One diagnostic of the build Compile scripts ran and that failed (script.compile's COMPILE_FAILED), as
            /// the Script errors dialog lists it.
            /// </summary>
            struct script_diagnostic {
                std::string message = "";
                std::string summary = "";               // file:line for the location column
                std::string text = "";                  // full compiler code, location, and message for hover
                std::string script = "";                // absolute path in the assets folder, empty if not openable
                bool isError = false;                   // the severity: an error, or else a warning
            };

            // Show on Play can replace one front tab. Keep ids, never ImGui pointers, across frames.
            struct play_front {
                u32 node = 0;
                u32 tab = 0;
            };

            struct play_return {
                std::vector<play_front> fronts = {};
                u32 gameNode = 0;
                u32 gameTab = 0;
                u32 root = 0;
                u32 focus = 0;
                int gameOrder = -1;
                int previousOrder = -1;
                math::vec2 floatingPosition = {};
            };

            play_return mPlayReturn = {};
            panel_registry mPanels = {};
            property_drawer_registry mDrawers = {};
            std::unique_ptr<layout_menu_state> mLayouts{};
            std::unique_ptr<asset_picker> mAssetPicker{};
            std::vector<panel_instance> mInstances = {};
            std::vector<std::unique_ptr<editor_panel>> mRetiringPictures = {};   // release with the renderer at update
            std::shared_ptr<editor_context::pending_import_query> mPendingImportQuery = {};
            std::shared_ptr<editor_context::pending_list_query> mPendingListQuery = {};
            bool mListsFocused = false;
            bool mListsQuestion = false;
            std::string mPropertiesFocus = {};       // remembered while a menu popup has the keyboard
            kit::dock_chrome mDockChrome = {};                  // the dock chrome's hooks on the context drawn in
            std::vector<const kit::panel_chrome *> mDrawnChromes = {};  // this frame's panels, for the chrome's paint
            // By registry name: what the layout file says, and the last state of a module panel whose module left.
            std::vector<std::pair<std::string, bool>> mSavedOpenStates = {};
            core::event_subscription mModulePanelsSubscription = {};   // the consumer's on_records_changed
            toolbar_panel mToolbar = {};
            status_bar mStatusBar = {};
            start_screen mStartScreen = {};
            std::unique_ptr<prefab_screen> mPrefabScreen{};
            std::optional<pending_action> mAfterPrefab = {};
            std::optional<pending_action> mPending = std::nullopt;  // what a scene, export or import question holds
            std::vector<std::string> mSceneList = {};   // project.list_scenes, read when Open scene opens
            std::vector<std::string> mPanelsToHide = {};    // the Window menu's hides, done once the panels drew
            std::vector<std::string> mDroppedFiles = {};    // drop_files(), for the Assets panel at the next draw
            u32 mDropWaitFrames = 0;                        // draws a drop has waited for the pointer's position
            // Compile scripts' script.compile, whose answer arrives frames later; made by the first Compile scripts.
            // Braces, not '= nullptr': GCC needs tracked_command complete for the copy-initialised form.
            std::unique_ptr<support::tracked_command> mCompileRequest{};
            std::vector<script_diagnostic> mScriptDiagnostics = {};    // the last failed compile's, for Script errors
            usize mOpenDiagnostic = 0;         // last line opened, initially the first usable error
            std::string mScriptMessageWaiting = "";     // a compile's message held while another dialog is up
            std::string mScriptOpenRefusal = "";        // of the last line clicked in Script errors, held likewise
            // Create prefab's prefab.create, answered once the new prefab loaded; made by the first Create.
            std::unique_ptr<support::tracked_command> mPrefabRequest{};
            std::string mPrefabMessageWaiting = "";     // a refusal that came after the dialog closed, held likewise
            // The request of the last "Continue without undo", which may still be refused; and what it changes.
            std::unique_ptr<support::tracked_command> mUnrecordedRequest{};
            std::string mUnrecordedLabel = "";
            bool mUnrecordedDuplicate = false;           // select a copy made after the question, too
            std::string mUnrecordedMessageWaiting = "";     // its refusal, held likewise
            // A scene that waited for its imports while the open one got unsaved changes: its opening is asked for
            // anew once no dialog is up, so that the person decides about them. Shared with the action that waits.
            std::shared_ptr<std::string> mSceneToAskAgain = std::make_shared<std::string>();
            struct script_location {
                u64 scene = 0;
                u64 hash = 0;
                std::string name = "";
                std::filesystem::path picked = {};   // empty without a system file picker
                std::filesystem::path target = {};   // nonempty only for a copy into the project
                std::string folder = "";
            };
            script_location mLocate = {};
            struct attach_target {
                core::uuid guid = {};
                u64 entity = 0;
                std::string name = {};
            };
            std::vector<attach_target> mAttachTargets = {};
            core::json::document mAttachListing = {};
            u64 mScriptDocument = 0;
            u64 mScriptDocumentRevision = 0;
            u64 mAttachScene = 0;
            bool mAttachEditing = true;
            std::vector<std::string> mScriptClasses = {};   // Attach script's list, read from script.list as it opens
            std::string mDialogEntity = "";             // Attach script's and Create prefab's entity: its guid
            std::string mDialogEntityName = "";         // and its name as the dialog opened ("" for an unnamed one)
            std::string mLayoutFile = "";
            std::string mSavedLayout = "";              // the layout text last read from or written to the file
            std::unique_ptr<support::folder_picker> mLocation{};
            std::unique_ptr<support::folder_picker> mSaveLocation{};
            std::unique_ptr<support::prompt_tree> mLocateTree{};
            std::string mSaveName = "";
            std::string mSaveAsPath = "";
            std::string mSaveAsError = "";
            std::string mTrustPromptError = "";         // why the last "Trust and open" recorded no answer
            std::weak_ptr<const project_rename> mConfirmedRename = {};
            std::vector<std::string> mRecentPaths = {}; // the File menu resolves each folder once per opening
            std::vector<std::unique_ptr<prompt>> mPrompts = {}; // what show() was given, the one on screen first
            bool mPromptShown = false;
            bool mSwitching = true;                     // a project was to open at the end of the last frame
            std::unique_ptr<prompts::recovery> mRecovery{}; // the recovered scene the prompt tells about
            u64 mRecoveryScene = 0;                     // the scene generation it was opened as
            std::string mRecoveryError = "";
            bool mRecoverySaving = false;               // Save Scene As is up for the scene the prompt tells about
            std::string mDialogField = "";
            std::string mDialogSecondField = "";
            bool mShowUiOnStart = false;
            std::string mPreviousStartScreen = {};
            std::string mUiRegistryRevision = {};
            std::unique_ptr<new_project_form> mNewProject{};    // File > New project's fields
            std::string mDialogProblem = "";
            struct import_replacement;
            std::shared_ptr<import_replacement> mReplaceImport = {};
            std::shared_ptr<const import_replacement> mUnrecordedImport = {};
            std::string mMessage = "";
            std::filesystem::path mMissingRecent = {};
            std::string mPanelToShow = "";              // show_panel(): focused when it next draws
            std::string mPanelToFront = "";             // bring_forward(): its tab selected, the focus left alone
            std::string mTabMenuPanel = "";             // the panel whose tab's context menu is open or opening
            kit::rect mTabMenuAnchor = {};              // where that menu opens: the pointer at the right click
            void *mSettingsContext = nullptr;           // the ImGui context (opaque here) the open-panel settings
                                                        // handler is registered on
            const editor_module_consumer *mModuleConsumer = nullptr;   // the consumer mModulePanelsSubscription is on
            u32 mSettingsHook = 0;                    // the shutdown hook that tells us that context is gone
            u32 mFramesDrawn = 0;
            u32 mDefaultLayoutsBuilt = 0;
            u32 mDefaultTabsFrames = 0;                 // frames left to bring the default layout's front tabs forward
            u32 mFrontFrames = 0;                       // frames left to bring mPanelToFront forward
            u32 mFrontFocus = 0;                        // the ImGui id of the window focused when bring_forward()
                                                        // opened a closed panel: it gets the focus back
            u64 mPinsSeen = 0;                          // play_controller::pins_added() at the last draw
            usize mSceneChoice = 0;
            usize mScriptTemplate = 0;                  // New script's template: 0 Behaviour, 1 Empty
            usize mScriptChoice = 0;                    // the class chosen in Attach script's list
            dialog_kind mDialog = dialog_kind::NONE;    // the dialog that is up or asked for
            dialog_kind mShownDialog = dialog_kind::NONE;   // the dialog whose popup was drawn last
            bool mDialogOpenRequested = false;          // open mDialog's popup on the next draw
            bool mLayoutLoaded = false;
            std::optional<scene_moment> mValueMoment = std::nullopt;
            std::optional<u64> mTextScene = {};
            u64 mTextSession = 0;
            bool mGameOwnsF5 = false;                   // decided on key down, before scripts can switch mode
            bool mInPlay = false;                       // pausing and resuming do not start another game
            bool mRevealGame = false;                   // opening a new window can interrupt a text edit or dialog
            bool mPinsAdopted = false;                  // mPinsSeen holds a value read by a draw
            bool mDefaultLayoutPending = false;         // build the default layout at the next draw that can
            bool mLayoutResetRequested = false;         // Reset layout / editor.layout.reset, consumed by draw()
            bool mLayoutSaveFailed = false;             // one WARN per run of failed saves
            bool mModulePanelsChanged = false;          // a module came, went or was reloaded since the last sync
            bool mSaveAsPending = false;                // the Save scene as dialog is requested or open
            bool mSaveAsOpenRequested = false;          // open the dialog's popup on the next draw
            bool mScriptErrorsWaiting = false;          // Script errors is due once no other dialog is up
            bool mUnrecordedUnasked = false;            // Don't show this again, ticked in the question that is up
            std::vector<std::string> mScriptMovePair = {};
            std::string mScriptMoveProblem = "";        // why the move in the question that is up was refused
            std::vector<std::string> mScriptMoveNames = {};     // what mScriptMoveList holds
            std::shared_ptr<prompt> mScriptMoveList = {};       // the question's list, kept while its names stay

            friend struct workspace_settings_bridge;

        public:
            editor_workspace();
            ~editor_workspace();

            editor_workspace(const editor_workspace &) = delete;
            editor_workspace &operator=(const editor_workspace &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // Panels

            /// <summary>
            /// Registers the built-in panels and instantiates the ones open by default.
            /// </summary>
            void create_default_panels(editor_context &context);

            /// <summary>
            /// Shows a registered panel, instantiating it the first time (its window's identity is "###<name>").
            /// False when unknown. Safe while the panels are being drawn: the new panel draws in the same frame.
            /// </summary>
            bool open_panel(std::string_view name);

            /// <summary>
            /// Brings a registered panel to the front: opens it as open_panel() does and, when it next draws, gives its
            /// window the focus, which shows its tab in its dock node (from the frame after). What a Persist panel
            /// row's go-to does with the Inspector. False when unknown. A later request replaces one not carried out
            /// yet.
            /// </summary>
            bool show_panel(std::string_view name);

            /// <summary>
            /// Asks or tells something once. Prompts come one after another, and each waits until no other popup is
            /// open. What a button does is up to its action.
            /// </summary>
            void show(prompt question);

            /// <summary>
            /// Brings a registered panel forward without taking the focus: opens it as open_panel() does, then over
            /// the next few frames, once its window is in its dock node's tab bar, selects its tab there. The focus
            /// moves with the tab only when the focused window is in that node (as a click on the tab would move it);
            /// a floating window is put in front of the others. What a new pin does with the Persist panel while
            /// playing or paused. False when unknown. A later request replaces one not
            /// carried out yet.
            /// </summary>
            bool bring_forward(std::string_view name);

            /// <summary>
            /// The panel bring_forward() is bringing forward; "" when none.
            /// </summary>
            [[nodiscard]] std::string_view panel_to_front() const noexcept {
                return mFrontFrames > 0 ? std::string_view(mPanelToFront) : std::string_view();
            }

            /// <summary>
            /// The panel show_panel() will bring to the front at its next draw; "" when none.
            /// </summary>
            [[nodiscard]] std::string_view panel_to_show() const noexcept {
                return mPanelToShow;
            }

            /// <summary>
            /// Destroys a panel instance (the Window menu and the tab's context menu only hide one). False when there
            /// is none.
            /// </summary>
            bool close_panel(std::string_view name);

            [[nodiscard]] editor_panel *find_panel(std::string_view name) noexcept;

            /// <summary>
            /// Files dropped on the editor window (platform::drop_files_event; UTF-8 paths, copied). The next draw
            /// with a project offers them to the Assets panel (asset_browser_panel::offer_drop), which imports them
            /// when they were dropped on it, and withdraws them once the panels drew: a drop anywhere else, with the
            /// panel closed or behind another tab, or with a menu or dialog open is not imported, and logs
            /// DROP_NOT_TAKEN_LINE once. While the pointer's position is unknown (kit::mouse_position, as on Wayland
            /// until the next motion) the drop waits up to DROP_POSITION_WAIT_FRAMES draws and is then let go with the
            /// same line. Without a project nothing is kept, and nothing is logged.
            /// </summary>
            void drop_files(std::span<const std::string> paths);

            /// <summary>
            /// Makes the module panels of the registry those of the loaded modules. On the first call, and after the
            /// context's module consumer reported a module that came, went or was reloaded (on_records_changed), every
            /// module panel's descriptor and instance is removed and made again from the consumer's entries, so no
            /// panel keeps the draw function of an unloaded binary (a FULL reload detaches and attaches again in one
            /// call); otherwise it does nothing. A module panel's open state comes from the layout file when it names
            /// the panel, otherwise from its openByDefault; a panel whose module leaves or reloads keeps the state it
            /// had, for the module's next load and for the layout file. Every call also points the property drawers
            /// (drawers()) at the consumer, whose modules' drawers draw their types' values.
            /// </summary>
            void sync_module_panels(editor_context &context);

            /// <summary>
            /// sync_module_panels, then the per-frame updates of every panel instance (open or closed).
            /// </summary>
            void update(editor_context &context);

            /// <summary>
            /// Draws the workspace: with a project the dockspace, the menu bar, the toolbar, the status bar, every open
            /// panel, the tab's context menu and the dialogs; without one the menu bar, the start screen and, when they
            /// are open, the Themes panel, with its tab's context menu, and the Preferences window. Either way the
            /// project trust question while the context's trust_prompt() asks it. A module that came, went or was
            /// reloaded since update() has its panels made again before any panel draws. Call inside an ImGui frame
            /// (nothing happens outside one).
            /// </summary>
            void draw(editor_context &context);

            [[nodiscard]] panel_registry &panels() noexcept {
                return mPanels;
            }

            [[nodiscard]] property_drawer_registry &drawers() noexcept {
                return mDrawers;
            }

            /// <summary>
            /// The panels that are instantiated and open (hidden instances are not counted).
            /// </summary>
            [[nodiscard]] usize open_panel_count() const noexcept;

            /// <summary>
            /// The panels instantiated so far, open or hidden.
            /// </summary>
            [[nodiscard]] usize instance_count() const noexcept {
                return mInstances.size();
            }

            [[nodiscard]] u32 frames_drawn() const noexcept {
                return mFramesDrawn;
            }

            [[nodiscard]] toolbar_panel &toolbar() noexcept {
                return mToolbar;
            }

            [[nodiscard]] status_bar &status() noexcept {
                return mStatusBar;
            }

            [[nodiscard]] start_screen &start() noexcept {
                return mStartScreen;
            }

            /*---------------------------------------------------------------*/
            // Layout (3.14, D17)

            /// <summary>
            /// The layout file as a virtual path (LAYOUT_FILE for a project); "" keeps the layout in memory only.
            /// Setting it makes the next draw load it again.
            /// </summary>
            void set_layout_file(std::string path);

            [[nodiscard]] const std::string &layout_file() const noexcept {
                return mLayoutFile;
            }

            /// <summary>
            /// Loads the layout file into the current ImGui context (ImGui's ini text plus the open panels) and decides
            /// whether the default layout is due: when there is no file, or it holds no dock state for the dockspace.
            /// A file that cannot be read is one WARN and the default layout. Without a project or a layout file only
            /// that decision is taken. INVALID_STATE without an ImGui context.
            /// </summary>
            [[nodiscard]] core::result<void> load_layout(editor_context &context);

            /// <summary>
            /// Writes the current layout to the layout file atomically through the context's file system, unless the
            /// file already holds exactly that text. Nothing is written while the default layout is due and not built
            /// yet (default_layout_pending(), a degenerate display): that file would hold the dockspace without the
            /// default's regions, and the next session would not build them. Success without a project or a layout
            /// file and while the default is due; INVALID_STATE without an ImGui context; the file system's error when
            /// the file cannot be written.
            /// </summary>
            [[nodiscard]] core::result<void> save_layout(editor_context &context);

            /// <summary>
            /// Asks for the default layout: at the start of the next draw, before the dockspace is submitted, the dock
            /// state is rebuilt as 3.14 draws it, the default panels are opened and the others hidden, and the result
            /// is saved. What Window > Reset layout and editor.layout.reset do.
            /// </summary>
            void request_layout_reset() noexcept {
                mLayoutResetRequested = true;
            }

            [[nodiscard]] bool layout_reset_pending() const noexcept {
                return mLayoutResetRequested;
            }

            /// <summary>
            /// True while the default layout is due but not built yet (no layout, or the display was degenerate).
            /// </summary>
            [[nodiscard]] bool default_layout_pending() const noexcept {
                return mDefaultLayoutPending;
            }

            /// <summary>
            /// How many times this workspace built the default layout.
            /// </summary>
            [[nodiscard]] u32 default_layouts_built() const noexcept {
                return mDefaultLayoutsBuilt;
            }

            /// <summary>
            /// The ImGui id (ImGuiID) of the workspace's dockspace node.
            /// </summary>
            [[nodiscard]] static u32 dockspace_id() noexcept;

            /*---------------------------------------------------------------*/
            // Menus, scene saving

            /// <summary>
            /// Every request the menus fire with fixed arguments, as the menus send them (the items that build their
            /// arguments at click time, such as Delete, Open scene, Attach script or Create prefab, are not listed, nor
            /// is Compile scripts, whose script.compile goes through a tracked request and is followed by script.reload
            /// once the build succeeded).
            /// Tests validate them against the command registry's schemas.
            /// </summary>
            [[nodiscard]] static std::vector<menu_request> menu_requests();

            /// <summary>
            /// What File > Save scene and Ctrl+S do: scene.save when the scene has a path, otherwise the Save
            /// scene as dialog (a scene made with New scene has no path yet). No-op without a scene and while
            /// playing or paused: saving is an editing-state command, the playing scene is not the one to keep.
            /// </summary>
            void request_save_scene(editor_context &context);

            /// <summary>
            /// Opens Save Scene As with the scene's name and folder on the next draw. A new scene starts in scenes.
            /// No-op without a scene, while playing or paused, or while the dialog is already pending.
            /// </summary>
            void request_save_scene_as(editor_context &context);

            /// <summary>
            /// Saves the scene through scene.save_as (the path is relative to assets:// unless it names a
            /// scheme; .scene.json is added). True on success, which also closes the dialog and carries out an action
            /// the unsaved-changes prompt held for this save; on failure the error text is kept for the dialog
            /// (save_as_error()) and false is returned.
            /// </summary>
            bool save_scene_as(editor_context &context, std::string_view path);

            /// <summary>
            /// True from request_save_scene_as() until the dialog saves, is cancelled or loses its scene.
            /// </summary>
            [[nodiscard]] bool save_as_pending() const noexcept {
                return mSaveAsPending;
            }

            /// <summary>
            /// The path suggested for Save Scene As, then the path from Name and Location as they change.
            /// </summary>
            [[nodiscard]] const std::string &save_as_path() const noexcept {
                return mSaveAsPath;
            }

            /// <summary>
            /// The error of the last failed save_scene_as() ("" after a success or a new request).
            /// </summary>
            [[nodiscard]] const std::string &save_as_error() const noexcept {
                return mSaveAsError;
            }

            /*---------------------------------------------------------------*/
            // Switching projects and scenes (F105)

            /// <summary>
            /// File > Open project and Recent projects: checks the folder (project_flow: a project's folder or its
            /// project.json). After any trust question it asks about a running export, unapplied import settings and
            /// unsaved scene changes before sending project.open. The check's error (INVALID_ARGUMENT, NOT_FOUND,
            /// with a sentence for the user), INVALID_STATE while playing or paused, or the command's error.
            /// </summary>
            [[nodiscard]] core::result<void> request_open_project(editor_context &context, std::string_view folder);

            /// <summary>
            /// File > New project: checks the name and the folder to create the project in, then sends project.create
            /// for <parentFolder>/<name> and project.open after the same questions as request_open_project. The project
            /// starts from the template chosen in the dialog (Simple until one was). Fails like request_open_project
            /// (ALREADY_EXISTS for a folder in the way).
            /// </summary>
            [[nodiscard]] core::result<void> request_create_project(
              editor_context &context,
              std::string_view parentFolder,
              std::string_view name
            );

            /// <summary>
            /// File > Open scene: sends scene.open, or first asks while the scene has unsaved changes. INVALID_ARGUMENT
            /// for an empty path, INVALID_STATE while playing or paused, or the command's error.
            /// </summary>
            [[nodiscard]] core::result<void> request_open_scene(editor_context &context, std::string_view path);

            /// <summary>
            /// File > New scene: scene.new, or first the unsaved-changes prompt. Nothing while playing or paused.
            /// </summary>
            void request_new_scene(editor_context &context);

            /// <summary>
            /// Opens the scene the Assets panel asked for (asset_browser_panel::take_open_scene_request) as File > Open
            /// scene does, through request_open_scene: at once while the scene has no unsaved changes, else after the
            /// unsaved-changes prompt; a refusal (playing) is shown as a message. The workspace calls it after its
            /// panels draw; nothing when no request waits or the panel is not there.
            /// </summary>
            void take_asset_scene_request(editor_context &context);

            /// <summary>
            /// Follows the Assets selection or opens the requested file after shortcuts have acted on the
            /// file displayed in Properties this frame.
            /// </summary>
            void take_asset_properties_request();

            /// <summary>
            /// Offers the paths to the Assets panel (asset_browser_panel::offer_drop): draw() offers the files dropped
            /// since the last draw before the panels draw (once the pointer's position is known or the wait is over),
            /// then withdraws them (withdraw_dropped_files). False when there is no Assets panel to offer them to.
            /// </summary>
            bool offer_dropped_files(std::span<const std::string> paths);

            /// <summary>
            /// Withdraws the offer from the Assets panel once the panels drew: true when the panel took it.
            /// </summary>
            [[nodiscard]] bool withdraw_dropped_files();

            /// <summary>
            /// The drop step of draw(), before the panels draw: offers the dropped files, holds them while the
            /// pointer's position is unknown, or lets them go once the hold ran out. True when they were offered.
            /// </summary>
            [[nodiscard]] bool offer_drop_if_placed();

            /// <summary>
            /// True while the Assets panel imports a drop (its progress dialog is up): the global shortcuts wait.
            /// </summary>
            [[nodiscard]] bool assets_importing() noexcept;

            /// <summary>
            /// The Assets panel's open folder, where Import... and Create's items put what they make
            /// (asset_browser_panel::import_folder); "" for the top of assets://, or without the panel.
            /// </summary>
            [[nodiscard]] std::string open_assets_folder(editor_context &context);

            /// <summary>
            /// File > Show Start Screen: project.close, asking first about a running export, unapplied import settings
            /// and unsaved scene changes. Does nothing without a project or while playing.
            /// </summary>
            void request_start_screen(editor_context &context);

            /// <summary>
            /// File > Quit: editor.quit, asking first about a running export, unapplied import settings and unsaved
            /// scene changes (also while playing or paused).
            /// </summary>
            void request_quit(editor_context &context);

            /// <summary>
            /// The window was asked to close (its close button, Alt+F4; the UI layer's layer::on_close_request).
            /// True when a question about an export, import settings or scene changes holds a quit, or a question or
            /// Save scene as is up already. False when nothing needs asking and the caller can quit as it would.
            /// </summary>
            [[nodiscard]] bool request_close(editor_context &context);

            /// <summary>
            /// True while the unsaved-changes prompt holds an action.
            /// </summary>
            [[nodiscard]] bool unsaved_prompt_pending() const noexcept {
                return mPending.has_value() && !export_question_pending() && !import_question_pending();
            }

            /// <summary>
            /// True while a quit or project switch waits for Apply, Discard or Cancel on unapplied import settings.
            /// </summary>
            [[nodiscard]] bool import_question_pending() const noexcept {
                return mPending.has_value() && mDialog == dialog_kind::IMPORT_SETTINGS;
            }

            /// <summary>
            /// True while the question "An export is running. Stop it?" holds an action.
            /// </summary>
            [[nodiscard]] bool export_question_pending() const noexcept {
                return mPending.has_value() && mDialog == dialog_kind::STOP_EXPORT;
            }

            /// <summary>
            /// Answers the question about the running export. True goes on to the import and scene questions if needed.
            /// The export ends only when the quit or the project switch happens, so Cancel in either question leaves
            /// it alone. False drops the action. INVALID_STATE without the question, else the action's error.
            /// </summary>
            [[nodiscard]] core::result<void> resolve_export_question(editor_context &context, bool stop);

            /// <summary>
            /// Answers the unsaved-changes prompt. SAVE saves the scene and carries out the held action; while playing
            /// or paused it first stops play through play.stop, which keeps the values pinned during play (D16). A
            /// scene without a file goes through Save scene as first, and the action follows that save (it is dropped
            /// when the dialog is cancelled or loses its scene); a failed stop or save keeps the prompt up with the
            /// error in dialog_problem(). DISCARD carries the action out at once; CANCEL drops it. INVALID_STATE
            /// without a prompt; otherwise the stop's, the save's or the action's error.
            /// </summary>
            [[nodiscard]] core::result<void> resolve_unsaved_prompt(editor_context &context, unsaved_choice choice);

            /// <summary>
            /// The sentence a dialog shows under its fields after a failure ("" when none).
            /// </summary>
            [[nodiscard]] const std::string &dialog_problem() const noexcept {
                return mDialogProblem;
            }

            /*---------------------------------------------------------------*/
            // Scripts (code sweep W5-EDITOR-MENUS-B)

            /// <summary>
            /// The errors of the last Compile scripts whose build failed with an error among its diagnostics, the ones
            /// the Script errors dialog lists beside its warnings: 0 before any such build, and again from the next
            /// Compile scripts on (a build that fails without a diagnostic, or with warnings alone, is a message
            /// instead).
            /// </summary>
            [[nodiscard]] usize script_error_count() const noexcept;

            /*---------------------------------------------------------------*/
            // Project trust (D27)

            /// <summary>
            /// Answers the question the context's trust_prompt() asks; false, and nothing happens, when it asks
            /// none. With 'trust' (the "Trust and open" button) the project is trusted through project.trust
            /// and then opened through project.open, the same two requests a protocol client sends: true when
            /// both were accepted. A project.trust that fails leaves the question open and its error in
            /// trust_prompt_error(); a project.open that fails afterwards (playing, say) is logged like any
            /// menu command, and the project stays trusted. While editing, the open goes through the same questions
            /// as File > Open project (code sweep F103). With 'trust' while another question or Save scene as holds
            /// an action (a Quit, say), nothing is recorded, the question stays up and trust_prompt_error() asks for
            /// that answer first: false. Without 'trust'
            /// ("Cancel") the question is closed, nothing is recorded and the editor stays as it is: true.
            /// </summary>
            bool answer_trust_prompt(editor_context &context, bool trust);

            /// <summary>
            /// Answers the same question with "Open in Safe Mode": the project opens without running its scripts or
            /// loading its modules (editor_context::safe_mode), and no trust is recorded. The open goes through the
            /// same questions as File > Open project, and waits for a held action as Trust and Open does: false, with
            /// trust_prompt_error() saying what to answer first. False too when nothing is asked, or when the open is
            /// refused, which a message shows.
            /// </summary>
            bool answer_trust_prompt_in_safe_mode(editor_context &context);

            /// <summary>
            /// The Safe Mode bar's "Trust and Reload": trusts the open project and opens it again with its scripts
            /// and modules, after the same questions as File > Open project. Cancelling one of them leaves the
            /// project untrusted and in Safe Mode. Nothing outside Safe Mode, or while another question is up.
            /// </summary>
            void trust_and_reload(editor_context &context);

            /// <summary>
            /// The error of the last "Trust and open" whose project.trust failed, or that was refused while the
            /// workspace held an action for a question or Save scene as ("" otherwise).
            /// </summary>
            [[nodiscard]] const std::string &trust_prompt_error() const noexcept {
                return mTrustPromptError;
            }

        private:
            // editor_workspace.cpp
            void paint_dock_chrome();
            void draw_panel(editor_context &context, panel_instance &entry);
            void draw_tab_menu(editor_context &context);
            void draw_trust_prompt(editor_context &context);

            /// <summary>
            /// True, with trust_prompt_error() saying what to answer first, while a question or Save scene as holds an
            /// action that opening a project would drop.
            /// </summary>
            [[nodiscard]] bool trust_answer_waits();
            void draw_recovery(editor_context &context);
            void draw_prompts();

            /// <summary>
            /// Says why the project that was asked for is not open, when this frame is the first one after the attempt.
            /// </summary>
            void report_failed_open(editor_context &context);

            /// <summary>
            /// The question about a change too large to undo ("Continue without undo?").
            /// </summary>
            void draw_unrecorded_prompt(editor_context &context);
            [[nodiscard]] bool recheck_import(editor_context &context, const protocol_request &request);

            /// <summary>
            /// "Move the scripts into assets?" while the context's script_move_prompt() has something to move: the
            /// files, the move itself (project.move_scripts, whose refusal the question shows) and "Not now". The
            /// scripts are compiled once they were moved, as Assets > Compile scripts does.
            /// </summary>
            void draw_script_move_prompt(editor_context &context);

            /// <summary>
            /// True while the context holds a question for the person: whether to trust a project, or to go on
            /// without undo.
            /// </summary>
            [[nodiscard]] static bool asks_person(const editor_context &context) noexcept;

            /// <summary>
            /// The dialog of an action that waits for the imports the start put off, with its Cancel.
            /// </summary>
            void draw_import_wait(editor_context &context);

            /// <summary>
            /// The dialog of a Play that waits for the scripts to be compiled (script_build): its Cancel drops Play and
            /// lets the build finish. It opens after half a second.
            /// </summary>
            void draw_script_wait(editor_context &context);
            void close_others(const editor_panel &panel);
            void hide_requested_panels();
            void retire_closed_tabs();
            [[nodiscard]] usize others_in_node(const editor_panel &panel) const noexcept;
            void track_open_states();
            void remove_module_panels();
            void remember_open_state(std::string_view name, bool open);
            [[nodiscard]] gizmo_controller *scene_gizmo() noexcept;
            void take_persist_go_to();
            void front_persist_on_pin(editor_context &context);
            [[nodiscard]] bool saved_open_state(std::string_view name, bool &outOpen) const noexcept;

            // editor_workspace_layout.cpp
            [[nodiscard]] bool build_default_layout();
            void settle_default_tabs();
            void settle_front_panel();
            [[nodiscard]] bool can_reveal_game();
            void update_play_tabs(bool playing, bool showOnPlay, bool layoutChanged);
            void remember_game_tab();
            [[nodiscard]] bool check_play_tabs(bool stopping);
            void reset_open_states();
            [[nodiscard]] layout_snapshot capture_layout();
            [[nodiscard]] bool use_layout();
            void draw_layout_dialog();
            void apply_saved_open_states();
            void ensure_settings_handler();
            void release_settings_handler() noexcept;
            void save_layout_now(editor_context &context);
            // The workspace's calls into ImGui's docking and settings, beside the layout code (the one file of the
            // workspace the kit-only rule lets reach ImGui), so the rest of it draws with the kit alone.
            void submit_dockspace(bool keepAlive = false) const;
            [[nodiscard]] static bool layout_save_due() noexcept;
            static void focus_next_window() noexcept;
            [[nodiscard]] static u64 imgui_frame() noexcept;
            static void mark_layout_changed() noexcept;

            // editor_workspace_menus.cpp
            [[nodiscard]] bool game_takes_keys() noexcept;
            void handle_global_shortcuts(editor_context &context, bool modalAtStart);
            void draw_save_as_modal(editor_context &context);

            /// <summary>
            /// Opens Save Scene As with this path filled in. 'allowMissing': its folder is made by the save.
            /// </summary>
            void open_save_as(editor_context &context, std::string path, bool allowMissing);

            /// <summary>
            /// Save Scene As for the scene the recovery prompt tells about: the open one, or the copy that waits.
            /// </summary>
            [[nodiscard]] bool save_recovered_as(editor_context &context);
            void draw_menu_bar(editor_context &context);
            void draw_file_menu(editor_context &context);
            void ask_for_project(editor_context &context);
            void undo_from_workspace(editor_context &context);
            void draw_edit_menu(editor_context &context);
            void draw_assets_menu(editor_context &context);
            void draw_entity_menu(editor_context &context);
            void reveal_created(editor_context &context);
            void draw_play_menu(editor_context &context);
            void draw_window_menu(editor_context &context);
            void draw_help_menu(editor_context &context);
            void open_dialog(editor_context &context, dialog_kind kind);
            void show_message(std::string message);
            void draw_dialogs(editor_context &context);
            [[nodiscard]] bool draw_dialog_body(editor_context &context, dialog_kind kind);
            void draw_import_question(editor_context &context, kit::modal_dialog &dialog);
            [[nodiscard]] core::result<void> guard_action(editor_context &context, pending_action action);
            [[nodiscard]] static bool ends_engine(pending_kind trigger) noexcept;
            [[nodiscard]] core::result<void> perform(editor_context &context, const pending_action &action);

            // editor_workspace_script_menus.cpp
            void draw_script_items(editor_context &context);
            void draw_entity_script_items(editor_context &context);
            void prepare_entity_dialog(editor_context &context, dialog_kind kind);
            void start_locate(editor_context &context, u64 hash);
            void finish_locate(editor_context &context, bool confirmed);
            [[nodiscard]] bool draw_locate_dialog(editor_context &context, kit::modal_dialog &dialog);
            void start_script_compile(editor_context &context);
            void poll_script_requests(editor_context &context);

            /// <summary>
            /// Loads the build Compile scripts made. ": 3 classes loaded" for the line in the Console, or nothing when
            /// it was not loaded; the message box says why where the editor doesn't compile again by itself.
            /// </summary>
            [[nodiscard]] std::string load_compiled_scripts(editor_context &context);
            void take_compile_answer(editor_context &context, const protocol_response &answer);
            void take_prefab_answer(const protocol_response &answer);
            [[nodiscard]] bool draw_new_script_dialog(editor_context &context, kit::modal_dialog &dialog);
            [[nodiscard]] bool draw_script_errors_dialog(editor_context &context, kit::modal_dialog &dialog);
            [[nodiscard]] bool draw_attach_script_dialog(editor_context &context, kit::modal_dialog &dialog);
            [[nodiscard]] bool draw_create_prefab_dialog(editor_context &context, kit::modal_dialog &dialog);
    };
}
