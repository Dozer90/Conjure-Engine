#include "engine/subsystems/assets_subsystem.h"

#include "engine/module_consumers/module_content_file_system.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"

#include "conjure/assets/asset_source.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/text/register.h"

#if !CONJURE_DISTRIBUTION && defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_assets.h"
#endif

#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] core::error database_error(std::string_view what, const core::error &cause) {
        return core::make_error(engine_error::ASSET_DATABASE_FAILED, std::format("{}: {}", what, cause.to_string()));
    }

    /// <summary>
    /// The assets root as a path inside the project file system ("assets" by default). Empty when the root
    /// is not lexically inside the project directory (absolute, or escaping through ".."): the database is
    /// then built over the dedicated assets file system the application mounted as assets://, whose root is
    /// the whole assets directory.
    /// </summary>
    [[nodiscard]] std::string mount_root_of(const project *loaded) {
        if (loaded == nullptr) {
            return "assets";
        }
        const std::filesystem::path relative =
          loaded->assets_directory().lexically_relative(loaded->root_directory().lexically_normal());
        if (relative.empty() || relative.begin()->generic_string() == "..") {
            return "";
        }
        const std::string text = relative.lexically_normal().generic_string();
        return text == "." ? "" : text;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

assets_subsystem::assets_subsystem(engine_services &services) :
    mServices(&services) {}

assets_subsystem::~assets_subsystem() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::string_view assets_subsystem::name() const noexcept {
    return "assets";
}

core::result<void> assets_subsystem::startup(engine_context &context) {
    mImportedThisStartup = 0;

    assets::asset_manager_desc desc = {};
    desc.jobs = &mServices->jobs;
    mServices->assetManager = std::make_unique<assets::asset_manager>(std::move(desc));
    CONJURE_TRY(assets::register_binary_asset_type(mServices->assetManager->types(), &mServices->importers));
    CONJURE_TRY(text::register_asset_types(
      mServices->assetManager->types(),
      mServices->importers,
      &mServices->jobs
    ));

    if (mServices->cooked) {
        // Exported project: the pack is the only source; no database, no importers at work.
        if (mServices->cookedFileSystem == nullptr) {
            return core::make_error(engine_error::ASSET_DATABASE_FAILED, "a cooked project needs its cooked root");
        }
        mServices->packReader = std::make_unique<assets::pack_reader>();
        const core::result<void> opened = mServices->packReader->open(*mServices->cookedFileSystem, PACK_FILE_NAME);
        if (!opened.has_value()) {
            return database_error("opening the content pack", opened.get_error());
        }
        mServices->assetManager->swap_source(std::make_unique<assets::pack_asset_source>(*mServices->packReader));
        CONJURE_LOG_INFO(LOG_ENGINE, "assets: {} cooked asset(s) in the pack", mServices->packReader->toc().size());
    } else {
        if (mServices->projectFileSystem == nullptr) {
            return core::make_error(
              engine_error::ASSET_DATABASE_FAILED,
              "no project file system to build the database over"
            );
        }
        mAssetsMountRoot = mount_root_of(context.project);
        // An assets root inside the project is a directory of the project file system; one outside it (an
        // absolute or parent-relative assets_root) is the dedicated file system start_core() mounted as
        // assets://, so the database and the vfs agree on what "assets://" means. The cache then lives
        // under that root as well (.conjure/cache).
        core::vfs::file_system *databaseFileSystem = mServices->projectFileSystem.get();
        if (mAssetsMountRoot.empty() && context.project != nullptr) {
            if (mServices->assetsFileSystem == nullptr) {
                return core::make_error(
                  engine_error::ASSET_DATABASE_FAILED,
                  "the assets root outside the project is not mounted"
                );
            }
            databaseFileSystem = mServices->assetsFileSystem.get();
        }
        mServices->assetDatabase = std::make_unique<assets::asset_database>(
          *databaseFileSystem,
          mServices->importers,
          mServices->assetManager->types(),
          &mServices->jobs
        );
        const core::result<void> mounted = mServices->assetDatabase->add_mount("assets", mAssetsMountRoot);
        if (!mounted.has_value()) {
            return database_error("mounting the assets root", mounted.get_error());
        }
        // The engine's content: <bin>/engine, an empty tree when the folder is absent. Only a project can name it (its
        // project.json and documents), and an application with none keeps its cache in memory, so it would import
        // the engine's content again at every start for nothing; engine:// stays a file-system mount there.
        if (mServices->engineFileSystem != nullptr && context.project != nullptr) {
            const core::result<void> engineMounted =
              mServices->assetDatabase->add_mount("engine", "", *mServices->engineFileSystem, true);
            if (!engineMounted.has_value()) {
                return database_error("mounting the engine content", engineMounted.get_error());
            }
        }
        // The content folders of the modules, which modules_subsystem adds as it loads them, before the first scan.
        // Always the last mount: a snapshot written before this mount existed still fits the ones ahead of it.
        if (context.project != nullptr) {
            mServices->moduleSources = std::make_shared<module_content_file_system>();
            const core::result<void> modulesMounted = mServices->assetDatabase->add_mount(
              "modules",
              "",
              *mServices->moduleSources,
              false,
              [sources = mServices->moduleSources.get()](std::string_view path) { return sources->access_for(path); }
            );
            if (!modulesMounted.has_value()) {
                return database_error("mounting the module content", modulesMounted.get_error());
            }
        }
        if (!mAssetsMountRoot.empty()) {
            const core::result<void> created = databaseFileSystem->create_directories(mAssetsMountRoot);
            if (!created.has_value()) {
                return database_error("creating the assets root", created.get_error());
            }
        }
        const core::result<void> opened = mServices->assetDatabase->open(CACHE_ROOT, cache_platform());
        if (!opened.has_value()) {
            return database_error("opening the asset cache", opened.get_error());
        }
        mServices->assetManager->swap_source(
          std::make_unique<assets::cache_asset_source>(*mServices->assetDatabase->cache(), *mServices->assetDatabase)
        );

#if !CONJURE_DISTRIBUTION
        // A windowed editor needs the script list even when other asset imports are off. The person can
        // enable automatic compilation or undo a setting later without reopening the project. Take the
        // same baseline before the initial scan in both modes. Headless defaults still do no stat passes.
        const auto &config = *context.config;
        bool watchSources = config.assets.hotReload;
    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        watchSources = watchSources || (config.editor && !config.headless && config.runsProjectCode &&
          config.scripting.enabled && context.project != nullptr);
    #endif
        if (watchSources) {
            mServices->fileWatcher =
              std::make_unique<assets::polling_file_watcher>(*databaseFileSystem, mServices->jobs);
            mServices->fileWatcher->add_root(mAssetsMountRoot);
            mServices->hotReload = std::make_unique<assets::hot_reload_controller>(
              *mServices->assetDatabase,
              *mServices->assetManager,
              *mServices->fileWatcher,
              mServices->jobs
            );
        } else {
            CONJURE_LOG_DEBUG(LOG_ENGINE, "assets: hot reload disabled by configuration");
        }
#endif
        if (mServices->hotReload == nullptr || !context.config->assets.hotReload) {
            mServices->assetManager->set_cache_repair_hook(
              [database = mServices->assetDatabase.get()](const assets::asset_id &id) {
                  return database->request_cache_repair(id);
              }
            );
        }
    }

    context.assets = mServices->assetManager.get();
    context.assetDatabase = mServices->assetDatabase.get();
    return core::result<void>::success();
}

core::result<void> assets_subsystem::post_startup(engine_context &context) {
    if (mServices->assetDatabase == nullptr) {
        return core::result<void>::success();
    }

    // The watcher looks at the folder before the scan does. What is saved or added while the scan and the import
    // run is then a change like any other, found by the first poll (code sweep F314); looking afterwards made
    // such a file part of the starting state, with the version the import never read. The metas the scan and
    // the import write are reported too, and hot reload imports nothing for a meta that describes the import
    // that has just run.
    if (mServices->fileWatcher != nullptr) {
        const core::result<void> baseline = mServices->fileWatcher->snapshot();
        if (!baseline.has_value()) {
            CONJURE_LOG_WARN(LOG_ENGINE, "assets: file watcher baseline failed: {}", baseline.get_error().to_string());
        }
    }

    // Every importer is registered by now (steps 10-15), so the scan sees the full extension table (R33).
    const auto *app = context.app;
    auto *opening = app != nullptr ? app->desc().opening.get() : nullptr;
    if (opening != nullptr) {
        opening->scanning = true;
    }
    core::result<assets::scan_report> scanned = mServices->assetDatabase->scan();
    if (opening != nullptr) {
        opening->scanning = false;
    }
    if (!scanned.has_value()) {
        return database_error("scanning the project sources", scanned.get_error());
    }
    // Duplicate can queue copies later, even after a start with no outstanding imports.
    assets::asset_database &database = *mServices->assetDatabase;
    core::jobs::job_system &jobs = mServices->jobs;
    // The manager drops the hook when it shuts down, before the database goes.
    mServices->assetManager->set_load_hook([&database, &jobs](std::span<const assets::asset_id> ids) {
        const core::result<assets::import_report> imported = database.import_deferred_for(ids, jobs);
        if (!imported.has_value()) {
            CONJURE_LOG_WARN(LOG_ENGINE, "assets: importing before a load: {}", imported.get_error().to_string());
        }
    });
    if (context.config->assets.deferStartupImports) {
        return defer_imports(*context.config);
    }
    core::result<assets::import_report> imported = mServices->assetDatabase->import_stale(mServices->jobs);
    if (!imported.has_value()) {
        return database_error("importing stale sources", imported.get_error());
    }
    mImportedThisStartup = static_cast<u32>(imported.value().changed.size());
    for (const assets::import_failure &failure : imported.value().failures) {
        CONJURE_LOG_WARN(LOG_ENGINE, "assets: '{}' failed to import: {}", failure.assetPath, failure.message);
    }
    for (const std::string &warning : imported.value().warnings) {
        CONJURE_LOG_WARN(LOG_ENGINE, "assets: {}", warning);
    }
    CONJURE_LOG_INFO(
      LOG_ENGINE,
      "assets: {} record(s), {} imported at startup",
      mServices->assetDatabase->record_count(),
      mImportedThisStartup
    );
    return core::result<void>::success();
}

core::result<void> assets_subsystem::defer_imports(const engine_config &config) {
    assets::asset_database &database = *mServices->assetDatabase;
    core::jobs::job_system &jobs = mServices->jobs;
    database.defer_stale_imports();

    // The startup scene and everything it uses, side by side, which its load would import a few at a time.
    std::optional<assets::asset_id> startupScene = std::nullopt;
    if (!config.startupSceneOverride.empty()) {
        startupScene = database.find_by_path(detail::startup_scene_asset_path(config.startupSceneOverride));
    }
    if (startupScene.has_value()) {
        const core::result<assets::import_report> imported = database.import_deferred_closure(*startupScene, jobs);
        if (!imported.has_value()) {
            return database_error("importing the startup scene", imported.get_error());
        }
        mImportedThisStartup = static_cast<u32>(imported.value().changed.size());
    }
    CONJURE_LOG_INFO(
      LOG_ENGINE,
      "assets: {} record(s), {} imported at startup, {} deferred",
      database.record_count(),
      mImportedThisStartup,
      database.deferred_imports().remaining
    );
    return core::result<void>::success();
}

void assets_subsystem::begin_frame(engine_context &context) {
    if (mServices->assetManager == nullptr) {
        return;
    }
    const u64 frameIndex = context.time != nullptr ? context.time->frameIndex : 0;
    mServices->assetManager->begin_frame(frameIndex);
    mServices->assetManager->update();
    if (mServices->hotReload != nullptr) {
#if !CONJURE_DISTRIBUTION && defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (!context.config->assets.hotReload) {
            mServices->hotReload->update_sources(scripting::SCRIPT_SOURCE_EXTENSION);
            return;
        }
#endif
        mServices->hotReload->update();
    }
}

void assets_subsystem::end_frame(engine_context &context) {
    CONJURE_UNUSED(context);
    if (mServices->assetManager != nullptr) {
        mServices->assetManager->end_frame();
    }
}

void assets_subsystem::shutdown(engine_context &context) {
    context.assetDatabase = nullptr;
    context.assets = nullptr;
    mServices->hotReload.reset();
    mServices->fileWatcher.reset();
    if (mServices->assetManager != nullptr) {
        mServices->assetManager->shutdown();
    }
    if (mServices->assetDatabase != nullptr) {
        mServices->assetDatabase->stop_deferring_imports();   // what is left waits for the next start
    }
    mServices->assetManager.reset();
    mServices->assetDatabase.reset();
    mServices->moduleSources.reset();   // after the database, whose mount reads through it
    mServices->packReader.reset();
}

std::string_view assets_subsystem::cache_platform() noexcept {
#if CONJURE_PLATFORM_WINDOWS
    return "windows";
#elif CONJURE_PLATFORM_MACOS
    return "macos";
#else
    return "linux";
#endif
}
