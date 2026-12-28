#include "engine/subsystems/modules_subsystem.h"

#include "engine/builtin_modules.h"
#include "engine/module_consumers/assets_module_consumer.h"
#include "engine/module_consumers/ecs_module_consumer.h"
#include "engine/module_consumers/scripting_module_consumer.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manifest.h"

#include <algorithm>
#include <format>
#include <functional>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// The module_manager_desc::isInsideFrame hook: module loading is refused while a frame of the application
    /// that owns the manager runs (R19). 'user' is that application, so each engine of a process answers for
    /// itself (code sweep F632).
    /// </summary>
    [[nodiscard]] bool is_inside_frame(void *user) {
        const application *owner = static_cast<const application *>(user);
        return owner != nullptr && owner->is_inside_frame();
    }

    /// <summary>
    /// Registers the modules below 'directory' and returns how many were added. Each manifest that was rejected
    /// gets a WARN line of its own; the good modules beside it are registered and counted (code sweep F336). A
    /// directory that is not there holds no modules, which is no fault: a project need not have one.
    /// </summary>
    [[nodiscard]] u32 discover_modules(modules::module_manager &manager, const std::filesystem::path &directory) {
        const core::result<modules::discover_report> found = manager.discover(directory);
        if (!found.has_value()) {
            return 0;
        }
        for (const modules::discover_rejection &rejection : found->rejected) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "modules: '{}' was not added: {}",
              rejection.manifest.generic_string(),
              rejection.reason.to_string()
            );
        }
        return found->added;
    }

    /// <summary>
    /// The ecs consumer's archive-release hook (before-U0 review W1 S3): before a module's binary closes, the scene
    /// and prefab payloads drop the values its code made. The asset manager is read at the call: it outlives this
    /// subsystem, which shuts down first.
    /// </summary>
    [[nodiscard]] std::function<void(std::span<const ecs::component_id>)> modules_subsystem_release_hook(
      engine_services *services,
      assets::component_release_reason reason
    ) {
        return [services, reason](std::span<const ecs::component_id> components) {
            if (services->assetManager == nullptr) {
                return;
            }
            std::vector<u16> ids = {};
            ids.reserve(components.size());
            for (const ecs::component_id component : components) {
                ids.push_back(component.value);
            }
            static_cast<void>(services->assetManager->release_component_values(ids, reason));
        };
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

modules_subsystem::modules_subsystem(engine_services &services) :
    mServices(&services) {}

modules_subsystem::~modules_subsystem() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::string_view modules_subsystem::name() const noexcept {
    return "modules";
}

core::result<void> modules_subsystem::startup(engine_context &context) {
    const engine_config &config = *context.config;
    mRequired.clear();
    mDiscovered = 0;
    mLoaded = 0;

    modules::module_manager_desc desc = {};
    desc.host = host_kind(config);
    // The editor loads copies so module.build can relink a binary Windows keeps locked while loaded (07 D9). The
    // directory is the shared root: the manager copies into a p<pid>-<8 hex>/ folder of its own below it, locked
    // where the file system allows, so editors on one project keep out of each other's copies. The runtime loads
    // in place.
    if (desc.host == modules::module_host_kind::EDITOR && context.project != nullptr) {
        desc.shadowCopyBinaries = true;
        desc.shadowCopyDirectory = context.project->root_directory() / ".conjure" / "module_cache";
    }
    // In Safe Mode the manager refuses every library, whoever asks: the start below, module.load, a reload, or a
    // module that names another one.
    desc.allowSharedLibraries = config.runsProjectCode && (!config.headless || context.project != nullptr);
    desc.isInsideFrame = &is_inside_frame;
    desc.insideFrameUser = context.app;
    mServices->modules = std::make_unique<modules::module_manager>(desc, mServices->events);
    modules::module_manager &manager = *mServices->modules;

    // Consumers in attach order (ecs first so the components exist when assets or scripting look them up).
    mServices->ecsConsumer =
      std::make_unique<ecs_module_consumer>(*mServices->components, *mServices->world, *mServices->scheduler);
    mServices->ecsConsumer->set_archive_release_hook(
      modules_subsystem_release_hook(mServices, assets::component_release_reason::MODULE_CHANGE)
    );
    module_content_indexing indexing = {};
    if (context.project != nullptr) {
        indexing.sources = mServices->moduleSources;   // null in an exported game, whose pack holds the content
        indexing.projectRoot = context.project->root_directory();
        indexing.assetsRoot = context.project->assets_directory();
    }
    mServices->assetsConsumer = std::make_unique<assets_module_consumer>(
      mServices->assetManager->types(),
      mServices->importers,
      std::make_shared<module_content_file_system>(),
      std::move(indexing)
    );
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    mServices->scriptingConsumer = std::make_unique<scripting_module_consumer>(mServices->scripting.get());
#else
    mServices->scriptingConsumer = std::make_unique<scripting_module_consumer>();
#endif
    manager.add_consumer(*mServices->ecsConsumer);
    manager.add_consumer(*mServices->assetsConsumer);
    manager.add_consumer(*mServices->scriptingConsumer);

    // modules://<name>/ (R24): one backend whose first path segment is the module name.
    if (mServices->mounts.find_mount("modules") == nullptr) {
        // The consumer owns the backend; the mount table gets a non-owning alias.
        core::vfs::file_system *content = &mServices->assetsConsumer->content();
        std::shared_ptr<core::vfs::file_system> alias(content, [](core::vfs::file_system *) {});
        const core::result<void> mounted = mServices->mounts.mount("modules", std::move(alias));
        mContentMounted = mounted.has_value();
        if (!mContentMounted) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "modules: modules:// could not be mounted: {}",
              mounted.get_error().to_string()
            );
        }
    }

    // Services (R19): modules reach the engine through these two; everything else hangs off engine_context.
    manager.provide_service(context);
    if (context.app != nullptr) {
        manager.provide_service(*context.app);
    }

    // Built-in libraries as manifest-only static modules (R18).
    std::vector<modules::module_id> builtins = {};
    for (const modules::static_module_desc *builtin : builtin_static_modules()) {
        const core::result<modules::module_id> added = manager.add_static_module(*builtin);
        if (!added.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "modules: built-in '{}' not registered: {}",
              builtin->identifier,
              added.get_error().to_string()
            );
            continue;
        }
        builtins.push_back(added.value());
        ++mDiscovered;
    }

    // The project's manifests: the game module and the search paths. Under the runtime-loading gate
    // (docs/CONVENTIONS.md section 9, enforced in Distribution) only those load: native modules come from the
    // export's list, so nothing is discovered in the configured search paths or among the engine plugins.
    const bool discovers = !core::runtime_loading::is_enforced();
    mRequired = config.modules.required;
    if (context.project != nullptr) {
        for (const project_module_entry &entry : context.project->module_manifests()) {
            const core::result<modules::module_id> added = manager.add_manifest(entry.manifestPath);
            if (!added.has_value()) {
                if (entry.required && config.runsProjectCode) {
                    return core::make_error(
                      engine_error::MODULE_LOAD_FAILED,
                      std::format(
                        "required module manifest '{}' was rejected: {}",
                        entry.manifestPath.generic_string(),
                        added.get_error().to_string()
                      )
                    );
                }
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "modules: manifest '{}' rejected: {}",
                  entry.manifestPath.generic_string(),
                  added.get_error().to_string()
                );
                continue;
            }
            ++mDiscovered;
            if (entry.required) {
                const std::string &moduleName = manager.registry().manifest(added.value()).name;
                if (std::find(mRequired.begin(), mRequired.end(), moduleName) == mRequired.end()) {
                    mRequired.push_back(moduleName);
                }
            }
        }
    } else if (discovers) {
        for (const std::filesystem::path &searchPath : config.modules.searchPaths) {
            if (!searchPath.is_absolute()) {
                continue;
            }
            mDiscovered += discover_modules(manager, searchPath);
        }
    }

    // Engine plugins next to the executable.
    if (discovers && config.modules.enginePlugins && !mServices->engineDirectory.empty()) {
        const std::filesystem::path plugins = mServices->engineDirectory / "plugins";
        std::error_code ignored = {};
        if (std::filesystem::is_directory(core::native_path(plugins), ignored)) {
            mDiscovered += discover_modules(manager, plugins);
        }
    }

    // Said only when the gate skipped something there was: a plugins folder beside the executable or search paths.
    if (!discovers) {
        std::error_code ignored = {};
        const bool skipsPlugins = config.modules.enginePlugins && !mServices->engineDirectory.empty()
          && std::filesystem::is_directory(core::native_path(mServices->engineDirectory / "plugins"), ignored);
        const bool skipsSearchPaths = context.project == nullptr && !config.modules.searchPaths.empty();
        if (skipsPlugins || skipsSearchPaths) {
            CONJURE_LOG_INFO(LOG_ENGINE, "modules: no plugin discovery under the runtime-loading gate");
        }
    }

    const modules::module_registry &registry = manager.registry();
    if (config.runsProjectCode) {
        const core::result<void> loaded = manager.load_all();
        if (!loaded.has_value()) {
            CONJURE_LOG_WARN(LOG_ENGINE, "modules: load_all reported: {}", loaded.get_error().to_string());
        }
    } else {
        // Safe Mode: the project's modules stay registered, so what lists them shows them, and none of them is
        // started. That is no failure of theirs, and none the project requires keeps it from opening.
        mRequired.clear();
        for (const modules::module_id id : builtins) {
            const core::result<void> loaded = registry.state(id) == modules::module_state::LOADED
              ? core::result<void>::success() : manager.load(id);
            if (!loaded.has_value()) {
                CONJURE_LOG_WARN(LOG_ENGINE, "modules: {}", loaded.get_error().to_string());
            }
        }
        const usize heldBack = registry.all().size() - builtins.size();
        CONJURE_LOG_INFO(LOG_ENGINE, "modules: Safe Mode holds back {} module(s)", heldBack);
    }
    mLoaded = static_cast<u32>(registry.load_order().size());
    for (const std::string &required : mRequired) {
        const modules::module_id id = registry.find(core::string_id(std::string_view(required)));
        if (!id.is_valid() || registry.state(id) != modules::module_state::LOADED) {
            const std::string reason = id.is_valid() ? registry.last_error(id).to_string() : "not registered";
            return core::make_error(
              engine_error::MODULE_LOAD_FAILED,
              std::format("required module '{}' did not load: {}", required, reason)
            );
        }
    }
    for (const modules::module_id id : registry.all()) {
        if (registry.state(id) == modules::module_state::FAILED) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "modules: optional module '{}' failed to load: {}",
              registry.manifest(id).name,
              registry.last_error(id).to_string()
            );
        }
    }

    context.modules = &manager;
    CONJURE_LOG_INFO(LOG_ENGINE, "modules: {} registered, {} loaded", mDiscovered, mLoaded);
    return core::result<void>::success();
}

void modules_subsystem::shutdown(engine_context &context) {
    context.modules = nullptr;
    if (mServices->modules != nullptr) {
        // Held like application::run_frame holds the module requests (code sweep A14-3): unloading takes the
        // modules' component code out at quiescent points, and a reader opening meanwhile would leave a type
        // with code of a closed binary. The jobs are idle by now, so a refusal means a reader outside them.
        core::result<ecs::registry_redefinition_scope> held =
          core::result<ecs::registry_redefinition_scope>(ecs::registry_redefinition_scope{});
        if (mServices->components != nullptr) {
            held = mServices->components->hold_for_redefinition();
            if (!held.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "modules: unloading without holding the component registry: {}",
                  held.get_error().message()
                );
            }
        }
        // The engine is closing: the payloads still drop the closing binaries' values, but nothing decodes again (a
        // stage the release restarts only waits in the asset queue: no asset update or blocking load runs before the
        // assets subsystem's shutdown drops it).
        if (mServices->ecsConsumer != nullptr) {
            mServices->ecsConsumer->set_archive_release_hook(
              modules_subsystem_release_hook(mServices, assets::component_release_reason::SHUTDOWN)
            );
        }
        mServices->modules->unload_all();
    }
    if (mContentMounted) {
        CONJURE_UNUSED(mServices->mounts.unmount("modules"));
        mContentMounted = false;
    }
    mServices->modules.reset();
    mServices->scriptingConsumer.reset();
    mServices->assetsConsumer.reset();
    mServices->ecsConsumer.reset();
    mRequired.clear();
}

modules::module_host_kind modules_subsystem::host_kind(const engine_config &config) noexcept {
    return config.editor ? modules::module_host_kind::EDITOR : modules::module_host_kind::RUNTIME;
}
