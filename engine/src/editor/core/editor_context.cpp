#include "conjure/editor/editor_context.h"

#include "editor/core/example_store.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/prefab_view.h"
#include "editor/core/project_rename.h"

#include "editor/core/scene_autosave.h"
#include "editor/core/scene_view.h"
#include "editor/core/script_build.h"

#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "editor/core/script_move.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/core/assert.h"
#include "conjure/core/delegate.h"
#include "conjure/core/error.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "engine/scene_gravity.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/physics_layers.h"
    #include "conjure/physics/physics_world.h"
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace conjure::editor {

    struct editor_context::edit_queries {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        std::unique_ptr<const physics::physics_world> snapshot{};
        u64 structure = 0;
        assets::asset_manager *manager = nullptr;
        assets::asset_subscription changes = {};

        ~edit_queries() {
            if (manager != nullptr) {
                manager->unsubscribe(changes);
            }
        }
#endif
    };

    namespace {
        [[nodiscard]] std::string project_text(const std::filesystem::path &path) {
            const auto text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        // Only explicit Edit queries pay for this read. Another editor can change the selected file
        // without changing its size or timestamp. Leave the open project and its Undo baseline alone.
        [[nodiscard]] core::result<physics::physics_layer_table> edit_query_layers(const engine::project &project) {
            CONJURE_TRY_ASSIGN(const auto kind, core::vfs::native_kind_of(project.file_path()));
            if (kind != core::vfs::native_entry_kind::REGULAR_FILE) {
                return core::make_error(
                  core::error_code::IO_FAILURE, "'{}' is not a regular file", project.file_name()
                );
            }
            core::vfs::native_file_system files(project.root_directory(), true);
            CONJURE_TRY_ASSIGN(const auto bytes, files.read_file(project.file_name()));
            const std::string_view text(
              bytes.empty() ? "" : reinterpret_cast<const char *>(bytes.data()), bytes.size()
            );
            CONJURE_TRY_ASSIGN(const auto disk, project.reparse(text));
            const auto section = disk.description().extensions.root()["physics_layers"];
            if (!section.is_valid() || section.is_null()) {
                return physics::physics_layer_table{};
            }
            return physics::physics_layer_table::from_json(section);
        }
#endif

        constexpr usize LOG_EVENTS_PER_FRAME = 256;

        // The mount the project's assets directory backs (engine::application mounts it under this name).
        constexpr std::string_view ASSETS_MOUNT = "assets";

        /// <summary>
        /// The file an assets:// path names on disk, nullopt for a path of another mount or one that is no asset
        /// path. The file need not exist.
        /// </summary>
        [[nodiscard]] std::optional<std::filesystem::path> assets_file_of(
          const engine::project &project,
          std::string_view assetPath
        ) {
            const std::optional<assets::asset_path_parts> parts = assets::split_asset_path(assetPath);
            if (!parts.has_value() || parts->mount != ASSETS_MOUNT) {
                return std::nullopt;
            }
            // Through char8_t: a narrow string would be read in the ANSI code page on Windows.
            const std::u8string relative(parts->relativePath.begin(), parts->relativePath.end());
            return project.assets_directory() / std::filesystem::path(relative);
        }

        /// <summary>
        /// The Conjure.Bootstrap project of the engine source this editor was built from: engine/src/editor/
        /// CMakeLists.txt defines CONJURE_EDITOR_BOOTSTRAP_PROJECT in a build with scripting, except in a tree whose
        /// binaries ship (CONJURE_TRIM_BUILD_PATHS: the installed editor exports with its managed/ SDK). Empty
        /// without it.
        /// </summary>
        [[nodiscard]] std::filesystem::path compiled_bootstrap_project() {
#if defined(CONJURE_EDITOR_BOOTSTRAP_PROJECT)
            // Through char8_t: the configure wrote the path as UTF-8, which a narrow path would read in the ANSI
            // code page on Windows.
            const std::string_view text = CONJURE_EDITOR_BOOTSTRAP_PROJECT;
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
#else
            return {};
#endif
        }

        /// <summary>
        /// Game.csproj can be open in a code editor long before the first build. Keep the local SDK path with
        /// the other machine-specific files, even when the editor won't run the project's scripts.
        /// </summary>
        [[nodiscard]] core::result<void> prepare_script_props(
          const std::filesystem::path &root,
          const std::filesystem::path &managed
        ) {
            const std::filesystem::path state = root / ".conjure";
            const auto folder = core::vfs::native_kind_of(state);
            if (!folder.has_value() && folder.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return folder.get_error();
            }
            if (folder.has_value() && folder.value() != core::vfs::native_entry_kind::DIRECTORY) {
                return core::error(core::error_code::IO_FAILURE, ".conjure is a link or not a folder");
            }
            CONJURE_TRY(make_state_folder(root));
            if (managed.empty()) {
                return {};
            }
            const auto ignore = core::vfs::native_kind_of(state / ".gitignore");
            if (!ignore.has_value()) {
                if (ignore.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    // make_state_folder already warned. Don't expose a local path to version control.
                    return {};
                }
                return ignore.get_error();
            }
            if (ignore.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
                return core::error(core::error_code::IO_FAILURE, ".conjure/.gitignore is not a regular file");
            }
            return engine::write_script_build_props(root, managed);
        }

        [[nodiscard]] bool ends_the_project(std::string_view command) noexcept {
            return command == "editor.quit" || command == "project.open" || command == "project.close";
        }

        /// <summary>
        /// The commands a client gets an answer to while imports the start put off are left: they say that the editor
        /// is there or end what it does, or are needed for that, and none of them looks at an asset.
        /// </summary>
        [[nodiscard]] bool runs_during_imports(std::string_view command) noexcept {
            return command == "session.hello" || command == "session.ping" || command == "session.subscribe" ||
                   command == "project.trust" || command == "project.trust_state" || ends_the_project(command);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // editor_host

    editor_host::editor_host() = default;
    editor_host::~editor_host() = default;

    frame_task::frame_task() = default;
    frame_task::~frame_task() = default;

    void frame_task::release_engine(editor_context &context) {
        (void) context;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // display_mode_for

    editor_display_mode display_mode_for(const editor_options &options) noexcept {
        if (!options.headless) {
            return editor_display_mode::WINDOWED;
        }
        if (options.offscreen) {
            return editor_display_mode::HEADLESS_OFFSCREEN;
        }
        return editor_display_mode::HEADLESS;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // editor_context

    editor_context::editor_context(engine::application &engine, editor_host *host, editor_display_mode displayMode) :
        mEngine(&engine),
        mHost(host),
        mImports(mEvents),
        mDisplayMode(displayMode) {
        mBootstrapProject = compiled_bootstrap_project();
        mConsole.install_sink();
        register_builtin_commands(mRegistry);
        mDispatcher = std::make_unique<command_dispatcher>(*this, mRegistry, mUndo);
        // An entry's maker as the History panel names it, told while the client is connected: an agent is a client of
        // the TCP or stdio transport, as the status bar counts them.
        mUndo.set_source_resolver([this](u32 clientId) {
            if (clientId == 0) {
                return undo_source::EDITOR;
            }
            const protocol_server *protocol = server();
            const client_state *client = protocol != nullptr ? protocol->client(clientId) : nullptr;
            const bool agent = client != nullptr &&
              (client->kind == transport_kind::TCP || client->kind == transport_kind::STDIO);
            return agent ? undo_source::AGENT : undo_source::CLIENT;
        });
        mPlay = std::make_unique<play_controller>(*this);
        mPrefabFollow = std::make_unique<prefab_follow>();
        mScreenshots = std::make_unique<screenshot_service>(*this);
        mModuleConsumer = std::make_unique<editor_module_consumer>(mRegistry, mPlay.get());
        mEvents.register_client(0, {});
        mSelectionSubscription = mSelection.on_changed().subscribe([this]() {
            emit_selection_changed();
        });
        bind_engine(engine);
        report_modules_failed_before();
        report_scripts_unavailable_before();
    }

    editor_context::~editor_context() {
        // Frame tasks unregister their sinks and fail their replies while the dispatcher and the broadcaster
        // are still alive.
        mDispatcher->cancel_all(protocol_error_code::CANCELLED, "the editor is shutting down");
        mFrameTasks.clear();
        mScreenshots->cancel_pending();
        mPlay->drop_file_edits();
        mUndo.clear();      // and with it the files: closing the editor ends the history
        mConsole.remove_sink();
    }

    /*---------------------------------------------------------------*/
    // Engine access

    command_dispatcher &editor_context::dispatcher() noexcept {
        return mEditingPrefab ? mEditingPrefab->commands : *mDispatcher;
    }

    undo_stack &editor_context::undo() noexcept {
        return mEditingPrefab ? mEditingPrefab->history : mUndo;
    }

    selection_set &editor_context::selection() noexcept {
        return mEditingPrefab ? mEditingPrefab->selection : mSelection;
    }

    event_broadcaster &editor_context::events() noexcept {
        return mEditingPrefab ? mEditingPrefab->events : mEvents;
    }

    scene_assets &editor_context::assets_of_scene() noexcept {
        return mEditingPrefab ? mEditingPrefab->assets : mSceneAssets;
    }

    editor_camera &editor_context::camera() noexcept {
        return mEditingPrefab ? mEditingPrefab->camera : mCamera;
    }

    core::uuid editor_context::scene_token() const noexcept {
        return mEditingPrefab ? mEditingPrefab->clipboardId : mSceneToken;
    }

    std::shared_ptr<held_objects> &editor_context::object_transfer() noexcept {
        return mEditingPrefab ? mEditingPrefab->transfer : mObjectTransfer;
    }

    u64 editor_context::revision() const noexcept {
        return mEditingPrefab ? mEditingPrefab->revision : mRevision;
    }

    bool editor_context::scene_dirty() const noexcept {
        return mEditingPrefab ? mEditingPrefab->dirty : mSceneDirty;
    }

    const std::shared_ptr<const scene::scene_text> &editor_context::kept_scene_text() const noexcept {
        return mEditingPrefab ? mEditingPrefab->text : mSceneText;
    }

    editor_context::view_mode editor_context::current_view_mode() const noexcept {
        return mEditingPrefab ? mEditingPrefab->mode : mViewMode;
    }

    editor_context::debug_draw_flags &editor_context::debug_draw() noexcept {
        return mEditingPrefab ? mEditingPrefab->flags : mDebugDraw;
    }

    bool editor_context::is_dragging() const noexcept {
        const auto *front = viewed_prefab();
        return mValueDrag || mUndo.has_transaction(0) || (front && front->history.has_transaction(0));
    }

    void editor_context::set_scene_dirty(bool dirty) noexcept {
        if (mEditingPrefab) {
            mEditingPrefab->dirty = dirty;
            return;
        }
        mSceneDirty = dirty;
        discard_edit_queries();
        if (dirty) {
            ++mSceneEdits;
        }
    }

    scene::scene &editor_context::scene() noexcept {
        if (mEditingPrefab) {
            return mEditingPrefab->scene;
        }
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene without a scene manager");
        return mEngine->context().scenes->active();
    }

    const scene::scene &editor_context::scene() const noexcept {
        if (mEditingPrefab) {
            return mEditingPrefab->scene;
        }
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene without a scene manager");
        return mEngine->context().scenes->active();
    }

    scene::scene_manager &editor_context::scene_manager() noexcept {
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene_manager without a scene manager");
        return *mEngine->context().scenes;
    }

    ecs::world &editor_context::world() noexcept {
        if (mEditingPrefab) {
            return mEditingPrefab->world;
        }
        CONJURE_ASSERT(mEngine->context().world != nullptr, "editor_context::world without a world");
        return *mEngine->context().world;
    }

    const ecs::component_registry &editor_context::components() const noexcept {
        CONJURE_ASSERT(mEngine->context().components != nullptr, "editor_context::components without a registry");
        return *mEngine->context().components;
    }

    core::vfs::file_system &editor_context::filesystem() noexcept {
        CONJURE_ASSERT(mEngine->context().filesystem != nullptr, "editor_context::filesystem without a mount table");
        return *mEngine->context().filesystem;
    }

    assets::asset_manager *editor_context::assets() noexcept {
        return mEngine->context().assets;
    }

    assets::asset_database *editor_context::asset_database() noexcept {
        return mEngine->context().assetDatabase;
    }

    platform::input *editor_context::input() noexcept {
        return mEngine->context().input;
    }

    renderer::renderer *editor_context::renderer() noexcept {
        return mEngine->context().renderer;
    }

    physics::physics_world *editor_context::physics() noexcept {
        return mEngine->context().physics;
    }

    void editor_context::discard_edit_queries() noexcept {
        mEditQueries.reset();
    }

    core::result<const physics::physics_world *> editor_context::query_physics() {
        const physics::physics_world *simulation = physics();
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        if (simulation != nullptr && mPlay->is_editing()) {
            std::optional<physics::physics_layer_table> fromDisk = {};
            if (project() != nullptr) {
                CONJURE_TRY_ASSIGN(fromDisk, edit_query_layers(*project()));
            }
            const auto &layers = fromDisk ? *fromDisk : simulation->layers();
            if (!mEditQueries) {
                mEditQueries = std::make_unique<edit_queries>();
                mEditQueries->manager = assets();
                if (assets() != nullptr) {
                    // A mesh can arrive, change, or disappear without an edit to the collider.
                    mEditQueries->changes = assets()->subscribe([this](const assets::asset_event &event) {
                        if (event.type == assets::asset_type_traits<physics::collision_mesh_asset>::id()) {
                            mEditQueries->snapshot.reset();
                        }
                    });
                }
            }
            auto &queries = *mEditQueries;
            if (!queries.snapshot || queries.structure != scene().structure_version()
              || queries.snapshot->layers() != layers) {
                queries.snapshot.reset();
                CONJURE_TRY_ASSIGN(queries.snapshot, simulation->query_snapshot(layers));
                queries.structure = scene().structure_version();
            }
            return queries.snapshot.get();
        }
#endif
        return simulation;
    }

    scripting::script_runtime *editor_context::scripting() noexcept {
        return mEngine->context().scripting;
    }

    bool editor_context::safe_mode() const noexcept {
        const engine::engine_config *config = mEngine->context().config;
        return config != nullptr && !config->runsProjectCode;
    }

    bool editor_context::can_run_scripts() noexcept {
        if (safe_mode()) {
            return false;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const scripting::script_runtime *runtime = scripting();
        if (runtime == nullptr || runtime->status() != scripting::script_host_status::READY) {
            return false;
        }
        // A null host nobody asked for stands in for the missing .NET (scripting_subsystem::startup).
        const engine::engine_config *config = mEngine->context().config;
        return runtime->backend() == scripting::script_backend::DOTNET
          || (config != nullptr && config->scripting.useNullHost);
#else
        return false;
#endif
    }

    modules::module_manager *editor_context::modules() noexcept {
        return mEngine->context().modules;
    }

    u64 editor_context::frame_index() const noexcept {
        return mEngine->time().frameIndex;
    }

    undo_push editor_context::push_undo_step(undo_entry entry) {
        const std::string label = entry.label;
        const usize commands = entry.undo.size();
        const undo_push pushed = undo().push(std::move(entry));
        tell_undo_push(pushed, label, commands);
        return pushed;
    }

    core::result<void> editor_context::end_transaction(u32 clientId) {
        const undo_entry *open = undo().transaction_of(clientId);
        const std::string label = open != nullptr ? open->label : std::string();
        const usize commands = open != nullptr ? open->undo.size() : 0;
        CONJURE_TRY_ASSIGN(const undo_push pushed, undo().end_transaction(clientId));
        tell_undo_push(pushed, label, commands);
        return core::result<void>::success();
    }

    void editor_context::tell_undo_push(undo_push pushed, std::string_view label, usize commands) {
        if (pushed != undo_push::SPLIT && pushed != undo_push::TOO_LARGE) {
            return;
        }
        // The step's first commands go after everything older, so the history holds the end of it.
        const usize lost = commands - std::min(commands, undo().size());
        std::string message = "";
        if (lost == commands) {
            message = std::format("{}: too large for the undo history, so it cannot be undone.", label);
        } else {
            message = std::format(
              "{}: too large for one undo step, so it was recorded as one step per command.", label
            );
        }
        if (lost != 0 && lost != commands) {
            message += std::format(
              " The first {} of {} no longer {} and cannot be undone.", lost, commands, lost == 1 ? "fits" : "fit"
            );
        }
        if (pushed == undo_push::TOO_LARGE) {
            message += " The undo history starts again from there; the steps before it can no longer be undone.";
        }
        CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
        events().emit(
          editor_event::WARNING,
          core::json::object({{"code", "UNDO_STEP_SPLIT"}, {"message", std::string_view(message)}})
        );
        if (pushed == undo_push::TOO_LARGE) {
            events().emit(
              editor_event::WARNING,
              core::json::object({{"code", "UNDO_HISTORY_RESET"}, {"message", std::string_view(message)}})
            );
        }
    }

    void editor_context::start_new_history(
      std::string_view command,
      std::string_view label,
      std::string_view reason
    ) {
        undo().start_new();
        if (!mEditingPrefab) {
            mPlay->drop_file_edits();
        }
        const std::string message = std::format(
          "{}: not recorded for undo. {} The undo history starts again from empty.", label, reason
        );
        CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
        mEvents.emit(
          editor_event::WARNING,
          core::json::object({
            {"code", "UNDO_HISTORY_RESET"}, {"message", std::string_view(message)}, {"cmd", command},
          })
        );
    }

    void editor_context::rebind(engine::application &engine) {
        discard_edit_queries();
        mPrefabViews.clear();
        mEngine = &engine;
        mPlay->drop_file_edits();
        mUndo.clear();
        mSelection.clear();
        mSceneOpen = false;
        mScenePath.clear();
        mSceneText = nullptr;
        mSceneDirty = false;
        mStepFiles.clear();
        mSavedScene.reset();
        ++mSceneGeneration;
        mSceneToken = core::uuid::generate();
        mCamera.forget_scene();
        mInbound.clear();
        mResponses.clear();
        // Everything parked on the old engine answers CANCELLED now instead of TIMEOUT later; the frame tasks
        // then release their sinks and event clients in their destructors.
        mDispatcher->cancel_all(protocol_error_code::CANCELLED, "the engine restarted (project.open)");
        mFrameTasks.clear();
        cancel_requests_of_the_old_project();
        mUnrecordedPrompt.reset();
        mScriptMovePrompt.reset();
        mScreenshots->cancel_pending();
        mLastScriptConfiguration = "Debug";
        mConsumerInstalled = false;
        // The UI layer that registered a host was the old engine's and is gone with it; the new engine's layer
        // registers its own when it attaches, after this call.
        mUiHost = nullptr;
        mPendingImportQuery.reset();
        mPendingListQuery.reset();
        bind_engine(engine);
    }

    void editor_context::cancel_requests_of_the_old_project() {
        // What waited for the imports was sent to the project that is gone, unlike what came behind a project.open.
        // An editor.quit or project.open that outlives its export still happens.
        constexpr std::string_view REASON = "another project was opened while the request waited";
        std::erase_if(mHeldRequests, [this, REASON](const held_request &held) {
            if (held.reason != hold_reason::IMPORTS) {
                return false;
            }
            mDispatcher->refuse(held.request, protocol_error_code::CANCELLED, REASON);
            return true;
        });
        // Released, but the frame's requests ended with another client's project.open. An export that never ran takes
        // the quit behind it along: that quit was meant for afterwards, and would close the new project.
        std::vector<u32> clientsWithoutExport = {};
        for (const protocol_request &request : mDeferredInbound) {
            if (request.heldSince.has_value() && request.command == "project.export") {
                clientsWithoutExport.push_back(request.clientId);
            }
        }
        std::erase_if(mDeferredInbound, [this, REASON, &clientsWithoutExport](const protocol_request &request) {
            const bool outlivesExport = request.waited && ends_the_project(request.command) &&
              std::find(clientsWithoutExport.begin(), clientsWithoutExport.end(), request.clientId) ==
                clientsWithoutExport.end();
            if (!request.heldSince.has_value() || outlivesExport) {
                return false;
            }
            mDispatcher->refuse(request, protocol_error_code::CANCELLED, REASON);
            return true;
        });
    }

    core::json::document editor_context::selection_payload() const {
        const auto &selected = mEditingPrefab ? mEditingPrefab->selection : mSelection;
        core::json::document guids = core::json::document::array();
        for (const core::uuid &guid : selected.guids()) {
            guids.push_back(guid.to_string());
        }
        core::json::document payload = core::json::object({{"guids", std::move(guids)}});
        if (selected.empty()) {
            payload.set_null("primary");
        } else {
            payload.set("primary", selected.primary().to_string());
        }
        return payload;
    }

    void editor_context::emit_selection_changed() {
        mEvents.emit(editor_event::SELECTION_CHANGED, selection_payload());
    }

    void editor_context::install_module_consumer() {
        modules::module_manager *manager = modules();
        if (manager == nullptr || mConsumerInstalled) {
            return;
        }
        // The engine loaded its modules, the project's plugins among them, before the editor existed. The consumer
        // joins them as they are: unloading them for it would run every entry twice and take the plugins'
        // components off the entities of the startup scene (code sweep F073).
        const core::result<void> joined = manager->add_late_consumer(*mModuleConsumer);
        mConsumerInstalled = true;
        if (!joined.has_value()) {
            // The manager has logged each refused module as an ERROR; such a module stays loaded without its
            // editor records.
            CONJURE_LOG_WARN(LOG_EDITOR, "module consumer: {}", joined.get_error().message());
        }
    }

    /*---------------------------------------------------------------*/
    // Project trust

    core::result<void> editor_context::offer_project_rename(std::shared_ptr<const project_rename> request) {
        if (!mTrustPromptEnabled || !request || mHost == nullptr || mHost->has_pending_project_open() ||
            mTrustPrompt.has_value() || !play().is_editing()) {
            return core::make_error(core::error_code::INVALID_STATE, "Finish the current action before opening.");
        }
        mTrustPrompt = request->source;
        mRenamePrompt = std::move(request);
        return core::status::success();
    }

    bool editor_context::raise_trust_prompt(const std::filesystem::path &projectRoot) {
        if (!mTrustPromptEnabled || projectRoot.empty() || mRenamePrompt) {
            return false;
        }
        // The question names what an answer records: the resolved folder, not the spelling somebody typed (a
        // path relative to the working directory, the name of a link). Through char8_t, as the key is UTF-8.
        const core::result<std::string> key = project_trust::project_key(projectRoot);
        if (key.has_value()) {
            mTrustPrompt = std::filesystem::path(std::u8string(key.value().begin(), key.value().end()));
            // The answer covers the folder. Keep an explicitly selected leaf for the subsequent open.
            const auto kind = core::vfs::native_kind_of(projectRoot);
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::REGULAR_FILE) {
                *mTrustPrompt /= projectRoot.filename();
            }
        } else {
            mTrustPrompt = projectRoot;
        }
        return true;
    }

    void editor_context::close_trust_prompt_for(const std::filesystem::path &projectRoot) {
        if (!mTrustPrompt.has_value()) {
            return;
        }
        const core::result<std::string> asked = project_trust::project_key(*mTrustPrompt);
        const core::result<std::string> answered = project_trust::project_key(projectRoot);
        if (asked.has_value() && answered.has_value() && asked.value() == answered.value()) {
            dismiss_trust_prompt();
        }
    }

    /*---------------------------------------------------------------*/
    // Changes too large to undo

    bool editor_context::raise_unrecorded_prompt(unrecorded_request asked) {
        if (!mUnrecordedPromptEnabled || mUnrecordedPrompt.has_value()) {
            return false;
        }
        asked.sceneEdits = mSceneEdits;
        if (!asked.request.heldSince.has_value()) {
            asked.request.heldSince = moment();
        }
        mUnrecordedPrompt = std::move(asked);
        return true;
    }

    std::optional<protocol_request> editor_context::take_unrecorded_prompt() {
        if (!mUnrecordedPrompt.has_value()) {
            return std::nullopt;
        }
        protocol_request request = std::move(mUnrecordedPrompt->request);
        if (mUnrecordedPrompt->sceneEdits != mSceneEdits) {
            request.changedScene = mSceneGeneration;
        }
        mUnrecordedPrompt.reset();
        request.allowUnrecorded = true;
        return request;
    }

    /*---------------------------------------------------------------*/
    // Scripts outside the assets folder

    void editor_context::look_for_old_scripts() {
        mScriptMovePrompt.reset();
        if (!mProject.has_value() || asset_database() == nullptr) {
            return;
        }
        const core::result<std::string> assetsFolder =
          engine::script_assets_folder(mProject->root_directory(), mProject->description().assetsRoot);
        if (!assetsFolder.has_value()) {
            return;
        }
        const script_move_folders folders = {
          .root = mProject->root_directory(),
          .assets = mProject->assets_directory().lexically_normal(),
          .assetsFolder = assetsFolder.value(),
        };
        const std::string note = linked_scripts_note(folders);
        if (!note.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", note);
        }
        core::result<std::optional<script_move_offer>> found = find_script_move(folders);
        // What the question, or the line that stands for it, is about is not told twice, nor what the note is about.
        std::vector<std::filesystem::path> strays = engine::find_stray_scripts(folders.root, folders.assets);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (mScripts != nullptr) {
            mScripts->strays_told(strays);
        }
#endif
        const bool isOldFolderTold = !note.empty() ||
          (found.has_value() && found.value().has_value() && found.value()->scripts != 0);
        std::erase_if(strays, [&folders, isOldFolderTold](const std::filesystem::path &file) {
            return isOldFolderTold && file.parent_path() != folders.root;
        });
        if (!strays.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", engine::stray_scripts_message(strays, folders.assetsFolder));
        }
        if (!found.has_value()) {
            // The question would be about a part of what is there.
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", found.get_error().message());
            return;
        }
        std::optional<script_move_offer> offer = std::move(found).value();
        if (!offer.has_value()) {
            return;
        }
        if (mScriptMovePromptEnabled) {
            mScriptMovePrompt = std::make_unique<script_move_offer>(std::move(*offer));
            return;
        }
        CONJURE_LOG_WARN(
          LOG_EDITOR,
          "{} Conjure only uses {} folder. Open the project in the editor to move {}, or send project.move_scripts.",
          script_move_summary(*offer),
          offer->scripts == 0 ? "a Game.csproj in the project" : "scripts in the assets",
          offer->files.size() == 1 ? "it" : "them"
        );
    }

    void editor_context::dismiss_script_move_prompt() noexcept {
        mScriptMovePrompt.reset();
    }

    /*---------------------------------------------------------------*/
    // Project and scene state

    engine::project *editor_context::project() noexcept {
        return mProject.has_value() ? &*mProject : nullptr;
    }

    const engine::project *editor_context::project() const noexcept {
        return mProject.has_value() ? &*mProject : nullptr;
    }

    scene_moment editor_context::moment() const noexcept {
        return {.generation = mSceneGeneration, .playStateChanges = mPlay->state_changes()};
    }

    bool editor_context::is_own_change(const protocol_request &request, const scene_moment &before) const noexcept {
        if (moment() == before) {
            return false;
        }
        const bool wasMeantForIt = !request.heldSince.has_value() || *request.heldSince == before;
        return wasMeantForIt || request.command == "scene.open" || request.command == "scene.new";
    }

    void editor_context::set_scene_settings(core::json::document settings) {
        constexpr auto key = engine::detail::SCENE_GRAVITY;
        const bool previous = mKeepScriptGravity;
        mKeepScriptGravity = settings.root()[key] == scene().settings().root()[key];
        scene().set_settings(std::move(settings));
        mKeepScriptGravity = previous;
    }

    void editor_context::refresh_scene_gravity() {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        if (auto *world = physics(); world != nullptr) {
            const auto gravity = mProject ? mProject->description().physics.gravity : world->settings().gravity;
            engine::detail::apply_scene_gravity(*world, scene().settings(), gravity);
        }
#endif
    }

    void editor_context::set_scene_state(bool open, std::string path) {
        discard_edit_queries();
        mSceneOpen = open;
        mScenePath = std::move(path);
        mSceneDirty = false;
        mStepFiles.clear();
        mSavedScene.reset();
        ++mSceneGeneration;
        mSceneToken = core::uuid::generate();
        mCamera.forget_scene();
        // What the scene manager kept of the file it has just loaded. A new scene has no file: it starts with the
        // empty text of today, so every step in it names the parts of its copies.
        mSceneText = nullptr;
        if (open) {
            const std::vector<scene::loaded_scene_info> loaded = scene_manager().loaded_scenes();
            if (!loaded.empty()) {
                mSceneText = scene_manager().text_of(loaded.front().id);
            }
            if (mSceneText == nullptr) {
                scene::scene_text fresh = {};
                fresh.file.kind = scene::prefab_file_kind::SCENE;
                fresh.file.version = scene::NESTED_FORMAT_VERSION;
                fresh.file.name = std::string(scene().name());
                mSceneText = std::make_shared<const scene::scene_text>(std::move(fresh));
            }
        }
        if (mAutosave) {
            mAutosave->reset_scene(*this);
        }
        mPrefabFollow->forget();
        // The new scene's load batch holds what its file names. What only the edits of the previous one held outlived
        // the collect() of its unloading.
        if (mSceneAssets.clear() && assets() != nullptr) {
            (void) assets()->collect();
        }
    }

    core::result<std::string> editor_context::write_scene(std::shared_ptr<const scene::scene_text> *kept) {
        const auto &document = kept_scene_text();
        if (document == nullptr) {
            // Nothing is kept beside this scene, and its text is the one from before prefabs stayed connected: what
            // write_scene_text writes for such a text too.
            core::json::writer out = {};
            CONJURE_TRY(scene::scene_serializer::save_scene(scene(), out));
            if (kept != nullptr) {
                *kept = nullptr;
            }
            return out.finish();
        }
        // The text names every object, and one a script created in a running game has no guid yet.
        CONJURE_TRY(scene::name_entities(scene()));
        CONJURE_TRY_ASSIGN(
          scene::written_scene written,
          scene::write_scene_text(scene(), *document, scene::published_prefabs(assets()))
        );
        if (kept != nullptr) {
            *kept = std::make_shared<const scene::scene_text>(std::move(written.kept));
        }
        return std::move(written.text);
    }

    void editor_context::release_scene_text_values(std::span<const u16> ids) {
        if (mSceneText == nullptr || mEngine->context().scenes == nullptr) {
            return;
        }
        std::vector<ecs::component_id> components = {};
        components.reserve(ids.size());
        for (const u16 id : ids) {
            components.push_back(ecs::component_id{id});
        }
        std::optional<scene::scene_text> bare =
          scene::without_component_values(*mSceneText, components, scene().world().registry());
        if (bare.has_value()) {
            mSceneText = std::make_shared<const scene::scene_text>(std::move(*bare));
        }
    }

    void editor_context::keep_scene_text(std::shared_ptr<const scene::scene_text> kept) noexcept {
        if (mEditingPrefab) {
            mEditingPrefab->draft.kept = *kept;
            mEditingPrefab->text = std::move(kept);
            return;
        }
        mSceneText = std::move(kept);
    }

    std::string_view editor_context::scene_title() const {
        if (mEditingPrefab) {
            return mEditingPrefab->name;
        }
        if (scene_path().empty()) {
            return scene().name().empty() ? "Untitled" : scene().name();
        }
        std::string_view title = core::vfs::path_utils::filename(scene_path());
        constexpr std::string_view SUFFIX = ".scene.json";
        if (core::str::iends_with(title, SUFFIX)) {
            title.remove_suffix(SUFFIX.size());
        }
        return title;
    }

    void editor_context::set_scene_path(std::string path) {
        mScenePath = std::move(path);
        mSceneDirty = false;
        mStepFiles.clear();
        // A recovered scene that lost its path keeps the name of its original.
        if (mAutosave && !mScenePath.empty()) {
            mAutosave->source_moved(mScenePath);
        }
    }

    bool editor_context::names_asset(std::string_view assetPath, const assets::asset_id &id) {
        const assets::asset_database *database = asset_database();
        if (database == nullptr || assetPath.empty()) {
            return false;
        }
        const std::optional<assets::asset_id> exact = database->find_by_path(assetPath);
        if (exact.has_value() && *exact == id) {
            return true;
        }
        // Another spelling of the same file: the lookup above is exact, the volume may not be. A path that
        // resolves to another record is compared too, because a file reached under two spellings can end up
        // registered under both.
        const std::optional<std::string> registered = database->asset_path_of(id);
        if (!registered.has_value() || !mProject.has_value() || database->is_shadowed(id)) {
            return false;   // of a missing asset whose path another one has, that file is not its own
        }
        const std::optional<std::filesystem::path> named = assets_file_of(*mProject, assetPath);
        const std::optional<std::filesystem::path> owned = assets_file_of(*mProject, *registered);
        if (!named.has_value() || !owned.has_value()) {
            return false;
        }
        // equivalent() fails when either file is missing: a path that names nothing names no asset.
        std::error_code error = {};
        return std::filesystem::equivalent(core::native_path(*named), core::native_path(*owned), error) && !error;
    }

    bool editor_context::is_open_scene(const assets::asset_id &id) {
        return mSceneOpen && names_asset(mScenePath, id);
    }

    std::string editor_context::normalise_scene_path(std::string_view path) {
        const std::string_view trimmed = core::str::trim(path);
        if (trimmed.empty()) {
            return "";
        }
        std::string_view scheme = "assets";
        std::string_view rest = trimmed;
        const usize separator = trimmed.find("://");
        if (separator != std::string_view::npos) {
            scheme = trimmed.substr(0, separator);
            rest = trimmed.substr(separator + 3);
        }
        // The canonical spelling the asset database registers: forward slashes, no empty, "." or resolvable ".."
        // segments. A leading separator still means the mount root ("/scenes/x" is assets://scenes/x), so it is
        // stripped.
        std::string relative = core::vfs::path_utils::normalize(rest);
        while (!relative.empty() && relative.front() == '/') {
            relative.erase(relative.begin());
        }
        const bool leavesMount = relative == ".." || core::str::starts_with(relative, "../") ||
          core::vfs::path_utils::is_absolute(relative);
        if (relative.empty() || leavesMount) {
            return "";
        }
        std::string result = std::format("{}://{}", scheme, relative);
        if (!core::str::iends_with(result, ".scene.json")) {
            if (core::str::iends_with(result, ".json")) {
                result.erase(result.size() - 5);
            }
            result += ".scene.json";
        }
        return result;
    }

    u64 editor_context::bump_revision() {
        return mEditingPrefab ? ++mEditingPrefab->revision : ++mRevision;
    }

    void editor_context::set_dotnet_executable(std::string executable) {
        mDotnetExecutable = std::move(executable);
    }

    void editor_context::set_bootstrap_project(std::filesystem::path project) {
        mBootstrapProject = std::move(project);
    }

    std::filesystem::path editor_context::prebuilt_managed_directory() const {
        if (!mPrebuiltManagedDirectory.empty()) {
            return mPrebuiltManagedDirectory;
        }
        return mEngine->managed_directory();
    }

    void editor_context::set_prebuilt_managed_directory(std::filesystem::path directory) {
        mPrebuiltManagedDirectory = std::move(directory);
    }

    void editor_context::set_last_script_configuration(std::string configuration) {
        mLastScriptConfiguration = std::move(configuration);
    }

    const example_packs &editor_context::examples() const {
        if (!mExamples) {
            mExamples = editor::examples::open(
              engine().engine_directory(), mUserConfigDirectory, editor::examples::system_source()
            );
        }
        return *mExamples;
    }

    example_packs &editor_context::examples() {
        (void) std::as_const(*this).examples();
        return *mExamples;
    }

    void editor_context::set_user_config_directory(std::filesystem::path directory) {
        if (mUserConfigDirectory != directory) {
            mExamples.reset();
        }
        mUserConfigDirectory = std::move(directory);
        mThemes.set_directory(
          mUserConfigDirectory.empty() ? std::filesystem::path() : mUserConfigDirectory / THEME_FOLDER_NAME
        );
        mTicksSinceThemeScan = 0;
        sync_themes();
    }

    void editor_context::set_user_settings(editor_user_settings settings) {
        mUserSettings = std::move(settings);
        apply_undo_limits();
        sync_themes();
    }

    void editor_context::apply_undo_limits() noexcept {
        // A context nobody gave settings has the stack's own limits.
        static_assert(DEFAULT_UNDO_STEPS == undo_stack::DEFAULT_MAX_DEPTH);
        static_assert(u64{DEFAULT_UNDO_SIZE_MIB} * MIB == undo_stack::DEFAULT_SIZE_LIMIT);
        mUndo.set_limits(mUserSettings.undoSteps, u64{mUserSettings.undoSizeMib} * MIB);
    }

    void editor_context::sync_themes() {
        mThemes.request(mUserSettings.activeTheme);
        if (mThemes.revision() == mNotifiedThemeRevision) {
            return;
        }
        mNotifiedThemeRevision = mThemes.revision();
        mEvents.emit(
          editor_event::THEME_CHANGED,
          core::json::object({{"active", std::string_view(mThemes.active().name)}})
        );
        if (mUiHost != nullptr) {
            mUiHost->request_theme_refresh();
        }
    }

    bool editor_context::rescan_themes() {
        mTicksSinceThemeScan = 0;
        const bool changed = mThemes.rescan();
        sync_themes();
        return changed;
    }

    void editor_context::set_viewport_aspect(f32 aspect) noexcept {
        if (!std::isfinite(aspect) || aspect <= 0.0f) {
            return;
        }
        (mEditingPrefab ? mEditingPrefab->aspect : mViewportAspect) = aspect;
    }

    f32 editor_context::viewport_aspect() const noexcept {
        return mEditingPrefab ? mEditingPrefab->aspect : mViewportAspect;
    }

    u32 editor_context::viewport_height() const noexcept {
        return mEditingPrefab ? mEditingPrefab->height : mViewportHeight;
    }

    f32 editor_context::viewport_scale() const noexcept {
        return mEditingPrefab ? mEditingPrefab->scale : mViewportScale;
    }

    void editor_context::set_viewport_height(u32 height, f32 scale) noexcept {
        if (height != 0 && std::isfinite(scale) && scale > 0.0f) {
            (mEditingPrefab ? mEditingPrefab->height : mViewportHeight) = height;
            (mEditingPrefab ? mEditingPrefab->scale : mViewportScale) = scale;
        }
    }

    /*---------------------------------------------------------------*/
    // Frame

    editor_context::editing_work::editing_work(editor_context &context) noexcept :
        mContext(&context) {
        ++mContext->mEditingWork;
    }

    editor_context::editing_work::~editing_work() {
        --mContext->mEditingWork;
    }

    void editor_context::tick() {
        if (mExamples) {
            mExamples->tick();
        }
        const editing_work work(*this);
        const u64 frame = frame_index();
        mConsole.set_frame(frame);
        mEvents.set_frame(frame);

        // 1. Transports. The requests held back behind a project.open come first, so each client's requests keep
        // their order; new ones are polled only while the cap leaves room (poll still accepts and closes clients).
        // A held request of a client that left is dropped, as the server drops the backlog of a closed client. The
        // client of standard input does not leave when its input ends, and no client leaves for a line past the
        // size limit: the server asks here whether anything of it is still held, running or unanswered, and closes
        // it only after that (#356).
        mInbound.clear();
        release_held_requests();
        if (mServer != nullptr) {
            const usize room = mDeferredInbound.size() < mRequestsPerFrame
                                 ? mRequestsPerFrame - mDeferredInbound.size()
                                 : 0;
            const auto holdsWork = [this](u32 clientId) {
                return holds_work_of(clientId);
            };
            mServer->poll(mInbound, room, holdsWork);
            std::vector<u32> closed = {};
            mServer->take_closed(closed);
            for (const u32 clientId : closed) {
                mDispatcher->cancel_client(clientId);
                unregister_response_sink(clientId);
                mLeftClients.push_back(clientId);
                // A script may send its edits, project.export and editor.quit and leave: all of it still happens.
                const auto isDropped = [clientId](const protocol_request &request) {
                    return request.clientId == clientId && !request.waited;
                };
                std::erase_if(mDeferredInbound, isDropped);
                std::erase_if(mHeldRequests, [&isDropped](const held_request &held) {
                    return isDropped(held.request);
                });
            }
        }
        const usize carried = std::min(mDeferredInbound.size(), mRequestsPerFrame);
        mInbound.insert(
          mInbound.begin(),
          std::make_move_iterator(mDeferredInbound.begin()),
          std::make_move_iterator(mDeferredInbound.begin() + static_cast<isize>(carried))
        );
        mDeferredInbound.erase(mDeferredInbound.begin(), mDeferredInbound.begin() + static_cast<isize>(carried));

        // The copies in the open scene follow the prefabs that arrived since the last frame, before a request sees
        // them: all copies at once, after the last reload of a batch.
        mPrefabFollow->tick(*this);
        follow_drafts();

        // 2. Completed asynchronous replies.
        mResponses.clear();
        mDispatcher->resolve_completed(mResponses);
        for (const protocol_response &response : mResponses) {
            deliver_response(response);
        }

        // 3. Inbound requests (the server capped them). Once a project.open is pending, the engine restarts after
        // this frame and rebind() drops the scene, so the rest wait for the new project (code sweep F091), ahead of
        // any still held from an earlier frame. An editor.quit or project.open waits for a running export, and nearly
        // everything for the imports the start put off.
        for (usize index = 0; index < mInbound.size(); ++index) {
            if (mHost != nullptr && mHost->has_pending_project_open()) {
                mDeferredInbound.insert(
                  mDeferredInbound.begin(),
                  std::make_move_iterator(mInbound.begin() + static_cast<isize>(index)),
                  std::make_move_iterator(mInbound.end())
                );
                break;
            }
            if (hold_request(mInbound[index])) {
                continue;
            }
            const scene_moment before = moment();
            mInbound[index].goesFirst = mImports.has_waiting_action();
            std::optional<protocol_response> response = mDispatcher->dispatch(mInbound[index]);
            if (response.has_value()) {
                deliver_response(*response);
            }
            const bool isOpening = mHost != nullptr && mHost->has_pending_project_open();
            if (isOpening || is_own_change(mInbound[index], before)) {
                // Its client's next requests are meant for what it opened or started.
                follow_own_change(mInbound[index].clientId);
            }
        }
        mInbound.clear();
        // What such a client left open is committed only now: a transaction one of its held requests began after it
        // was gone has nobody else to end it.
        std::erase_if(mLeftClients, [this](u32 clientId) {
            if (holds_work_of(clientId)) {
                return false;
            }
            mDispatcher->cancel_client(clientId);
            return true;
        });

        // The imports first: what they bring is there for the scene that asked for it. An action of the person that
        // waits for them comes after the requests that wait as well: run before them, a Play would take a client's
        // edits into the game, and a scene.open would hand them to the other scene.
        mImports.tick(mImports.has_waiting_action() && requests_go_first());
        mSceneAssets.look_again();

        // A headless editor has no Game panel to frame the game's picture, so its window is the game's (#329).
        if (is_headless()) {
            mEngine->set_game_aspect_ratio(game_aspect_ratio(*this));
        }

        // 4, 5. Play, screenshots and the multi-frame tasks.
        mPlay->tick();
        mScreenshots->tick();
        for (usize index = 0; index < mFrameTasks.size();) {
            if (mFrameTasks[index]->tick(*this)) {
                mFrameTasks.erase(mFrameTasks.begin() + static_cast<isize>(index));
                continue;
            }
            ++index;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (mScripts != nullptr) {
            mScripts->tick();
        }
#endif

        // 6. The theme folder watch (04_editor.md 3.15): a cheap listing a few times a second, on this thread.
        ++mTicksSinceThemeScan;
        if (mTicksSinceThemeScan >= THEME_WATCH_INTERVAL_TICKS) {
            (void) rescan_themes();
        }

        if (mAutosave) {
            mAutosave->tick(*this);
        }

        // 7. Events and outbound bytes.
        forward_log_events();
        if (mServer != nullptr) {
            mServer->flush();
        }
    }

    bool editor_context::requests_go_first() const {
        if (mServer != nullptr && mServer->backlog_count() > 0) {
            return true;   // not read yet: any command can be among them
        }
        const bool all = mImports.action_needs_all();
        const auto goesFirst = [this, all](const protocol_request &request) {
            return all || mDispatcher->changes_scene_or_play(request);
        };
        return mDispatcher->has_pending_first() ||
               std::any_of(mDeferredInbound.begin(), mDeferredInbound.end(), goesFirst) ||
               std::any_of(mHeldRequests.begin(), mHeldRequests.end(), [all](const held_request &held) {
                   return held.reason == hold_reason::IMPORTS && (all || held.changesScene);
               });
    }

    bool editor_context::holds_work_of(u32 clientId) const noexcept {
        if (mDispatcher->owes_response(clientId)) {
            return true;
        }
        const auto ofClient = [clientId](const protocol_request &request) {
            return request.clientId == clientId;
        };
        return std::any_of(mDeferredInbound.begin(), mDeferredInbound.end(), ofClient) ||
               std::any_of(mHeldRequests.begin(), mHeldRequests.end(), [&ofClient](const held_request &held) {
                   return ofClient(held.request);
               });
    }

    void editor_context::follow_own_change(u32 clientId) {
        for (std::vector<protocol_request> *requests : {&mInbound, &mDeferredInbound}) {
            for (protocol_request &request : *requests) {
                if (request.clientId == clientId) {
                    request.heldSince.reset();
                }
            }
        }
    }

    bool editor_context::waits_for_export(std::string_view command) const noexcept {
        return export_cancel_flag() != nullptr && ends_the_project(command);
    }

    bool editor_context::cancel_held_export(u32 clientId) {
        const usize dropped = std::erase_if(mHeldRequests, [this, clientId](const held_request &held) {
            if (held.request.clientId != clientId || held.request.command != "project.export" ||
                held.reason != hold_reason::IMPORTS) {
                return false;
            }
            mDispatcher->refuse(held.request, protocol_error_code::CANCELLED, "project.cancel_export stopped it");
            return true;
        });
        return dropped > 0;
    }

    void editor_context::keep_without_client(protocol_request &request) {
        if (request.waited) {
            return;
        }
        request.waited = true;
        if (mServer == nullptr) {
            return;
        }
        // Record now while the server knows the client. Keep the link even if it disconnects before dispatch.
        audit_entry entry = {};
        entry.command = request.command;
        entry.args = request.args.root();
        entry.clientId = request.clientId;
        entry.async = true;
        entry.allowUnrecorded = request.allowUnrecorded;
        request.auditId = mServer->record_command(entry);
    }

    bool editor_context::hold_request(protocol_request &request) {
        // Let dispatch refuse the edit now, before Back could turn it into an edit of the level.
        if (viewed_prefab() && support::blocked_in_prefab(mRegistry, request.command, request.args.root())) {
            return false;
        }
        if (request.command == "project.cancel_export") {
            return false;
        }
        const u32 clientId = request.clientId;
        const auto earlier = std::find_if(
          mHeldRequests.begin(),
          mHeldRequests.end(),
          [clientId](const held_request &held) {
              return held.request.clientId == clientId;
          }
        );
        const bool isEnding = waits_for_export(request.command);
        // Checked now: a client that has left by the time the request runs has no token any more.
        const bool isAllowed = mServer == nullptr || mServer->access_of_client(clientId) == access_level::FULL_CONTROL;
        hold_reason reason = hold_reason::EXPORT;
        if (earlier != mHeldRequests.end()) {
            reason = earlier->reason;
        } else if (!(isEnding && isAllowed)) {
            if (!mImports.running() || runs_during_imports(request.command)) {
                return false;
            }
            // A published Duplicate is already one history step. Keep its Undo and the busy answer for a
            // second Duplicate available to clients too. Never bypass this client's earlier held request.
            if (asset_database()->importing_copies()) {
                if (request.command == "asset.duplicate") {
                    return false;
                }
                if (request.command == "history.undo" && mUndo.can_undo()) {
                    const auto &step = *mUndo.entries()[mUndo.cursor() - 1];
                    if (step.undo.size() == 1 && step.undo.front().name == "asset.duplicate") {
                        return false;
                    }
                }
            }
            reason = hold_reason::IMPORTS;
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "the requests of client {} wait until the assets are imported ({} left)",
              clientId,
              mImports.progress().remaining
            );
        }
        const bool isExport = request.command == "project.export";
        const bool isBehindExport = ends_the_project(request.command) &&
          std::any_of(mHeldRequests.begin(), mHeldRequests.end(), [clientId](const held_request &held) {
              return held.request.clientId == clientId && held.request.command == "project.export";
          });
        const bool outlivesClient = isEnding || (reason == hold_reason::IMPORTS && (isExport || isBehindExport));
        if (outlivesClient && isAllowed && !request.waited) {
            if (isExport) {
                // The game is exported with the edits sent before it, or it would lack them without a word.
                for (held_request &held : mHeldRequests) {
                    if (held.request.clientId == clientId) {
                        keep_without_client(held.request);
                    }
                }
            }
            keep_without_client(request);
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "{} of client {} waits until {}",
              request.command,
              clientId,
              isExport ? "the assets are imported" : "the export has ended"
            );
        }
        if (!request.heldSince.has_value()) {
            request.heldSince = moment();
        }
        const bool changesScene = mDispatcher->changes_scene_or_play(request);
        mHeldRequests.push_back({
          .request = std::move(request),
          .sceneEdits = mSceneEdits,
          .changesScene = changesScene,
          .reason = reason,
        });
        return true;
    }

    void editor_context::release_held_requests() {
        if (mHeldRequests.empty()) {
            return;
        }
        const bool isExporting = export_cancel_flag() != nullptr;
        const bool isImporting = mImports.running();
        const auto waits = [isExporting, isImporting](const held_request &held) {
            return held.reason == hold_reason::EXPORT ? isExporting : isImporting;
        };
        std::vector<protocol_request> released = {};
        for (held_request &held : mHeldRequests) {
            if (waits(held)) {
                continue;
            }
            if (held.sceneEdits != mSceneEdits) {
                held.request.changedScene = mSceneGeneration;
            }
            released.push_back(std::move(held.request));
        }
        std::erase_if(mHeldRequests, [&waits](const held_request &held) {
            return !waits(held);
        });
        mDeferredInbound.insert(
          mDeferredInbound.begin(),
          std::make_move_iterator(released.begin()),
          std::make_move_iterator(released.end())
        );
    }

    void editor_context::register_response_sink(u32 clientId, response_sink sink, u32 issuer) {
        unregister_response_sink(clientId);
        mResponseSinks.push_back({.sink = std::move(sink), .clientId = clientId, .issuer = issuer});
    }

    u32 editor_context::issuer_of(u32 clientId) const noexcept {
        // Each step goes to a client that was there before the file it asked for, so the way ends.
        for (bool moved = true; moved;) {
            moved = false;
            for (const sink_entry &entry : mResponseSinks) {
                if (entry.clientId == clientId && entry.issuer != 0) {
                    clientId = entry.issuer;
                    moved = true;
                    break;
                }
            }
        }
        return clientId;
    }

    void editor_context::unregister_response_sink(u32 clientId) {
        std::erase_if(mResponseSinks, [clientId](const sink_entry &entry) {
            return entry.clientId == clientId;
        });
    }

    void editor_context::note_step_file(
      std::string_view path,
      u64 before,
      u64 after,
      bool takenBack,
      std::span<const std::pair<std::string, std::string>> handed
    ) {
        auto found = std::ranges::find(mStepFiles, path, &step_file::path);
        if (found == mStepFiles.end()) {
            // The first write since the scene was saved: what the file held then is what it held before it.
            step_file noted = {};
            noted.path = std::string(path);
            noted.atSave = before;
            mStepFiles.push_back(std::move(noted));
            found = mStepFiles.end() - 1;
        }
        found->now = after;
        found->takenBack = takenBack;
        found->handed.assign(handed.begin(), handed.end());
    }

    void editor_context::note_scene_saved(std::string_view path, u64 digest, u64 bytes) {
        mSavedScene = saved_scene_file{std::string(path), digest, bytes};
    }

    bool editor_context::saved_by_person(std::string_view path, u64 digest, u64 bytes) const noexcept {
        return mSavedScene.has_value() && mSavedScene->path == path && mSavedScene->digest == digest &&
          mSavedScene->bytes == bytes;
    }

    bool editor_context::is_file_of_today(const assets::asset_id &file, u64 size, u64 writeTime) const {
        const auto known = mFilesOfToday.find(file);
        return known != mFilesOfToday.end() && known->second.size == size && known->second.writeTime == writeTime;
    }

    void editor_context::note_file_of_today(const assets::asset_id &file, u64 size, u64 writeTime) {
        mFilesOfToday.insert_or_assign(file, file_stamp{.size = size, .writeTime = writeTime});
    }

    std::vector<std::string> editor_context::unsaved_file_lines() const {
        // One sentence of each kind: it names the first part, and says how many more there are.
        const std::pair<std::string, std::string> *twice = nullptr;
        const std::pair<std::string, std::string> *back = nullptr;
        usize twiceCount = 0;
        usize backCount = 0;
        for (const step_file &file : mStepFiles) {
            if (file.now == file.atSave || file.handed.empty()) {
                continue;
            }
            if (file.takenBack) {
                back = back != nullptr ? back : &file.handed.front();
                backCount += file.handed.size();
            } else {
                twice = twice != nullptr ? twice : &file.handed.front();
                twiceCount += file.handed.size();
            }
        }
        std::vector<std::string> lines = {};
        if (twiceCount == 1) {
            lines.push_back(std::format(
              "'{}' is in '{}' now. Without saving, it's there twice.", twice->first, twice->second
            ));
        } else if (twiceCount > 1) {
            lines.push_back(std::format(
              "'{}' and {} more are in '{}' now. Without saving, they're there twice.",
              twice->first, twiceCount - 1, twice->second
            ));
        }
        if (backCount == 1) {
            lines.push_back(std::format(
              "'{}' was taken back by Undo after this scene was saved. Without saving, it's gone from the scene.",
              back->first
            ));
        } else if (backCount > 1) {
            lines.push_back(std::format(
              "'{}' and {} more were taken back by Undo after this scene was saved. Without saving, they're gone "
              "from the scene.",
              back->first, backCount - 1
            ));
        }
        return lines;
    }

    void editor_context::release_engine_work() {
        mEndListening.emit();
        // By index: a task's release may complete a reply, and nothing it does adds or removes tasks.
        for (usize index = 0; index < mFrameTasks.size(); ++index) {
            mFrameTasks[index]->release_engine(*this);
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (scripting::script_runtime *runtime = scripting(); runtime != nullptr) {
            runtime->on_component_values_dropped = {};
        }
#endif
        discard_edit_queries();
        mSceneAssetsSubscription.release();
        mGravitySubscription.release();
        mPrefabViews.clear();
        mPrefabFollow->attach(nullptr);
        // The kept text holds the prefabs the scene was joined with, whose parts are the engine's to destroy.
        mSceneText = nullptr;
        mSceneAssets.attach(nullptr, nullptr);
        mImports.attach(nullptr, nullptr);
    }

    void editor_context::add_frame_task(std::unique_ptr<frame_task> task) {
        if (task != nullptr) {
            mFrameTasks.push_back(std::move(task));
        }
    }

    void editor_context::deliver_response(const protocol_response &response) {
        for (const sink_entry &entry : mResponseSinks) {
            if (entry.clientId == response.clientId) {
                entry.sink(response);
                return;
            }
        }
        if (mServer != nullptr) {
            mServer->send(response);
        }
    }

    core::json::document editor_context::describe_state() const {
        core::json::document state = core::json::document::object();
        if (mProject.has_value()) {
            state.set(
              "project",
              core::json::object({
                {"name", std::string_view(mProject->description().name)},
                {"path", project_text(mProject->root_directory())},
                {"projectFile", project_text(mProject->file_path())},
              })
            );
        } else {
            state.set_null("project");
        }
        state.set(
          "scene",
          core::json::object({{"open", mSceneOpen}, {"path", std::string_view(mScenePath)}, {"dirty", mSceneDirty}})
        );
        if (const auto *front = viewed_prefab()) {
            state.set("document", front->token);
            state.set("prefab", front->describe());
        }
        state.set("playState", to_string(mPlay->state()));
        state.set("revision", mRevision);
        core::json::document guids = core::json::document::array();
        for (const core::uuid &guid : mSelection.guids()) {
            guids.push_back(guid.to_string());
        }
        state.set("selection", guids);
        state.set("headless", is_headless());
        state.set("offscreen", offscreen());
        state.set("safeMode", safe_mode());
        state.set("port", mServer == nullptr ? u32{0} : u32{mServer->bound_port()});
        // Every connection, in-process loopback clients included, and the agents among them (the status bar's count).
        state.set("clients", mServer == nullptr ? usize{0} : mServer->client_count());
        state.set("agents", mServer == nullptr ? usize{0} : mServer->agent_count());
        state.set("frame", frame_index());
        if (mTrustPrompt.has_value()) {
            state.set("trustPrompt", project_text(*mTrustPrompt));
        } else {
            state.set_null("trustPrompt");
        }
        return state;
    }

    /*---------------------------------------------------------------*/
    // Internals

    void editor_context::bind_engine(engine::application &engine) {
        const engine::engine_context &context = engine.context();
        mImports.attach(context.assetDatabase, context.jobs);
        mSceneAssets.attach(context.assets, context.assetDatabase);
        mPrefabFollow->attach(context.assets);
        // The open scene's text shares the prefab versions it was joined with. When a module's code is about to
        // close, it lets go of the values that code made, as the asset manager's own payloads do. The listener of
        // an engine this context left answers that it no longer listens.
        mReleaseTarget = std::make_shared<editor_context *>(this);
        if (context.assets != nullptr) {
            context.assets->add_component_release_listener(
              [target = std::weak_ptr<editor_context *>(mReleaseTarget)](
                std::span<const u16> ids, assets::component_release_reason
              ) {
                  const std::shared_ptr<editor_context *> self = target.lock();
                  if (self == nullptr) {
                      return false;
                  }
                  (*self)->release_scene_text_values(ids);
                  return true;
              }
            );
        }
        if (context.scenes != nullptr) {
            mSceneAssetsSubscription = context.scenes->active().on_assets_bound().subscribe(
              [this](std::span<const assets::asset_id> ids) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                  // A command that starts or stops play or reloads the scripts runs the game's code.
                  const scripting::script_runtime *runtime = scripting();
                  if (runtime != nullptr && runtime->runs_game_code()) {
                      return;
                  }
#endif
                  if (mPlay->is_editing() || mEditingWork > 0) {
                      mSceneAssets.hold(ids);
                  }
              }
            );
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (context.scripting != nullptr) {
            // The file still has what the struct lost, until somebody saves over it: closing the scene asks.
            context.scripting->on_component_values_dropped = core::delegate<void()>::bind([this]() {
                mUndo.forget_save_point();
                if (!mPlay->is_editing()) {
                    mPlay->dirty_after_stop();
                } else if (mSceneOpen) {
                    set_scene_dirty(true);
                }
            });
        }
#endif
        mFilesOfToday.clear();
        if (context.project != nullptr) {
            mProject = *context.project;
            // An absent key and a null one both mean engine defaults: from_value gives a null document for either.
            mOpenedRenderDefaults =
              core::json::document::from_value(mProject->description().renderingSection.root()["defaults"]);
            // The project the window asked about is open now: the question is settled.
            close_trust_prompt_for(mProject->root_directory());
        } else {
            mProject.reset();
            mOpenedRenderDefaults = core::json::document{};
        }
        if (context.scenes != nullptr && context.physics != nullptr) {
            mGravitySubscription = scene().on_settings_changed().subscribe([this]() {
                if (!mKeepScriptGravity) {
                    refresh_scene_gravity();
                }
            });
            refresh_scene_gravity();
        }
        if (mProject.has_value()) {
            const auto prepared = prepare_script_props(mProject->root_directory(), engine.managed_directory());
            if (!prepared.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "Could not update .conjure/scripts/Conjure.props. Your code editor may not find Conjure's DLLs. {}",
                  prepared.get_error().message()
                );
            }
        }
        // The old one goes first: made while it lives, a new store of the same project would find its folder in use.
        mUndoPayloads.reset();
        mUndoPayloads = std::make_unique<undo_payload_store>(
          mProject.has_value() ? mProject->root_directory() : std::filesystem::path()
        );
        // A startup scene the engine loaded counts as the open scene. It is the active scene, the first loaded one
        // (F438, as Scene.ActivePath): a scene loaded additively during startup must not become the save target.
        if (context.scenes != nullptr) {
            const std::vector<scene::loaded_scene_info> loaded = context.scenes->loaded_scenes();
            if (!loaded.empty()) {
                const scene::loaded_scene_info &active = loaded.front();
                std::string path = active.path;
                if (path.empty() && context.assetDatabase != nullptr) {
                    const std::optional<std::string> assetPath = context.assetDatabase->asset_path_of(active.asset);
                    path = assetPath.value_or("");
                }
                mSceneOpen = true;
                mScenePath = std::move(path);
                mSceneDirty = false;
                mStepFiles.clear();
                mSavedScene.reset();
                ++mSceneGeneration;
                mSceneToken = core::uuid::generate();
                mCamera.forget_scene();
                // What its text keeps beside the entities. A scene the engine loaded from its asset kept none, so
                // its file is read once more for that.
                mSceneText = context.scenes->text_of(active.id);
                core::vfs::file_system *files = context.filesystem;
                if (mSceneText == nullptr && !mScenePath.empty() && files != nullptr && files->exists(mScenePath)) {
                    core::result<scene::scene_text> kept = context.scenes->read_text(*files, mScenePath);
                    if (kept.has_value()) {
                        mSceneText = std::make_shared<const scene::scene_text>(std::move(kept).value());
                    } else {
                        CONJURE_LOG_WARN(
                          LOG_EDITOR,
                          "Could not read '{}' again for what it says beyond its entities. {}",
                          mScenePath,
                          kept.get_error().message()
                        );
                    }
                }
                // A scene from before prefabs stayed connected stands here as the engine loaded it: as written,
                // while every step of the editor names the parts of a copy. It is opened once more the way
                // scene.open does it, tied to the prefabs of its copies, so that it works and is saved as a scene
                // of today. One whose prefab is missing stays an older scene, as it does after scene.open.
                const bool older =
                  mSceneText != nullptr && mSceneText->file.version < scene::NESTED_FORMAT_VERSION;
                if (older && loaded.size() == 1 && files != nullptr && files->exists(mScenePath)) {
                    const core::result<scene::scene_id> tied = context.scenes->load_file(
                      *files,
                      mScenePath,
                      scene::load_mode::REPLACE,
                      scene::older_scenes::TIED
                    );
                    if (tied.has_value()) {
                        mSceneText = context.scenes->text_of(tied.value());
                    } else {
                        CONJURE_LOG_WARN(
                          LOG_EDITOR,
                          "Couldn't bring '{}' to today's format, so it stays an older scene. Open it again from "
                          "the Assets panel. {}",
                          mScenePath,
                          tied.get_error().message()
                        );
                    }
                }
            }
        }
        install_module_consumer();
        mPlay->apply_engine_mode();
        mScreenshots->set_backend(screenshot_service::create_renderer_backend(*this));
        mLastLogSeq = mConsole.last_seq();
    }

    void editor_context::report_modules_failed_before() {
        const modules::module_manager *manager = modules();
        if (manager == nullptr) {
            return;
        }
        const modules::module_registry &registry = manager->registry();
        for (const modules::module_id id : registry.all()) {
            if (registry.state(id) == modules::module_state::FAILED) {
                // In the module manager's own words, which the log file and the terminal already hold.
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "module '{}' failed to load: {}",
                  registry.manifest(id).name,
                  registry.last_error(id).message()
                );
            }
        }
    }

    void editor_context::report_scripts_unavailable_before() {
        // Without a project there is no script to miss, and the engine that opens one later says it itself. In Safe
        // Mode no script was asked to run.
        if (project() != nullptr && scripting() != nullptr && !safe_mode() && !can_run_scripts()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "scripts can't run: the .NET runtime is missing or did not start");
        }
    }

    void editor_context::forward_log_events() {
        const u64 last = mConsole.last_seq();
        if (last == mLastLogSeq) {
            return;
        }
        console_query query = {};
        query.sinceSeq = mLastLogSeq;
        query.limit = LOG_EVENTS_PER_FRAME;
        const std::vector<console_record> records = mConsole.read(query);
        for (const console_record &record : records) {
            mEvents.emit_log(
              record.level,
              core::json::object({
                {"seq", record.seq},
                {"frame", record.frame},
                {"timeMs", console_time_ms(record)},
                {"level", core::to_string(record.level)},
                {"category", std::string_view(record.category)},
                {"message", std::string_view(record.text)},
              })
            );
            mLastLogSeq = record.seq;
        }
        if (records.size() < LOG_EVENTS_PER_FRAME) {
            mLastLogSeq = last;
        }
    }

    /*---------------------------------------------------------------*/
    // Shading modes

    std::string_view to_string(editor_context::shading_mode mode) noexcept {
        if (mode == editor_context::shading_mode::AMBIENT_OCCLUSION) {
            return "ambient_occlusion";
        }
        return "lit";
    }

    std::optional<editor_context::shading_mode> parse_shading_mode(std::string_view text) noexcept {
        if (text == "lit") {
            return editor_context::shading_mode::LIT;
        }
        if (text == "ambient_occlusion") {
            return editor_context::shading_mode::AMBIENT_OCCLUSION;
        }
        return std::nullopt;
    }
}
