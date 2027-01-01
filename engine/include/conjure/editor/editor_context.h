#pragma once

#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/example_packs.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/core/api.h"
#include "conjure/core/clock.h"
#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/platform/input.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The editor's service table (docs/design/04_editor.md 5, R22): owns the command registry, dispatcher, undo
// stack, selection, play controller, events, camera, console and screenshot service, and holds non-owning
// references into the running engine::application (taken from engine_context, rebound when the editor opens
// another project). Handlers reach everything through it. Main thread only.

namespace conjure::editor {
    struct project_rename;
    struct held_objects;
    namespace ui {
        struct script_attachment;
    }
    /// <summary>
    /// The files undo keeps on disk (editor/core/undo_payload_store.h).
    /// </summary>
    class undo_payload_store;
    /// <summary>
    /// What lets the open scene's copies follow their prefabs (editor/core/prefab_follow.h).
    /// </summary>
    class prefab_follow;
    struct prefab_view;
    class scene_autosave;
    class script_build;

    /// <summary>
    /// The scripts an old project has outside its assets folder (editor/core/script_move.h).
    /// </summary>
    struct script_move_offer;

    /// <summary>
    /// A request of the editor's own UI that was refused because its change is too large to undo
    /// (editor_context::raise_unrecorded_prompt).
    /// </summary>
    struct unrecorded_request {
        protocol_request request = {};      // whole, so that Continue sends what was asked for
        std::string label = "";             // the change: "Delete 'assets://video/intro.mov'"
        std::string reason = "";            // one sentence: which limit it passes, and by how much
        u64 sceneEdits = 0;                 // scene_edits() of when the question was raised
        u64 neededBytes = 0;
        u64 limitBytes = 0;
        u64 neededSizeMib = 0;              // the least size limit that would fit it; 0 when none in the range does
        bool deletes = false;               // it takes a file or an entity away, so the question always comes
    };
}

namespace conjure::core::reflect {
    class type_registry;
}

namespace conjure::renderer {
    class renderer;
}

namespace conjure::engine {
    struct export_review;
}

namespace conjure::physics {
    class physics_world;
}

namespace conjure::scripting {
    class script_runtime;
}

namespace conjure::modules {
    class module_manager;
}

namespace conjure::editor {

    /// <summary>
    /// What the owning executable does for the context: operations that outlive one engine::application.
    /// </summary>
    class CONJURE_API editor_host {
        public:
            editor_host();
            virtual ~editor_host();

            editor_host(const editor_host &) = delete;
            editor_host &operator=(const editor_host &) = delete;

        public:
            /// <summary>
            /// Asks the process to stop after the current frame with an exit code.
            /// </summary>
            virtual void request_quit(int exitCode) = 0;

            /// <summary>
            /// Validates the project directory now and schedules the engine restart over it for the next
            /// frame boundary (the current frame finishes on the old project). SAFE_MODE opens it without running
            /// anything of it, which needs no trust.
            /// </summary>
            [[nodiscard]] virtual core::result<void> request_open_project(
              const std::filesystem::path &directory,
              project_open_mode mode = project_open_mode::TRUSTED
            ) = 0;

            /// <summary>
            /// Queue one confirmed project-file rename for the next frame boundary, and open the project in that mode.
            /// A project that this mode refuses keeps its file's old name.
            /// </summary>
            [[nodiscard]] virtual core::result<void> request_project_rename(
              std::shared_ptr<const project_rename> request,
              project_open_mode mode = project_open_mode::TRUSTED
            ) = 0;

            /// <summary>
            /// Schedules an engine restart without a project for the next frame boundary, which brings the start screen
            /// back. The current frame finishes on the open project.
            /// </summary>
            [[nodiscard]] virtual core::result<void> request_close_project() = 0;

            /// <summary>
            /// True after request_open_project or request_close_project until the restart happened.
            /// </summary>
            [[nodiscard]] virtual bool has_pending_project_open() const noexcept = 0;

            /// <summary>
            /// Why the last project somebody asked for is not open: the one the editor was started with, when it
            /// started without one instead, or a later one that was dropped, could not be renamed, or did not start.
            /// The start screen shows it, or the workspace of the project that is open. Empty once another one opened.
            /// </summary>
            [[nodiscard]] virtual const std::string &startup_problem() const noexcept = 0;
    };

    /// <summary>
    /// Work the editor advances once per frame (editor.wait_frames, editor.exec_file, the prefab commands that
    /// wait for their asset): tick() returns true when the task finished and may be destroyed. A task destroyed
    /// before it finished (engine restart, shutdown) releases what it registered on the context and fails its
    /// reply with CANCELLED when that is still pending. The engine a task works on is shut down before the task
    /// is destroyed, so a task that holds something of the engine (an asset handle) lets go of it in
    /// release_engine(), which the context calls while the engine's asset manager and database still exist.
    /// </summary>
    class CONJURE_API frame_task {
        public:
            frame_task();
            virtual ~frame_task();

            frame_task(const frame_task &) = delete;
            frame_task &operator=(const frame_task &) = delete;

        public:
            [[nodiscard]] virtual bool tick(editor_context &context) = 0;

            /// <summary>
            /// The engine is shutting down (editor shutdown, the restart of project.open): release every handle
            /// into it, undo what the task left half done, fail a pending reply with CANCELLED and report finished
            /// from the next tick(). The default holds nothing and does nothing. Called at most once per engine,
            /// possibly again for a later engine the task never saw: an implementation is idempotent.
            /// </summary>
            virtual void release_engine(editor_context &context);
    };

    /// <summary>
    /// The step a project.export tells of while it waits for the imports that the start of the editor put off: before
    /// the one of export_pipeline::STEP_NAMES that comes next, which is told when it begins. C++ add-ons are built
    /// meanwhile, as they take nothing from the assets.
    /// </summary>
    inline constexpr std::string_view IMPORT_EXPORT_STEP = "import";

    /// <summary>
    /// What a finished export says needs attention.
    /// </summary>
    struct export_warning {
        std::string step = "";              // empty: it is about the whole export
        std::string text = "";
        std::optional<engine::export_file_hint> files = {};
    };

    /// <summary>
    /// Main-thread allowance for one export tick. The input counter also sees text, repeats and
    /// movement that a panel has already consumed. Count completed records even on a coarse clock.
    /// </summary>
    class export_frame_budget final {
        public:
            /// <summary>
            /// Guard against a stopped clock. On a running clock the time allowance normally wins.
            /// </summary>
            static constexpr usize MAX_RECORDS = 4096;

        private:
            static constexpr f64 ACTIVE_SECONDS = 0.006;
            static constexpr f64 IDLE_SECONDS = 0.025;
            static constexpr f64 QUIET_SECONDS = 0.5;
            std::optional<f64> mLastInput = {};
            u64 mEvents = 0;
            usize mCompleted = 0;
            f64 mDeadline = 0.0;

        public:
            void begin(const core::clock &time, u64 events, bool dragging, bool inFront) {
                const f64 now = time.now_seconds();
                if (!mLastInput || events != mEvents || dragging) {
                    mLastInput = now;
                }
                mEvents = events;
                const bool active = inFront && now - *mLastInput < QUIET_SECONDS;
                mDeadline = now + (active ? ACTIVE_SECONDS : IDLE_SECONDS);
                mCompleted = 0;
            }

            [[nodiscard]] bool more(const core::clock &time) {
                ++mCompleted;
                return mCompleted < MAX_RECORDS && time.now_seconds() < mDeadline;
            }
    };

    /// <summary>
    /// How far a project.export is, as its last progress event said.
    /// </summary>
    struct export_status {
        std::string step = "";              // IMPORT_EXPORT_STEP or one of export_pipeline::STEP_NAMES, "done" after
                                            // the last; empty: none yet
        std::string waitingFor = "";        // what the person has to do before the export can go on; empty: nothing
        f32 fraction = 0.0f;
        bool buildsModule = false;          // C++ add-ons are built first
        bool checksStartup = false;         // the game is started once before its files go to their place
        engine::export_piece piece = {};    // window only, between progress events
        bool stopped = false;               // somebody stopped it; one that ended before "done" without this failed
        std::filesystem::path logFile = {};         // empty: there is none, as the export did not start
        std::string logProblem = "";                // why the log file could not be written; empty: it could
        std::vector<export_warning> warnings = {};  // known once the export has worked
        u64 number = 0;                             // the export's own: each one that starts gets the next
    };

    /// <summary>
    /// Gets a line that the export with this number says, but that the level of the log keeps out of the Console.
    /// </summary>
    using export_line_fn = std::function<void(u64 number, core::log_level level, std::string_view line)>;

    /// <summary>
    /// How the editor session presents itself, fixed for the context's lifetime (is_headless() and offscreen()
    /// read it back). One enum instead of two bools, so an off-screen session with a window cannot be expressed.
    /// </summary>
    enum class editor_display_mode : u8 {
        WINDOWED,                 // a window with its panels (no --headless)
        HEADLESS,                 // no window and no viewport (--headless)
        HEADLESS_OFFSCREEN        // no window; view commands render off-screen when a device exists (--offscreen)
    };

    /// <summary>
    /// The display mode of a session started with 'options': HEADLESS_OFFSCREEN for headless with offscreen,
    /// HEADLESS for headless alone, WINDOWED otherwise. Offscreen without headless is WINDOWED: parse_editor_options
    /// refuses --offscreen without --headless, and options built in code that carry it get a window, as
    /// editor_application::make_engine_desc and the editor's layer setup treat them. editor_application builds its
    /// context with this mode.
    /// </summary>
    [[nodiscard]] CONJURE_API editor_display_mode display_mode_for(const editor_options &options) noexcept;

    /// <summary>
    /// Opens a file of the project in the program the person's system uses for its kind, or shows it in the system's
    /// file manager. An error's message is a sentence for the person.
    /// </summary>
    using file_open_fn = std::function<core::result<void>(const std::filesystem::path &file, bool showInFolder)>;

    class CONJURE_API editor_context {
        public:
            /// <summary>
            /// The width / height a view command assumes until a viewport panel reports its own (headless
            /// sessions keep it).
            /// </summary>
            static constexpr f32 DEFAULT_VIEWPORT_ASPECT = 16.0f / 9.0f;

            /// <summary>
            /// How often tick() looks at the user themes folder (theme_library::rescan): every this many ticks, about
            /// twice a second at 60 frames per second, so a theme saved from an external text editor is applied.
            /// </summary>
            static constexpr u32 THEME_WATCH_INTERVAL_TICKS = 30;

            /// <summary>
            /// Receives the responses of one in-process client (the headless runner, tests).
            /// </summary>
            using response_sink = std::function<void(const protocol_response &response)>;

            /// <summary>
            /// The workspace's list of source files whose import settings would be lost on project departure.
            /// </summary>
            using pending_import_query = std::function<std::string(editor_context &)>;

            /// <summary>
            /// The old and new paths of moved folder roots, relative to assets://.
            /// </summary>
            using asset_folder_moves = std::map<std::string, std::string, std::less<>>;

            /// <summary>
            /// The workspace's question about unapplied project lists, separate from any pending asset paths.
            /// </summary>
            using pending_list_query = std::function<std::string(editor_context &)>;

            /// <summary>
            /// The viewport projection mode view.set_mode switches.
            /// </summary>
            enum class view_mode : u8 {
                THREE_D = 0,
                TWO_D
            };

            /// <summary>
            /// A shading mode, as view.set_debug_view and view.screenshot's debugView name it: the lit scene, or the
            /// ambient-occlusion term alone as grey (white = unoccluded), for tuning SSAO. The editor keeps one for
            /// the Scene panel (current_shading_mode): the panel draws its picture in it (viewport_panel::update,
            /// apply_debug_view), its options strip's Shaded menu shows and sets it, and view.debug_view reports it;
            /// a screenshot applies its own (debugView).
            /// </summary>
            enum class shading_mode : u8 {
                LIT = 0,
                AMBIENT_OCCLUSION
            };

            /// <summary>
            /// What the Scene view draws besides the scene (view.debug_draw, the options strip's icon toggles): the
            /// colliders' shapes, each entity's bounds, the grid (on by default), its gizmos (the transform gizmo and
            /// the game camera's frame; the selection outline shows either way), icons for lights, cameras and sound
            /// sources (on by default) and info readouts (off by default).
            /// The editor's own overlays: the Scene panel paints them, never the renderer's debug draw, so no game view
            /// shows them (04b 3.16.12). Kept in memory only, never on disk.
            /// </summary>
            struct debug_draw_flags {
                bool physics = false;
                bool bounds = false;
                bool icons = true;             // Scene-only light, camera and audio source marks
                bool grid = true;
                bool gizmos = true;
                bool info = false;              // the Scene view's info readouts: the stats card and the cursor chip
            };

        private:
            /// <summary>
            /// What a held request waits for.
            /// </summary>
            enum class hold_reason : u8 {
                EXPORT = 0,                     // a running project.export
                IMPORTS                         // the imports the start put off
            };

            /// <summary>
            /// A request that waits, and scene_edits() of when it began to (protocol_request::heldSince has the rest).
            /// </summary>
            struct held_request {
                protocol_request request = {};
                u64 sceneEdits = 0;
                bool changesScene = false;      // command_dispatcher::changes_scene_or_play()
                hold_reason reason = hold_reason::EXPORT;
            };

            struct sink_entry {
                response_sink sink = {};
                u32 clientId = 0;
                u32 issuer = 0;                 // see issuer_of()
            };

        private:
            engine::application *mEngine = nullptr;
            editor_host *mHost = nullptr;
            protocol_server *mServer = nullptr;
            project_trust *mTrust = nullptr;
            script_build *mScripts = nullptr;
            editor_ui_host *mUiHost = nullptr;                      // the attached UI layer's, cleared by rebind()
            std::weak_ptr<pending_import_query> mPendingImportQuery = {};
            std::weak_ptr<pending_list_query> mPendingListQuery = {};
            std::optional<engine::project> mProject = std::nullopt;
            core::json::document mOpenedRenderDefaults = {};        // see opened_render_defaults()
            std::optional<std::filesystem::path> mTrustPrompt = std::nullopt;   // the project the window asks about
            std::shared_ptr<const project_rename> mRenamePrompt = {};
            std::optional<unrecorded_request> mUnrecordedPrompt = std::nullopt; // the change the window asks about
            std::unique_ptr<script_move_offer> mScriptMovePrompt{};             // the scripts the window offers to move
            std::filesystem::path mUserConfigDirectory = {};        // empty when none could be resolved
            editor_user_settings mUserSettings = {};
            bool mKeepsColumnWidths = false;                        // see keeps_column_widths()
            theme_library mThemes = {};                             // survives rebind(), like the settings
            u64 mNotifiedThemeRevision = 0;                         // the library revision theme.changed last named
            u32 mTicksSinceThemeScan = 0;
            command_registry mRegistry = {};
            friend class play_controller;
            struct edit_queries;
            std::unique_ptr<edit_queries> mEditQueries{};
            void discard_edit_queries() noexcept;

            friend class scene_autosave;
            std::unique_ptr<scene_autosave> mAutosave{};
            std::unique_ptr<prefab_follow> mPrefabFollow{};         // see prefab_following()
            // The files undo keeps on disk, for the open project. Above the stack, whose steps hold them.
            std::unique_ptr<undo_payload_store> mUndoPayloads{};
            undo_stack mUndo = {};
            bool mValueDrag = false;
            event_broadcaster mEvents = {};
            console_buffer mConsole{};
            selection_set mSelection = {};
            core::event_subscription mSelectionSubscription = {};
            background_imports mImports;
            scene_assets mSceneAssets = {};
            core::event_subscription mSceneAssetsSubscription = {};     // to the scene's on_assets_bound()
            core::event_subscription mGravitySubscription = {};
            bool mKeepScriptGravity = false;
            u32 mEditingWork = 0;                           // see editing_work
            editor_camera mCamera = {};
            bool mSceneFlying = false;
            std::vector<std::shared_ptr<prefab_view>> mPrefabViews = {};
            u64 mNextPrefabView = 0;
            friend class prefab_target;
            prefab_view *mEditingPrefab = nullptr;
            void follow_drafts();
            [[nodiscard]] core::result<void> enter_prefab(std::shared_ptr<prefab_view> view);
            std::unique_ptr<command_dispatcher> mDispatcher = nullptr;
            std::unique_ptr<play_controller> mPlay = nullptr;
            std::unique_ptr<screenshot_service> mScreenshots = nullptr;
            mutable std::unique_ptr<example_packs> mExamples = nullptr;
            std::unique_ptr<editor_module_consumer> mModuleConsumer = nullptr;
            std::vector<protocol_request> mInbound = {};
            std::vector<u32> mLeftClients = {};         // closed, their held requests not all carried out
            // Requests polled behind a project.open, held for the next tick so they run on the new project; rebind()
            // keeps them (code sweep F091).
            std::vector<protocol_request> mDeferredInbound = {};
            // An editor.quit or project.open sent while an export runs, nearly everything sent while imports the start
            // put off are left, and what its client sent after it. All of one client's wait for the same thing.
            std::vector<held_request> mHeldRequests = {};
            std::vector<protocol_response> mResponses = {};
            std::vector<sink_entry> mResponseSinks = {};
            std::vector<std::unique_ptr<frame_task>> mFrameTasks = {};
            std::weak_ptr<void> mScriptCompileToken = {};   // held by the running script.compile task
            std::weak_ptr<bool> mExportCancel = {};         // held by the running project.export task
            u32 mExportReviewer = 0;
            std::weak_ptr<engine::export_review> mExportReview = {};
            export_status mExportStatus = {};
            std::shared_ptr<std::vector<std::filesystem::path>> mRestoredExports =
              std::make_shared<std::vector<std::filesystem::path>>();
            export_status mEarlierExportStatus = {};        // of the export before that one
            export_line_fn mExportLines = {};
            bool mReplacingExport = false;
            std::string mScenePath = "";
            std::shared_ptr<const scene::scene_text> mSceneText = nullptr;   // see write_scene()
            // Ends with the context or with its engine: the asset manager's release listener asks it whether the
            // kept text is still this context's to let go of (listen_for_released_values).
            std::shared_ptr<editor_context *> mReleaseTarget = nullptr;
            std::string mDotnetExecutable = "dotnet";
            // Where project.export finds the managed SDK it ships (owner decision OWN-INSTALL); set by the constructor.
            std::filesystem::path mBootstrapProject = {};
            std::filesystem::path mPrebuiltManagedDirectory = {};   // empty = engine().managed_directory()
            std::string mLastScriptConfiguration = "Debug"; // of the last script.compile that succeeded
            debug_draw_flags mDebugDraw = {};
            view_mode mViewMode = view_mode::THREE_D;
            shading_mode mShadingMode = shading_mode::LIT;
            f32 mViewportAspect = DEFAULT_VIEWPORT_ASPECT;
            u32 mViewportHeight = 720;
            f32 mViewportScale = 1.0f;
            u64 mRevision = 0;
            core::uuid mSceneToken = core::uuid::generate();
            std::shared_ptr<held_objects> mObjectTransfer = {};
            std::shared_ptr<ui::script_attachment> mScriptDrag = {};
            std::shared_ptr<ui::script_attachment> mScriptRequest = {};
            u64 mSceneGeneration = 0;                       // see scene_generation()
            u64 mSceneEdits = 0;                            // see scene_edits()
            u64 mAssetFolderRevision = 0;                   // see asset_folder_revision()
            core::event<const asset_folder_moves &> mAssetFoldersMoved = {};
            core::event<> mEndListening = {};
            core::uuid mDraggedAsset = {};
            std::string mDraggedPath = {};
            bool mMultipleDrag = false;
            u64 mLastLogSeq = 0;
            usize mRequestsPerFrame = protocol_server::DEFAULT_REQUESTS_PER_FRAME;
            bool mSceneOpen = false;
            bool mSceneDirty = false;
            // A prefab file a step wrote since the open scene was saved: see note_step_file(). Cleared wherever the
            // unsaved mark is cleared for a scene that was saved or opened.
            struct step_file {
                std::string path = "";
                u64 atSave = 0;             // its contents when the scene was saved last
                u64 now = 0;
                bool takenBack = false;     // an Undo wrote it last
                std::vector<std::pair<std::string, std::string>> handed = {};
            };
            std::vector<step_file> mStepFiles = {};
            // The open scene's file as the person's own Save wrote it last: see note_scene_saved().
            struct saved_scene_file {
                std::string path = "";
                u64 digest = 0;
                u64 bytes = 0;
            };
            std::optional<saved_scene_file> mSavedScene = std::nullopt;
            // The prefab and scene files that were read as files of today: see is_file_of_today(). Forgotten when
            // another project is opened.
            struct file_stamp {
                u64 size = 0;
                u64 writeTime = 0;
            };
            std::unordered_map<assets::asset_id, file_stamp> mFilesOfToday = {};
            editor_display_mode mDisplayMode = editor_display_mode::HEADLESS;
            bool mConsumerInstalled = false;
            bool mTrustPromptEnabled = false;           // a window is there to ask in (set by the application)
            bool mUnrecordedPromptEnabled = false;      // the same, for the question before a change without undo
            bool mScriptMovePromptEnabled = false;      // the same, for the question about scripts outside the assets
            bool mSystemDialogs = false;                // a person may be shown the system's file picker
            file_open_fn mFileOpener = {};              // empty unless a person's window is there
            bool mUnattended = false;                   // --exec or --export: nobody watches

        public:
            /// <summary>
            /// Binds to an initialised application. The built-in commands are registered, the console sink
            /// installed and the engine put into the EDITING mode (PAUSED). 'host' may be null in tests
            /// (editor.quit and project.open then answer NOT_AVAILABLE). 'displayMode' is kept for the
            /// context's lifetime, across rebind.
            /// </summary>
            editor_context(engine::application &engine, editor_host *host, editor_display_mode displayMode);
            ~editor_context();

            editor_context(const editor_context &) = delete;
            editor_context &operator=(const editor_context &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // Engine access

            [[nodiscard]] engine::application &engine() noexcept {
                return *mEngine;
            }

            [[nodiscard]] const engine::application &engine() const noexcept {
                return *mEngine;
            }

            [[nodiscard]] engine::engine_context &engine_context() noexcept {
                return mEngine->context();
            }

            [[nodiscard]] const engine::engine_context &engine_context() const noexcept {
                return mEngine->context();
            }

            /// <summary>
            /// Opens the source in its own world. Outside a local prefab target the accessors below still
            /// address the level, even when the visible prefab uses the same entity handles.
            /// </summary>
            [[nodiscard]] core::result<void> open_prefab(const assets::asset_id &id);

            /// <summary>The top prefab document, or null when looking at the level.</summary>
            [[nodiscard]] prefab_view *viewed_prefab() const noexcept {
                return mPrefabViews.empty() ? nullptr : mPrefabViews.back().get();
            }

            /// <summary>The prefab explicitly targeted by a local edit, null outside that scope.</summary>
            [[nodiscard]] prefab_view *editing_prefab() const noexcept {
                return mEditingPrefab;
            }

            /// <summary>Reflects moved sources and dirty marks in the path and foreground title.</summary>
            void refresh_prefab_titles();

            /// <summary>Number of prefab documents above the level, including the one on screen.</summary>
            [[nodiscard]] usize prefab_depth() const noexcept {
                return mPrefabViews.size();
            }

            /// <summary>Returns to the preceding document without reopening or saving either one.</summary>
            void leave_prefab();

            /// <summary>Shows the current prefab instead of the level in this frame's Scene picture.</summary>
            void submit_prefab_view();

            /// <summary>
            /// The one scene over the world (asserts that the scene manager exists).
            /// </summary>
            [[nodiscard]] scene::scene &scene() noexcept;
            [[nodiscard]] const scene::scene &scene() const noexcept;
            [[nodiscard]] scene::scene_manager &scene_manager() noexcept;
            [[nodiscard]] ecs::world &world() noexcept;
            [[nodiscard]] const ecs::component_registry &components() const noexcept;
            [[nodiscard]] core::vfs::file_system &filesystem() noexcept;
            [[nodiscard]] assets::asset_manager *assets() noexcept;
            [[nodiscard]] assets::asset_database *asset_database() noexcept;
            [[nodiscard]] platform::input *input() noexcept;
            [[nodiscard]] renderer::renderer *renderer() noexcept;
            [[nodiscard]] physics::physics_world *physics() noexcept;

            /// <summary>
            /// Current collider queries, built lazily in Edit. Play and Pause use the simulation. Null when
            /// physics is unavailable. Edit queries read the selected project's current collision layers and
            /// propagate read errors. Finish querying before the next request, edit, or frame.
            /// </summary>
            [[nodiscard]] core::result<const physics::physics_world *> query_physics();
            [[nodiscard]] scripting::script_runtime *scripting() noexcept;

            /// <summary>
            /// True while the project is open in Safe Mode (docs/design/04_editor.md D27): none of its scripts, native
            /// modules, and builds runs, and the commands flagged RUNS_PROJECT_CODE answer SAFE_MODE. Read from the
            /// running engine (engine_config::runsProjectCode), so it cannot differ from what the engine loaded.
            /// </summary>
            [[nodiscard]] bool safe_mode() const noexcept;

            /// <summary>
            /// True when scripting() can run the project's scripts. False without one, in Safe Mode, and in an editor
            /// whose .NET is missing or did not start: its runtime only keeps the script components of the scenes it
            /// opens.
            /// </summary>
            [[nodiscard]] bool can_run_scripts() noexcept;

            [[nodiscard]] modules::module_manager *modules() noexcept;
            [[nodiscard]] u64 frame_index() const noexcept;

            /// <summary>
            /// Points the context at another initialised application (after project.open restarted the
            /// engine): scene state, undo stack and selection are cleared, every pending asynchronous request
            /// answers CANCELLED, the frame tasks are dropped, the UI host is forgotten (its layer belonged to the
            /// old engine) and the module consumer re-installed. The user configuration folder and the user
            /// settings are kept: they belong to the user, not to the engine, and so are the requests that tick()
            /// held back behind the project.open, which run on the new project.
            /// </summary>
            void rebind(engine::application &engine);

            /// <summary>
            /// Installs the module consumer into the engine's module manager. The engine loads its modules before
            /// the editor exists, so the consumer joins the loaded ones as they are (module_manager::
            /// add_late_consumer): no module is unloaded or loaded for it. A module whose editor records it refuses
            /// stays loaded without them, with an ERROR that names it. Called by the constructor and rebind();
            /// public for tests that construct the context over a bare application.
            /// </summary>
            void install_module_consumer();

            /*---------------------------------------------------------------*/
            // Services

            [[nodiscard]] command_registry &registry() noexcept {
                return mRegistry;
            }

            [[nodiscard]] command_dispatcher &dispatcher() noexcept;

            [[nodiscard]] undo_stack &undo() noexcept;

            /// <summary>
            /// A held value in the workspace, including frames without a change.
            /// </summary>
            void set_value_drag(bool held) noexcept {
                mValueDrag = held;
            }

            /// <summary>
            /// Whether another writer must wait for the person's gizmo, light handle, or value drag.
            /// </summary>
            [[nodiscard]] bool is_dragging() const noexcept;

            /// <summary>
            /// The files the undo history keeps on disk (editor/core/undo_payload_store.h). A new one is made for each
            /// project that is opened.
            /// </summary>
            [[nodiscard]] undo_payload_store &undo_payloads() noexcept {
                return *mUndoPayloads;
            }

            /// <summary>
            /// undo().push(), and tells when the step was too large to be one: a WARN and warning
            /// {code: "UNDO_STEP_SPLIT"} saying how many of its commands can no longer be undone.
            /// </summary>
            undo_push push_undo_step(undo_entry entry);

            /// <summary>
            /// undo().end_transaction(), and tells the same.
            /// </summary>
            [[nodiscard]] core::result<void> end_transaction(u32 clientId);

            /// <summary>
            /// Starts the undo history new after 'command' changed something without an undo record: every step, what
            /// open transactions recorded and the file edits the play session kept go, since none of them can be taken
            /// back correctly across that change. A WARN and warning {code: "UNDO_HISTORY_RESET", message, cmd}.
            /// </summary>
            void start_new_history(std::string_view command, std::string_view label, std::string_view reason);

            [[nodiscard]] event_broadcaster &events() noexcept;

            [[nodiscard]] console_buffer &console() noexcept {
                return mConsole;
            }

            /// <summary>
            /// The imports the start of a windowed editor put off, and whatever waits for them.
            /// </summary>
            [[nodiscard]] background_imports &imports() noexcept {
                return mImports;
            }

            [[nodiscard]] const background_imports &imports() const noexcept {
                return mImports;
            }

            /// <summary>
            /// The assets the edits of the open scene brought into it, loaded and held while it names them. While the
            /// game plays, only what the editor changes counts (editing_work): what the game itself is given must
            /// load, or fail to, as it does in an exported game. That holds for a script's callbacks inside a command
            /// too (script_runtime::runs_game_code), such as OnCreate in play.start.
            /// </summary>
            [[nodiscard]] scene_assets &assets_of_scene() noexcept;

            [[nodiscard]] selection_set &selection() noexcept;

            /// <summary>
            /// The current selection as {guids, primary}: the sorted guids and the primary guid, null when nothing
            /// is selected. The one builder of that shape: selection.changed carries exactly this, and the
            /// selection.* answers add "entities" and "count" to it.
            /// </summary>
            [[nodiscard]] core::json::document selection_payload() const;

            /// <summary>
            /// Emits selection.changed with selection_payload(). The selection's on_changed and play.stop both emit
            /// through it, so every selection.changed has the same shape.
            /// </summary>
            void emit_selection_changed();

            [[nodiscard]] editor_camera &camera() noexcept;

            /// <summary>
            /// Scene navigation and number drags can hide the pointer independently of the game's cursor mode.
            /// </summary>
            [[nodiscard]] bool editor_holds_pointer() const noexcept {
                return scene_flying() || (mUiHost != nullptr && mUiHost->number_captured());
            }

            /// <summary>True while Scene owns the flight gesture, including a pointer lock in Play.</summary>
            [[nodiscard]] bool scene_flying() const noexcept {
                return mSceneFlying;
            }

            /// <summary>Reserve or release the Scene pointer so Game never releases Scene's capture.</summary>
            void set_scene_flying(bool flying) noexcept {
                mSceneFlying = flying;
            }

            [[nodiscard]] play_controller &play() noexcept {
                return *mPlay;
            }

            [[nodiscard]] const play_controller &play() const noexcept {
                return *mPlay;
            }

            [[nodiscard]] screenshot_service &screenshots() noexcept {
                return *mScreenshots;
            }

            [[nodiscard]] editor_module_consumer &module_consumer() noexcept {
                return *mModuleConsumer;
            }

            [[nodiscard]] editor_host *host() noexcept {
                return mHost;
            }

            /// <summary>
            /// The protocol server the application runs, or nullptr (tests without one).
            /// </summary>
            [[nodiscard]] protocol_server *server() noexcept {
                return mServer;
            }

            void set_server(protocol_server *server) noexcept {
                mServer = server;
            }

            /// <summary>
            /// The UI that serves commands such as editor.layout.reset, or nullptr: headless, or no UI layer is
            /// attached. Commands that need it answer NOT_AVAILABLE without one (docs/design/04_editor.md 3.14).
            /// </summary>
            [[nodiscard]] editor_ui_host *ui_host() noexcept {
                return mUiHost;
            }

            [[nodiscard]] const editor_ui_host *ui_host() const noexcept {
                return mUiHost;
            }

            /// <summary>
            /// Registers the UI (the UI layer when it attaches) or, with nullptr, forgets it (when it detaches). The
            /// host must stay alive while registered; rebind() forgets it.
            /// </summary>
            void set_ui_host(editor_ui_host *host) noexcept {
                mUiHost = host;
            }

            /// <summary>
            /// Register the draft query until this workspace closes or the editor rebinds.
            /// </summary>
            void set_pending_list_query(const std::shared_ptr<pending_list_query> &query) noexcept {
                mPendingListQuery = query;
            }

            /// <summary>
            /// Names pending project lists and the impact of applying them. Empty without a draft.
            /// </summary>
            [[nodiscard]] std::string pending_list_question() {
                const auto query = mPendingListQuery.lock();
                return query && *query ? (*query)(*this) : std::string{};
            }

            /// <summary>
            /// Register the workspace's query until that workspace goes away or the engine rebinds.
            /// </summary>
            void set_pending_import_query(const std::shared_ptr<pending_import_query> &query) noexcept {
                mPendingImportQuery = query;
            }

            /// <summary>
            /// Files with unapplied import settings, empty without a workspace. May reconcile outside edits.
            /// </summary>
            [[nodiscard]] std::string pending_import_files() {
                const auto query = mPendingImportQuery.lock();
                return query && *query ? (*query)(*this) : std::string{};
            }

            /*---------------------------------------------------------------*/
            // User configuration (docs/design/04_editor.md D12, 3.15)

            /// <summary>The examples available to this editor, independent of the open project.</summary>
            [[nodiscard]] const example_packs &examples() const;
            [[nodiscard]] example_packs &examples();

            /// <summary>
            /// The per-user configuration folder (--user-config or platform::user_config_directory()), empty when
            /// none could be resolved: the user settings then live in memory only.
            /// </summary>
            [[nodiscard]] const std::filesystem::path &user_config_directory() const noexcept {
                return mUserConfigDirectory;
            }

            /// <summary>
            /// Replaces the folder; the theme library reads its user themes from <directory>/themes (none for an empty
            /// directory) and the active theme is resolved again (sync_themes()).
            /// </summary>
            void set_user_config_directory(std::filesystem::path directory);

            /// <summary>
            /// The user settings this editor uses (active theme, recent projects), as loaded at startup and changed
            /// since. Changing them here does not save them: a change that must last goes through
            /// update_user_settings() on user_config_directory(), which re-reads the file other editors share. A theme
            /// chosen here takes effect at the next sync_themes() (the folder watch calls it twice a second).
            /// </summary>
            [[nodiscard]] editor_user_settings &user_settings() noexcept {
                return mUserSettings;
            }

            [[nodiscard]] const editor_user_settings &user_settings() const noexcept {
                return mUserSettings;
            }

            /// <summary>
            /// Replaces the settings and applies their activeTheme (sync_themes()) and undo limits. Nothing is written.
            /// </summary>
            void set_user_settings(editor_user_settings settings);

            /// <summary>
            /// Gives the undo history the limits of user_settings(). Steps that no longer fit go at once.
            /// </summary>
            void apply_undo_limits() noexcept;

            /// <summary>
            /// Whether the UI keeps dragged column widths (#352, user_width_store) and the Assets panel's view in the
            /// user settings; false until editor_application sets it (editor_application::keeps_column_widths).
            /// </summary>
            [[nodiscard]] bool keeps_column_widths() const noexcept {
                return mKeepsColumnWidths;
            }
            void set_keeps_column_widths(bool keeps) noexcept {
                mKeepsColumnWidths = keeps;
            }

            /*---------------------------------------------------------------*/
            // Themes (docs/design/04_editor.md D18, 3.15)

            /// <summary>
            /// The built-in and user themes and the active one. Its folder is <user config>/themes, set with
            /// set_user_config_directory(); the requested theme is user_settings().activeTheme.
            /// </summary>
            [[nodiscard]] theme_library &themes() noexcept {
                return mThemes;
            }

            [[nodiscard]] const theme_library &themes() const noexcept {
                return mThemes;
            }

            /// <summary>
            /// Requests user_settings().activeTheme from the library and, when the active theme changed since the last
            /// call (another theme, or new values of the same one), emits theme.changed {active} and asks the UI host,
            /// when one is registered, to refresh. Every change the context or a command makes to the themes ends with
            /// it; code that changes the library directly calls it too.
            /// </summary>
            void sync_themes();

            /// <summary>
            /// The folder watch tick() runs every THEME_WATCH_INTERVAL_TICKS ticks, callable at any time: reads the
            /// themes folder again when a theme file appeared, vanished or changed (theme_library::rescan), then
            /// sync_themes(). True when the folder had changed.
            /// </summary>
            bool rescan_themes();

            /*---------------------------------------------------------------*/
            // Project trust (decision D27 of 04_editor.md)

            /// <summary>
            /// The answers about which projects may be opened, or nullptr (a context built over a bare
            /// application in tests: project.trust, project.revoke_trust and project.trust_state then answer
            /// NOT_AVAILABLE). The editor_application owns it and applies it where a project is opened.
            /// </summary>
            [[nodiscard]] project_trust *trust() noexcept {
                return mTrust;
            }

            void set_trust(project_trust *answers) noexcept {
                mTrust = answers;
            }

            /// <summary>
            /// Whether the build of the project's scripts belongs to their files, or nullptr (a build without the
            /// scripting module, a context built over a bare application in tests). The editor_application owns it.
            /// </summary>
            [[nodiscard]] script_build *scripts() noexcept {
                return mScripts;
            }

            void set_scripts(script_build *scripts) noexcept {
                mScripts = scripts;
            }

            /// <summary>
            /// Whether a refused project is asked about in the editor window. The application turns it on for
            /// a windowed session that runs neither --exec nor --export; everywhere else nobody could answer.
            /// </summary>
            void set_trust_prompt_enabled(bool enabled) noexcept {
                mTrustPromptEnabled = enabled;
            }

            [[nodiscard]] bool trust_prompt_enabled() const noexcept {
                return mTrustPromptEnabled;
            }

            /// <summary>
            /// Whether the path fields' "..." shows the system's file picker, which waits for the person. The
            /// application turns it on for a session run by a person, as the trust prompt; no command shows one. It
            /// also lets the editor's layer set file_opener().
            /// </summary>
            void set_system_dialogs_enabled(bool enabled) noexcept {
                mSystemDialogs = enabled;
            }

            [[nodiscard]] bool system_dialogs_enabled() const noexcept {
                return mSystemDialogs;
            }

            /// <summary>
            /// What script.open hands a file to. The editor's layer sets it for a session run by a person while its
            /// window is there, where a protocol client may use it too; empty in a --headless, --exec or --export run.
            /// </summary>
            void set_file_opener(file_open_fn opener) {
                mFileOpener = std::move(opener);
            }

            [[nodiscard]] const file_open_fn &file_opener() const noexcept {
                return mFileOpener;
            }

            /// <summary>
            /// A run nobody watches (--exec, --export): a project.export whose folder a program uses then fails after a
            /// moment, instead of waiting until somebody closes that program. The application sets it.
            /// </summary>
            void set_unattended(bool unattended) noexcept {
                mUnattended = unattended;
            }

            [[nodiscard]] bool is_unattended() const noexcept {
                return mUnattended;
            }

            /// <summary>
            /// Makes 'projectRoot' the project the window asks about ("Do you trust the authors of this
            /// project?"), replacing an earlier one, and returns true. The question keeps the folder as
            /// project_trust::project_key resolves it (absolute, links followed), which is what an answer
            /// records and what PROJECT_NOT_TRUSTED reports, so the person is shown the folder that would be
            /// trusted whatever spelling asked for it; the path as given only when it has no key. Does
            /// nothing and returns false while prompts are not enabled or for an empty path. The prompt is
            /// editor state, not a command: it survives an engine restart and is reported by editor.state as
            /// trustPrompt.
            /// </summary>
            bool raise_trust_prompt(const std::filesystem::path &projectRoot);

            /// <summary>
            /// Ask before opening an older project, even if the folder was trusted previously.
            /// </summary>
            [[nodiscard]] core::result<void> offer_project_rename(std::shared_ptr<const project_rename> request);

            [[nodiscard]] const std::shared_ptr<const project_rename> &rename_prompt() const noexcept {
                return mRenamePrompt;
            }

            /// <summary>
            /// The project the window asks about, as raise_trust_prompt kept it; nullopt when it asks about
            /// none.
            /// </summary>
            [[nodiscard]] const std::optional<std::filesystem::path> &trust_prompt() const noexcept {
                return mTrustPrompt;
            }

            /// <summary>
            /// Closes the question unanswered ("Cancel"): nothing is recorded, the project stays as it was.
            /// </summary>
            void dismiss_trust_prompt() noexcept {
                mTrustPrompt.reset();
                mRenamePrompt.reset();
            }

            /// <summary>
            /// Closes the question when it is about 'projectRoot' (the same project_trust::project_key): the
            /// project was trusted by somebody, or it is the project that is now open. Another project's
            /// question stays.
            /// </summary>
            void close_trust_prompt_for(const std::filesystem::path &projectRoot);

            /*---------------------------------------------------------------*/
            // Changes too large to undo

            /// <summary>
            /// Whether the editor window asks its user before a change of its UI that is too large to undo. The
            /// application turns it on for a session run by a person; everywhere else such a change is only refused.
            /// Kept when the engine restarts.
            /// </summary>
            void set_unrecorded_prompt_enabled(bool enabled) noexcept {
                mUnrecordedPromptEnabled = enabled;
            }

            [[nodiscard]] bool unrecorded_prompt_enabled() const noexcept {
                return mUnrecordedPromptEnabled;
            }

            /// <summary>
            /// Keeps the refused request for the window's question ("Continue without undo?") and returns true. False,
            /// and nothing is kept, while the question is not enabled or already up: a text swapped above its buttons
            /// would get the wrong change confirmed. The question goes when it is answered or when another project
            /// opens. It neither holds up protocol clients nor changes with what they do. The dispatcher calls this.
            /// </summary>
            bool raise_unrecorded_prompt(unrecorded_request asked);

            /// <summary>
            /// What the window asks about; nullopt when it asks nothing.
            /// </summary>
            [[nodiscard]] const std::optional<unrecorded_request> &unrecorded_prompt() const noexcept {
                return mUnrecordedPrompt;
            }

            /// <summary>
            /// Closes the question for "Continue without undo" and hands out the request to dispatch, which now
            /// carries allowUnrecorded. It counts as sent when the question was raised: a scene edit is refused once
            /// another scene is open or play started or stopped, and unsaved changes made meanwhile are not
            /// discarded. nullopt when nothing is asked.
            /// </summary>
            [[nodiscard]] std::optional<protocol_request> take_unrecorded_prompt();

            /// <summary>
            /// Closes the question for "Cancel": nothing was changed, and nothing will be.
            /// </summary>
            void dismiss_unrecorded_prompt() noexcept {
                mUnrecordedPrompt.reset();
            }

            /*---------------------------------------------------------------*/
            // Scripts outside the assets folder

            /// <summary>
            /// Whether the editor window asks its user before it moves the scripts of an old project into the assets
            /// folder. The application turns it on for a session run by a person. Kept when the engine restarts.
            /// </summary>
            void set_script_move_prompt_enabled(bool enabled) noexcept {
                mScriptMovePromptEnabled = enabled;
            }

            /// <summary>
            /// Looks whether the open project has scripts or a Game.csproj where only earlier versions of the editor
            /// used them. The window then asks "Move the scripts into assets?"; where nobody is asked, one warning
            /// says how to move them. Nothing is moved here. The application calls this when a project has opened.
            /// </summary>
            void look_for_old_scripts();

            /// <summary>
            /// What the window offers to move; null when it asks nothing.
            /// </summary>
            [[nodiscard]] const script_move_offer *script_move_prompt() const noexcept {
                return mScriptMovePrompt.get();
            }

            /// <summary>
            /// Closes the question: for "Not now", which asks again when the project opens the next time, and once the
            /// scripts were moved.
            /// </summary>
            void dismiss_script_move_prompt() noexcept;

            /*---------------------------------------------------------------*/
            // Project and scene state

            [[nodiscard]] bool has_project() const noexcept {
                return mProject.has_value();
            }

            /// <summary>
            /// The editor's copy of the project (mutable: project.set_settings edits and saves it).
            /// </summary>
            [[nodiscard]] engine::project *project() noexcept;
            [[nodiscard]] const engine::project *project() const noexcept;

            /// <summary>
            /// The project.json "rendering.defaults" the project held when the engine opened it (at startup and
            /// after project.open's restart, which also clears the history), as the project parsed it (a legacy
            /// rendering.anti_aliasing already moved in); a null document without a project or without the key. In a
            /// build with the renderer, the defaults whose problems a replace (an undo) of project.set_settings may
            /// put back: every accepted edit since opening has problem paths among these. project.set_settings checks
            /// nothing without the renderer or while engine_context::renderDefaults is null, so there a later save may
            /// hold invalid values too.
            /// </summary>
            [[nodiscard]] const core::json::document &opened_render_defaults() const noexcept {
                return mOpenedRenderDefaults;
            }

            [[nodiscard]] bool has_scene() const noexcept {
                return mEditingPrefab != nullptr || mSceneOpen;
            }

            /// <summary>
            /// The asset path of the open scene ("assets://scenes/main.scene.json"), "" for an unsaved one.
            /// </summary>
            [[nodiscard]] const std::string &scene_path() const noexcept {
                return mScenePath;
            }

            /// <summary>
            /// The Hierarchy heading and the first part of a prefab path. Prefer the saved file's exact spelling.
            /// </summary>
            [[nodiscard]] std::string_view scene_title() const;

            /// <summary>
            /// The scene was opened, created or closed: sets whether one is open and its path, clears the dirty
            /// flag and advances scene_generation().
            /// </summary>
            void set_scene_state(bool open, std::string path);

            /// <summary>
            /// The text of the open scene as Save writes it, made by scene::write_scene_text from the entities and from
            /// what the scene's text keeps beside them since it was opened or last saved: what it says that no entity
            /// shows at the moment, such as the changes of a copy whose prefab is missing. Every writer of the open
            /// scene takes its text here (Save, the autosave, File Recovery, the size line), or the next file loses
            /// those. 'kept' gets what stays beside the scene once this text is its file: a Save hands it to
            /// keep_scene_text() after the file is written, a writer of a copy leaves it out.
            /// </summary>
            [[nodiscard]] core::result<std::string> write_scene(
              std::shared_ptr<const scene::scene_text> *kept = nullptr
            );

            /// <summary>
            /// The open scene was saved as the text write_scene() gave with this 'kept'.
            /// </summary>
            void keep_scene_text(std::shared_ptr<const scene::scene_text> kept) noexcept;

            /// <summary>
            /// What lets the copies in the open scene follow their prefabs, once per tick() and at the end of a
            /// play session.
            /// </summary>
            [[nodiscard]] prefab_follow &prefab_following() noexcept {
                return *mPrefabFollow;
            }

            /// <summary>
            /// What the open scene's text keeps beside its entities, nullptr for a scene that was never a file or
            /// whose file is from before prefabs stayed connected: such a scene keeps nothing.
            /// </summary>
            [[nodiscard]] const std::shared_ptr<const scene::scene_text> &kept_scene_text() const noexcept;

            /// <summary>
            /// Edits scene settings without replacing a script's gravity for an unrelated change.
            /// </summary>
            void set_scene_settings(core::json::document settings);

            /// <summary>
            /// Queues the scene override or the current project's gravity for the next physics push.
            /// </summary>
            void refresh_scene_gravity();

            /// <summary>
            /// The open scene was saved under another path (scene.save_as): sets the path and clears the dirty
            /// flag. The scene is the same one, so scene_generation() does not move.
            /// </summary>
            void set_scene_path(std::string path);

            /// <summary>
            /// Advances whenever the scene the editor shows is replaced or closed: set_scene_state() (scene.new,
            /// scene.open, scene.close), an engine bound by rebind() and the startup scene bind_engine() adopts.
            /// An asynchronous command compares it at completion with the value at dispatch to tell that the scene
            /// it started on is gone (code sweep F736). A play session restores its snapshot into the same scene
            /// without moving it: play_controller::state_changes() covers that.
            /// </summary>
            [[nodiscard]] u64 scene_generation() const noexcept {
                return mSceneGeneration;
            }

            /// <summary>
            /// Identifies this opening of a scene even across process boundaries. A reopened file gets a new token.
            /// </summary>
            [[nodiscard]] core::uuid scene_token() const noexcept;

            /// <summary>
            /// An unfinished Cut belongs to this editor alone. Clipboard text can authorise only a copy.
            /// </summary>
            [[nodiscard]] std::shared_ptr<held_objects> &object_transfer() noexcept;

            /// <summary>
            /// The document, selection and source at the start of a script drag.
            /// </summary>
            [[nodiscard]] std::shared_ptr<ui::script_attachment> &script_drag() noexcept {
                return mScriptDrag;
            }

            /// <summary>
            /// A script choice or refusal waiting for the workspace to show its prompt.
            /// </summary>
            [[nodiscard]] std::shared_ptr<ui::script_attachment> &script_request() noexcept {
                return mScriptRequest;
            }

            /// <summary>
            /// Remembers the Assets row for drop diagnostics even if the record disappears. A null id ends the drag.
            /// </summary>
            void set_asset_drag(core::uuid id, bool multiple) {
                mMultipleDrag = multiple;
                if (mDraggedAsset != id) {
                    mScriptDrag.reset();
                    mDraggedAsset = id;
                    const auto *database = asset_database();
                    mDraggedPath = id.is_null() || database == nullptr ? std::string{} :
                      database->asset_path_of(id).value_or(std::string{});
                }
            }

            /// <summary>
            /// The source path at pickup, for messages only. Placement must look up the id again at delivery.
            /// </summary>
            [[nodiscard]] std::string_view dragged_asset_path(core::uuid id) const noexcept {
                return id == mDraggedAsset ? std::string_view(mDraggedPath) : std::string_view{};
            }

            /// <summary>
            /// True when the dragged asset is part of a multiple selection in Assets.
            /// </summary>
            [[nodiscard]] bool is_multiple_asset_drag(core::uuid id) const noexcept {
                return mMultipleDrag && !id.is_null() && id == mDraggedAsset;
            }

            /// <summary>
            /// Advances whenever a command makes or removes a folder under assets:// (asset.create_folder, asset.delete
            /// of a folder, their undo and redo), so the Assets panel lists the folders again at once: a folder without
            /// an asset is no record of the asset database. A folder made outside the editor does not move it.
            /// </summary>
            [[nodiscard]] u64 asset_folder_revision() const noexcept {
                return mAssetFolderRevision;
            }

            /// <summary>
            /// Advances asset_folder_revision().
            /// </summary>
            void note_asset_folders_changed() noexcept {
                ++mAssetFolderRevision;
            }

            /// <summary>
            /// Stop listening to editor previews before the game's scripts start or the mixer goes away.
            /// </summary>
            [[nodiscard]] core::event<> &on_end_listening() noexcept {
                return mEndListening;
            }

            /// <summary>
            /// After a successful move, Undo, or Redo, before the Assets panel next lists folders.
            /// </summary>
            [[nodiscard]] core::event<const asset_folder_moves &> &on_asset_folders_moved() noexcept {
                return mAssetFoldersMoved;
            }

            /// <summary>
            /// True when 'assetPath' names the source file of the registered asset 'id'. Decided by file, not by
            /// spelling (code sweep F656): the database looks a path up exactly, while a case-insensitive volume
            /// opens "Scenes/Main" as the file registered as scenes/main, so a path the lookup does not resolve to
            /// the asset is compared with the asset's file on disk (assets:// only, the mount whose directory the
            /// project names). False for "", for an unknown asset and without an asset database.
            /// </summary>
            [[nodiscard]] bool names_asset(std::string_view assetPath, const assets::asset_id &id);

            /// <summary>
            /// True when the asset is the file behind the open scene (names_asset() of scene_path()): the one test
            /// asset.delete applies before it asks for closeOpenScene and the asset browser before it asks the user
            /// (04_editor.md D20). False without an open scene and for a scene that has no path yet.
            /// </summary>
            [[nodiscard]] bool is_open_scene(const assets::asset_id &id);

            /// <summary>
            /// True when the open scene differs from its file (04_editor.md D12). A successful undoable mutation
            /// that is not ON_DISK marks it dirty (an ON_DISK command changes the project's files, not the scene);
            /// Undo and Redo clear the mark on returning to the saved step. NO_UNDO commands
            /// (scene.save, scene.new, ...) manage the flag themselves; play.stop puts back the flag of before
            /// play, or sets it after a failed restore or when pinned values were applied (code sweep F473).
            /// </summary>
            [[nodiscard]] bool scene_dirty() const noexcept;

            void set_scene_dirty(bool dirty) noexcept;

            /// <summary>
            /// Notes that a step, or History with it, wrote the prefab file at 'path' while the open scene has
            /// unsaved changes or gets them by it: 'before' and 'after' are digests of the file's contents, 'handed'
            /// the parts the step gave to a prefab, each with the prefab's name, and 'takenBack' says that an Undo
            /// wrote. Until the scene is saved, its file and the prefab's do not fit together (#395):
            /// unsaved_file_lines() says how. Saving the scene, or opening another, forgets the notes: the scene's
            /// file and the prefabs fit together again.
            /// </summary>
            void note_step_file(
              std::string_view path,
              u64 before,
              u64 after,
              bool takenBack,
              std::span<const std::pair<std::string, std::string>> handed
            );

            /// <summary>
            /// Notes that a Save of the person wrote the open scene's file at the asset path 'path': 'bytes' bytes
            /// with the digest 'digest'. From then on the file is the person's, and a step of History that wrote it
            /// before leaves it alone (saved_by_person). Opening, closing, or making a scene forgets the note.
            /// </summary>
            void note_scene_saved(std::string_view path, u64 digest, u64 bytes);

            /// <summary>
            /// Whether the file at the asset path 'path' holds what the person's last Save of the open scene wrote.
            /// </summary>
            [[nodiscard]] bool saved_by_person(std::string_view path, u64 digest, u64 bytes) const noexcept;

            /// <summary>
            /// True when note_file_of_today() was told about 'file' with this size and write time: the prefab's or
            /// scene's file was one of today (version 2) then, and it has not been written since. An Apply asks
            /// this about every file around its prefab, so that it reads only the files that are new to it or
            /// changed (#395).
            /// </summary>
            [[nodiscard]] bool is_file_of_today(const assets::asset_id &file, u64 size, u64 writeTime) const;

            /// <summary>
            /// Notes that the prefab's or scene's file 'file' was read as a file of today while it had this size
            /// and write time.
            /// </summary>
            void note_file_of_today(const assets::asset_id &file, u64 size, u64 writeTime);

            /// <summary>
            /// What the question about unsaved changes adds for the prefab files that are no longer as they were when
            /// the scene was saved last: at most one sentence about parts that a prefab has now and the scene's file
            /// still has too ("'light' is in 'wheel' now. Without saving, it's there twice."), and one about parts
            /// an Undo took back from a prefab after the scene was saved ("'door' was taken back by Undo after this
            /// scene was saved. Without saving, it's gone from the scene."). Empty when every file is as it was.
            /// </summary>
            [[nodiscard]] std::vector<std::string> unsaved_file_lines() const;

            /// <summary>
            /// Advances whenever the scene is marked dirty, also when it was dirty before: a request that waits
            /// compares it to tell whether the unsaved changes are still the ones its client knew of.
            /// </summary>
            [[nodiscard]] u64 scene_edits() const noexcept {
                return mSceneEdits;
            }

            /// <summary>
            /// The scene that is open and the play state now, to tell later whether either was replaced.
            /// </summary>
            [[nodiscard]] scene_moment moment() const noexcept;

            /// <summary>
            /// True when 'request', just carried out, replaced the scene or changed the play state since 'before', and
            /// what its sender wrote behind it is meant for the new state. So it is for the scene that it opened
            /// itself. It is not for a request that waited while another scene came or Play changed: a play.stop then
            /// ended somebody else's game.
            /// </summary>
            [[nodiscard]] bool is_own_change(
              const protocol_request &request,
              const scene_moment &before
            ) const noexcept;

            /// <summary>
            /// Resolves a scene argument to the canonical asset path the database registers: a "scheme://" path
            /// keeps its scheme, anything else is relative to assets://; the relative part gets forward slashes
            /// and loses empty, "." and resolvable ".." segments and any leading separator; ".scene.json" is
            /// appended when missing (compared without case; a bare ".json" is replaced). "" for a blank path
            /// and for one that leaves its mount ("..", "../x", a drive-letter path).
            /// </summary>
            [[nodiscard]] static std::string normalise_scene_path(std::string_view path);

            /*---------------------------------------------------------------*/
            // Revision, frame, options

            [[nodiscard]] u64 revision() const noexcept;

            /// <summary>
            /// Increments the revision (every mutating command). Whether the scene is marked dirty as well is
            /// scene_dirty()'s rule.
            /// </summary>
            u64 bump_revision();

            /// <summary>
            /// The display mode given to the constructor.
            /// </summary>
            [[nodiscard]] editor_display_mode display_mode() const noexcept {
                return mDisplayMode;
            }

            /// <summary>
            /// True for HEADLESS and HEADLESS_OFFSCREEN: the session has no window.
            /// </summary>
            [[nodiscard]] bool is_headless() const noexcept {
                return mDisplayMode != editor_display_mode::WINDOWED;
            }

            /// <summary>
            /// The former name of is_headless(), kept for one wave (code sweep F624); returns is_headless().
            /// </summary>
            [[deprecated("use is_headless()")]] [[nodiscard]] bool headless() const noexcept {
                return is_headless();
            }

            /// <summary>
            /// True for HEADLESS_OFFSCREEN only: view commands are meant to render off-screen.
            /// </summary>
            [[nodiscard]] bool offscreen() const noexcept {
                return mDisplayMode == editor_display_mode::HEADLESS_OFFSCREEN;
            }

            [[nodiscard]] view_mode current_view_mode() const noexcept;

            void set_view_mode(view_mode mode) noexcept {
                mViewMode = mode;
            }

            /// <summary>
            /// The shading mode set for the Scene panel; LIT until view.set_debug_view changes it. Kept across rebind,
            /// as the view mode is. The Scene panel draws in it (viewport_panel::update, apply_debug_view) and the
            /// options strip's Shaded menu shows and sets it.
            /// </summary>
            [[nodiscard]] shading_mode current_shading_mode() const noexcept {
                return mShadingMode;
            }

            /// <summary>
            /// Sets the shading mode for the Scene panel (view.set_debug_view). Screenshots are not affected: each one
            /// names its own.
            /// </summary>
            void set_shading_mode(shading_mode mode) noexcept {
                mShadingMode = mode;
            }

            [[nodiscard]] debug_draw_flags &debug_draw() noexcept;

            /// <summary>
            /// The dotnet program script.compile spawns ("dotnet" by default; tests point it elsewhere).
            /// </summary>
            [[nodiscard]] const std::string &dotnet_executable() const noexcept {
                return mDotnetExecutable;
            }

            void set_dotnet_executable(std::string executable);

            /// <summary>
            /// The Conjure.Bootstrap project of the engine source this editor was built from, which project.export
            /// publishes while the file exists and prebuilt_managed_directory() holds no prebuilt SDK manifest (an
            /// editor run from its build tree); empty for an editor built without scripting, and for one built to be
            /// installed (CONJURE_TRIM_BUILD_PATHS keeps no path of the machine that built it). An
            /// installed editor exports with prebuilt_managed_directory(), which wins even where the path is known and
            /// still exists (owner decision OWN-INSTALL).
            /// </summary>
            [[nodiscard]] const std::filesystem::path &bootstrap_project() const noexcept {
                return mBootstrapProject;
            }

            /// <summary>
            /// Replaces bootstrap_project(); an empty path stands for an editor without a source tree (tests stand in
            /// for an installed editor so).
            /// </summary>
            void set_bootstrap_project(std::filesystem::path project);

            /// <summary>
            /// The folder project.export copies the prebuilt SDK from whenever it holds the manifest
            /// export_pipeline::MANAGED_SDK_MANIFEST_NAME, before it considers bootstrap_project(): the one
            /// set_prebuilt_managed_directory() named, otherwise engine().managed_directory(), the managed/ folder
            /// beside the editor that an installed editor also runs its scripts from (owner decision OWN-INSTALL). A
            /// build tree's development SDK (bin/managed) never holds the manifest.
            /// </summary>
            [[nodiscard]] std::filesystem::path prebuilt_managed_directory() const;

            /// <summary>
            /// Names the folder of prebuilt_managed_directory(); empty restores the default.
            /// </summary>
            void set_prebuilt_managed_directory(std::filesystem::path directory);

            /// <summary>
            /// True while a script.compile runs: its task holds the token registered with
            /// set_script_compile_token, and the token expires when the task finishes or is dropped.
            /// </summary>
            [[nodiscard]] bool script_compile_pending() const noexcept {
                return !mScriptCompileToken.expired();
            }

            /// <summary>
            /// Registers the token the running script.compile task owns (see script_compile_pending).
            /// </summary>
            void set_script_compile_token(const std::shared_ptr<void> &token) noexcept {
                mScriptCompileToken = token;
            }

            /// <summary>
            /// The cancel flag of the running project.export, null when none runs: set to true, it makes the export's
            /// task cancel the export at its next tick.
            /// </summary>
            [[nodiscard]] std::shared_ptr<bool> export_cancel_flag() const noexcept {
                return mExportCancel.lock();
            }

            /// <summary>
            /// True for the commands that would end a running project.export, editor.quit and project.open, while one
            /// runs: whoever dispatches a client's request waits with them until the export has ended. The window
            /// asks its person instead, and what they then choose ends the export.
            /// </summary>
            [[nodiscard]] bool waits_for_export(std::string_view command) const noexcept;

            /// <summary>
            /// How far the running project.export is, or how far the last one came.
            /// </summary>
            [[nodiscard]] const export_status &last_export_status() const noexcept {
                return mExportStatus;
            }

            /// <summary>
            /// The status of the export with this number, null when it is neither the last one nor the one before it.
            /// An export can end and the next one begin before a panel looks again.
            /// </summary>
            [[nodiscard]] const export_status *export_status_of(u64 number) const noexcept {
                if (number == mExportStatus.number) {
                    return &mExportStatus;
                }
                return number == mEarlierExportStatus.number ? &mEarlierExportStatus : nullptr;
            }

            void set_export_piece(u64 number, engine::export_piece piece) {
                if (mExportStatus.number == number) {
                    mExportStatus.piece = piece;
                }
            }

            void set_export_status(export_status status) {
                if (status.number != mExportStatus.number) {
                    mEarlierExportStatus = std::move(mExportStatus);
                }
                mExportStatus = std::move(status);
            }

            /// <summary>
            /// Who shows the lines of a running export that the Console doesn't get. Nobody for an empty function.
            /// </summary>
            void set_export_line_sink(export_line_fn sink) {
                mExportLines = std::move(sink);
            }

            void tell_export_line(u64 number, core::log_level level, std::string_view line) const {
                if (mExportLines) {
                    mExportLines(number, level, line);
                }
            }

            /// <summary>
            /// Folders repaired in this project, kept until a successful export reports them.
            /// </summary>
            [[nodiscard]] std::shared_ptr<std::vector<std::filesystem::path>> restored_exports() const noexcept {
                return mRestoredExports;
            }

            /// <summary>
            /// Lends a decision channel to the Export window's own request during dispatch. Other clients cannot
            /// request an interactive wait or answer on the person's behalf.
            /// </summary>
            void set_export_review(u32 clientId, const std::shared_ptr<engine::export_review> &review) noexcept {
                mExportReviewer = clientId;
                mExportReview = review;
            }

            /// <summary>
            /// Empty outside the matching dispatch. A task keeps only this weak reference.
            /// </summary>
            [[nodiscard]] std::weak_ptr<engine::export_review> export_review_for(u32 clientId) const noexcept {
                return clientId == mExportReviewer ? mExportReview : std::weak_ptr<engine::export_review>{};
            }

            /// <summary>
            /// Registers the flag the running project.export task owns (see export_cancel_flag).
            /// </summary>
            void set_export_cancel_flag(const std::shared_ptr<bool> &flag, bool replacing = false) noexcept {
                mExportCancel = flag;
                mReplacingExport = replacing;
            }

            /// <summary>
            /// True while the export can replace an earlier game. Used by the cancellation question.
            /// </summary>
            [[nodiscard]] bool replacing_export() const noexcept {
                return !mExportCancel.expired() && mReplacingExport;
            }

            /// <summary>
            /// The build configuration of the last script.compile that succeeded ("Debug" until one did, and again
            /// after a project.open): script.reload loads its output.
            /// </summary>
            [[nodiscard]] const std::string &last_script_configuration() const noexcept {
                return mLastScriptConfiguration;
            }

            /// <summary>
            /// Records the configuration of a script.compile that succeeded (compile_task calls it); rebind() resets it
            /// to "Debug".
            /// </summary>
            void set_last_script_configuration(std::string configuration);

            /// <summary>
            /// The width / height of the viewport the UI draws (DEFAULT_VIEWPORT_ASPECT until a viewport panel
            /// reports one): view.pick builds its ray with it when the request names no aspect.
            /// </summary>
            [[nodiscard]] f32 viewport_aspect() const noexcept;

            /// <summary>
            /// Records the viewport's width / height; a value that is not finite or not positive is ignored.
            /// </summary>
            void set_viewport_aspect(f32 aspect) noexcept;

            /// <summary>
            /// Last Scene picture height in framebuffer pixels. A headless editor starts at 720.
            /// </summary>
            [[nodiscard]] u32 viewport_height() const noexcept;

            /// <summary>
            /// UI scale in pixels of the last Scene picture, one before the first picture or headless.
            /// </summary>
            [[nodiscard]] f32 viewport_scale() const noexcept;

            /// <summary>
            /// Records the height and matching scale for box sampling, icon limits and screen-space pictures.
            /// </summary>
            void set_viewport_height(u32 height, f32 scale = 1.0f) noexcept;

            void set_requests_per_frame(usize count) noexcept {
                mRequestsPerFrame = count;
            }

            /*---------------------------------------------------------------*/
            // Frame

            /// <summary>
            /// The per-frame body (docs 3.2): server poll, completed async replies, inbound requests (capped),
            /// play tick, screenshot tick, log events, server flush. Called by the editor layer's on_update or
            /// by editor_application::headless_tick. Once a request leaves a project.open pending, the requests
            /// after it are not dispatched on the project about to close: they are held, in order, and dispatched
            /// first in the next tick (within the same cap), after the restart; those of a client that disconnected
            /// meanwhile are dropped (code sweep F091).
            /// While imports the start put off are left (imports()), a client's requests are held the same way: the
            /// types and dependencies of those sources are not known yet, and an answer without them would look
            /// complete. session.hello, session.ping, session.subscribe, project.trust, project.trust_state,
            /// editor.quit and project.open run at once, unless the client has an earlier request waiting;
            /// project.cancel_export always does. A progress event tells how far the imports are. An action of the
            /// person that waits for imports follows the held requests, which were sent before it could happen. A held
            /// scene edit is refused with STALE_STATE when another scene was opened or the play state changed
            /// meanwhile, unless a request of the same client did that, and rebind() answers what waits for the old
            /// project's imports with CANCELLED.
            /// </summary>
            void tick();

            /// <summary>
            /// Routes the responses of a client to an in-process sink instead of the server (the headless
            /// runner registers its exec client here). A later registration for the same id replaces it. 'issuer' is
            /// the client whose request the in-process one carries out (editor.exec_file); 0: nobody's.
            /// </summary>
            void register_response_sink(u32 clientId, response_sink sink, u32 issuer = 0);
            void unregister_response_sink(u32 clientId);

            /// <summary>
            /// Answers every project.export of this client that still waits for the imports with CANCELLED and drops
            /// it. False when there is none.
            /// </summary>
            bool cancel_held_export(u32 clientId);

            /// <summary>
            /// The client on whose behalf 'clientId' sends its requests, through any number of files; itself for a
            /// client that sends its own.
            /// </summary>
            [[nodiscard]] u32 issuer_of(u32 clientId) const noexcept;

            /// <summary>
            /// Hands a response to its client's sink or to the server.
            /// </summary>
            void deliver_response(const protocol_response &response);

            /// <summary>
            /// Adds a task tick() advances every frame until it reports completion.
            /// </summary>
            void add_frame_task(std::unique_ptr<frame_task> task);

            [[nodiscard]] usize frame_task_count() const noexcept {
                return mFrameTasks.size();
            }

            /// <summary>
            /// The engine is shutting down: every frame task's release_engine() runs now and the scene's assets are let
            /// go, while the engine's asset manager and database still exist. The editor's frame layer calls it when
            /// the engine detaches it (editor_application::engine_stopping); the tasks themselves are destroyed later,
            /// by rebind() or the destructor.
            /// </summary>
            void release_engine_work();

            /// <summary>
            /// Writes {project, scene, playState, revision, selection, headless, offscreen, port, clients, agents,
            /// frame, trustPrompt}: 'clients' counts every connection of the protocol server
            /// (protocol_server::client_count, in-process loopback clients such as the AI session panel included),
            /// 'agents' only the TCP and stdio clients the status bar counts (protocol_server::agent_count);
            /// trustPrompt is the path of the project the window asks about, or null.
            /// </summary>
            [[nodiscard]] core::json::document describe_state() const;

            /// <summary>
            /// Marks what runs in its scope as the editor's own work on the scene, not the game's: a command and the
            /// context's tick() open one.
            /// </summary>
            class CONJURE_API editing_work {
                private:
                    editor_context *mContext = nullptr;

                public:
                    explicit editing_work(editor_context &context) noexcept;
                    ~editing_work();

                    editing_work(const editing_work &) = delete;
                    editing_work &operator=(const editing_work &) = delete;
            };

        private:
            void bind_engine(engine::application &engine);

            /// <summary>
            /// The kept text of the open scene lets go of the values of these components
            /// (scene::without_component_values): the module whose code made them is about to close.
            /// </summary>
            void release_scene_text_values(std::span<const u16> ids);

            /// <summary>
            /// Logs an ERROR for each module that failed to load before this context existed. The first engine of
            /// an editor loads its modules before the Console listens to the log, which replays nothing, so without
            /// it the Console says nothing of a plugin that is missing, one that is not built yet for example. A
            /// later engine (rebind) starts with the Console listening.
            /// </summary>
            void report_modules_failed_before();

            /// <summary>
            /// Logs one WARN when the open project's scripts can't run (can_run_scripts), for the same reason: the
            /// engine's own warning of a missing .NET runtime came before the Console listened.
            /// </summary>
            void report_scripts_unavailable_before();
            void forward_log_events();

            /// <summary>
            /// True while something of the client is still with the editor: a request held back behind a
            /// project.open, for an export or for the imports, one that is pending, or an answer not sent yet.
            /// </summary>
            [[nodiscard]] bool holds_work_of(u32 clientId) const noexcept;

            /// <summary>
            /// Takes the request into mHeldRequests and returns true when it waits for the running export or for the
            /// imports the start put off, or its client already has one there: a client's requests keep their order.
            /// project.cancel_export never waits, and neither does an ending command that the client's token refuses.
            /// A project.export that waits for the imports, what its client sent before it, and an editor.quit or
            /// project.open behind it, are recorded now and carried out although their client leaves, as they are once
            /// the export runs.
            /// </summary>
            [[nodiscard]] bool hold_request(protocol_request &request);

            /// <summary>
            /// push_undo_step() and end_transaction(): the notice about a step of 'commands' commands, when one is due.
            /// </summary>
            void tell_undo_push(undo_push pushed, std::string_view label, usize commands);

            /// <summary>
            /// hold_request() only: the request is carried out although its client leaves, and the audit log has it.
            /// </summary>
            void keep_without_client(protocol_request &request);

            /// <summary>
            /// True while requests of clients go before the action of the person that waits for its imports: all that
            /// wait, for an action that needs the whole list, and otherwise those that can change the scene or the play
            /// state. What such a request started has to end too (an editor.exec_file).
            /// </summary>
            [[nodiscard]] bool requests_go_first() const;

            /// <summary>
            /// rebind() only: answers what waited for the imports of the project that is gone.
            /// </summary>
            void cancel_requests_of_the_old_project();

            /// <summary>
            /// A request of this client replaced the scene or changed the play state: what it sent behind that one is
            /// meant for the new state (protocol_request::heldSince).
            /// </summary>
            void follow_own_change(u32 clientId);

            /// <summary>
            /// Hands what waited for something that has ended to the frame's requests, ahead of the others. They are
            /// looked at again there: one may have to wait for something else now.
            /// </summary>
            void release_held_requests();
    };

    /// <summary>
    /// The wire name of a shading mode, as view.set_debug_view and view.screenshot's debugView spell it: "lit" or
    /// "ambient_occlusion" ("lit" for a value outside the enum).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(editor_context::shading_mode mode) noexcept;

    /// <summary>
    /// Parses a wire name ("lit" or "ambient_occlusion", exactly); nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<editor_context::shading_mode> parse_shading_mode(
      std::string_view text
    ) noexcept;
}
