#include "conjure/editor/editor_context.h"

#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/core/assert.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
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

    namespace {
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
        mScreenshots = std::make_unique<screenshot_service>(*this);
        mModuleConsumer = std::make_unique<editor_module_consumer>(mRegistry, mPlay.get());
        mEvents.register_client(0, {});
        mSelectionSubscription = mSelection.on_changed().subscribe([this]() {
            emit_selection_changed();
        });
        bind_engine(engine);
        report_modules_failed_before();
    }

    editor_context::~editor_context() {
        // Frame tasks unregister their sinks and fail their replies while the dispatcher and the broadcaster
        // are still alive.
        mDispatcher->cancel_all(protocol_error_code::CANCELLED, "the editor is shutting down");
        mFrameTasks.clear();
        mScreenshots->cancel_pending();
        mConsole.remove_sink();
    }

    /*---------------------------------------------------------------*/
    // Engine access

    scene::scene &editor_context::scene() noexcept {
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene without a scene manager");
        return mEngine->context().scenes->active();
    }

    const scene::scene &editor_context::scene() const noexcept {
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene without a scene manager");
        return mEngine->context().scenes->active();
    }

    scene::scene_manager &editor_context::scene_manager() noexcept {
        CONJURE_ASSERT(mEngine->context().scenes != nullptr, "editor_context::scene_manager without a scene manager");
        return *mEngine->context().scenes;
    }

    ecs::world &editor_context::world() noexcept {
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

    scripting::script_runtime *editor_context::scripting() noexcept {
        return mEngine->context().scripting;
    }

    modules::module_manager *editor_context::modules() noexcept {
        return mEngine->context().modules;
    }

    u64 editor_context::frame_index() const noexcept {
        return mEngine->time().frameIndex;
    }

    void editor_context::rebind(engine::application &engine) {
        mEngine = &engine;
        mUndo.clear();
        mSelection.clear();
        mSceneOpen = false;
        mScenePath.clear();
        mSceneDirty = false;
        ++mSceneGeneration;
        mInbound.clear();
        mResponses.clear();
        // Everything parked on the old engine answers CANCELLED now instead of TIMEOUT later; the frame tasks
        // then release their sinks and event clients in their destructors.
        mDispatcher->cancel_all(protocol_error_code::CANCELLED, "the engine restarted (project.open)");
        mFrameTasks.clear();
        mScreenshots->cancel_pending();
        mLastScriptConfiguration = "Debug";
        mScriptBuildSucceeded = false;
        mConsumerInstalled = false;
        // The UI layer that registered a host was the old engine's and is gone with it; the new engine's layer
        // registers its own when it attaches, after this call.
        mUiHost = nullptr;
        bind_engine(engine);
    }

    core::json::document editor_context::selection_payload() const {
        core::json::document guids = core::json::document::array();
        for (const core::uuid &guid : mSelection.guids()) {
            guids.push_back(guid.to_string());
        }
        core::json::document payload = core::json::object({{"guids", std::move(guids)}});
        if (mSelection.empty()) {
            payload.set_null("primary");
        } else {
            payload.set("primary", mSelection.primary().to_string());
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

    bool editor_context::raise_trust_prompt(const std::filesystem::path &projectRoot) {
        if (!mTrustPromptEnabled || projectRoot.empty()) {
            return false;
        }
        // The question names what an answer records: the resolved folder, not the spelling somebody typed (a
        // path relative to the working directory, the name of a link). Through char8_t, as the key is UTF-8.
        const core::result<std::string> key = project_trust::project_key(projectRoot);
        if (key.has_value()) {
            mTrustPrompt = std::filesystem::path(std::u8string(key.value().begin(), key.value().end()));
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
            mTrustPrompt.reset();
        }
    }

    /*---------------------------------------------------------------*/
    // Project and scene state

    engine::project *editor_context::project() noexcept {
        return mProject.has_value() ? &*mProject : nullptr;
    }

    const engine::project *editor_context::project() const noexcept {
        return mProject.has_value() ? &*mProject : nullptr;
    }

    void editor_context::set_scene_state(bool open, std::string path) {
        mSceneOpen = open;
        mScenePath = std::move(path);
        mSceneDirty = false;
        ++mSceneGeneration;
        // The new scene's load batch holds what its file names. What only the edits of the previous one held outlived
        // the collect() of its unloading.
        if (mSceneAssets.clear() && assets() != nullptr) {
            (void) assets()->collect();
        }
    }

    void editor_context::set_scene_path(std::string path) {
        mScenePath = std::move(path);
        mSceneDirty = false;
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
        ++mRevision;
        return mRevision;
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
        mScriptBuildSucceeded = true;
    }

    void editor_context::set_user_config_directory(std::filesystem::path directory) {
        mUserConfigDirectory = std::move(directory);
        mThemes.set_directory(
          mUserConfigDirectory.empty() ? std::filesystem::path() : mUserConfigDirectory / THEME_FOLDER_NAME
        );
        mTicksSinceThemeScan = 0;
        sync_themes();
    }

    void editor_context::set_user_settings(editor_user_settings settings) {
        mUserSettings = std::move(settings);
        sync_themes();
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
        mViewportAspect = aspect;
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
        if (!mHeldForExport.empty() && export_cancel_flag() == nullptr) {
            release_held_requests();
        }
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
                // A script may send project.export and editor.quit and leave: the quit (or the open) still happens.
                const auto isDropped = [clientId](const protocol_request &request) {
                    return request.clientId == clientId && !request.waited;
                };
                std::erase_if(mDeferredInbound, isDropped);
                std::erase_if(mHeldForExport, [&isDropped](const held_request &held) {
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

        // 2. Completed asynchronous replies.
        mResponses.clear();
        mDispatcher->resolve_completed(mResponses);
        for (const protocol_response &response : mResponses) {
            deliver_response(response);
        }

        // 3. Inbound requests (the server capped them). Once a project.open is pending, the engine restarts after
        // this frame and rebind() drops the scene, so the rest wait for the new project (code sweep F091), ahead of
        // any still held from an earlier frame. An editor.quit or project.open waits for a running export.
        for (usize index = 0; index < mInbound.size(); ++index) {
            if (mHost != nullptr && mHost->has_pending_project_open()) {
                mDeferredInbound.insert(
                  mDeferredInbound.begin(),
                  std::make_move_iterator(mInbound.begin() + static_cast<isize>(index)),
                  std::make_move_iterator(mInbound.end())
                );
                break;
            }
            if (hold_for_export(mInbound[index])) {
                continue;
            }
            std::optional<protocol_response> response = mDispatcher->dispatch(mInbound[index]);
            if (response.has_value()) {
                deliver_response(*response);
            }
        }
        mInbound.clear();

        mSceneAssets.look_again();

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

        // 6. The theme folder watch (04_editor.md 3.15): a cheap listing a few times a second, on this thread.
        ++mTicksSinceThemeScan;
        if (mTicksSinceThemeScan >= THEME_WATCH_INTERVAL_TICKS) {
            (void) rescan_themes();
        }

        // 7. Events and outbound bytes.
        forward_log_events();
        if (mServer != nullptr) {
            mServer->flush();
        }
    }

    bool editor_context::holds_work_of(u32 clientId) const noexcept {
        if (mDispatcher->owes_response(clientId)) {
            return true;
        }
        const auto ofClient = [clientId](const protocol_request &request) {
            return request.clientId == clientId;
        };
        return std::any_of(mDeferredInbound.begin(), mDeferredInbound.end(), ofClient) ||
               std::any_of(mHeldForExport.begin(), mHeldForExport.end(), [&ofClient](const held_request &held) {
                   return ofClient(held.request);
               });
    }

    bool editor_context::waits_for_export(std::string_view command) const noexcept {
        return export_cancel_flag() != nullptr && (command == "editor.quit" || command == "project.open");
    }

    bool editor_context::hold_for_export(protocol_request &request) {
        if (request.command == "project.cancel_export") {
            return false;
        }
        const u32 clientId = request.clientId;
        const bool isBehind = std::any_of(
          mHeldForExport.begin(),
          mHeldForExport.end(),
          [clientId](const held_request &held) {
              return held.request.clientId == clientId;
          }
        );
        const bool isEnding = waits_for_export(request.command);
        // Checked now: a client that has left by the time the request runs has no token any more.
        const bool isAllowed = mServer == nullptr || mServer->access_of_client(clientId) == access_level::FULL_CONTROL;
        if (!isBehind && !(isEnding && isAllowed)) {
            return false;
        }
        if (isEnding && isAllowed && !request.waited) {
            request.waited = true;
            if (mServer != nullptr) {
                // Recorded now, as accepted, because the audit log knows only the clients that are there. The
                // dispatcher records it no second time, and logs why when it is refused after all.
                audit_entry entry = {};
                entry.command = request.command;
                entry.args = request.args.root();
                entry.clientId = clientId;
                entry.async = true;
                mServer->record_command(entry);
            }
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "{} of client {} waits until the running export has ended",
              request.command,
              clientId
            );
        }
        mHeldForExport.push_back({.request = std::move(request), .sceneEdits = mSceneEdits});
        return true;
    }

    void editor_context::release_held_requests() {
        std::vector<protocol_request> released = {};
        released.reserve(mHeldForExport.size());
        for (held_request &held : mHeldForExport) {
            if (held.sceneEdits != mSceneEdits) {
                held.request.changedScene = mSceneGeneration;
            }
            released.push_back(std::move(held.request));
        }
        mHeldForExport.clear();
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

    void editor_context::release_engine_work() {
        // By index: a task's release may complete a reply, and nothing it does adds or removes tasks.
        for (usize index = 0; index < mFrameTasks.size(); ++index) {
            mFrameTasks[index]->release_engine(*this);
        }
        mSceneAssetsSubscription.release();
        mSceneAssets.attach(nullptr, nullptr);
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
                {"path", mProject->root_directory().generic_string()},
              })
            );
        } else {
            state.set_null("project");
        }
        state.set(
          "scene",
          core::json::object({{"open", mSceneOpen}, {"path", std::string_view(mScenePath)}, {"dirty", mSceneDirty}})
        );
        state.set("playState", to_string(mPlay->state()));
        state.set("revision", mRevision);
        core::json::document guids = core::json::document::array();
        for (const core::uuid &guid : mSelection.guids()) {
            guids.push_back(guid.to_string());
        }
        state.set("selection", guids);
        state.set("headless", is_headless());
        state.set("offscreen", offscreen());
        state.set("port", mServer == nullptr ? u32{0} : u32{mServer->bound_port()});
        // Every connection, in-process loopback clients included, and the agents among them (the status bar's count).
        state.set("clients", mServer == nullptr ? usize{0} : mServer->client_count());
        state.set("agents", mServer == nullptr ? usize{0} : mServer->agent_count());
        state.set("frame", frame_index());
        if (mTrustPrompt.has_value()) {
            state.set("trustPrompt", mTrustPrompt->generic_string());
        } else {
            state.set_null("trustPrompt");
        }
        return state;
    }

    /*---------------------------------------------------------------*/
    // Internals

    void editor_context::bind_engine(engine::application &engine) {
        const engine::engine_context &context = engine.context();
        mSceneAssets.attach(context.assets, context.assetDatabase);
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
                ++mSceneGeneration;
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
