#include "engine/module_consumers/assets_module_consumer.h"

#include "conjure/engine/log_category.h"

#include "conjure/assets/asset_extension_desc.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manifest.h"

#include <filesystem>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] std::string_view
    assets_module_consumer_module_name(const modules::module_registry &registry, modules::module_id id) {
        if (!registry.is_valid(id)) {
            return "<unknown>";
        }
        return registry.manifest(id).name;
    }

    [[nodiscard]] core::error assets_module_consumer_conflict(std::string_view module, std::string_view detail) {
        return core::make_error(
          modules::module_error::REGISTRATION_CONFLICT,
          "assets: module '{}': {}",
          module,
          detail
        );
    }

    /// <summary>
    /// The path the file system knows a folder by. An unresolved path cannot establish where writes would go.
    /// </summary>
    [[nodiscard]] std::filesystem::path assets_module_consumer_canonical(const std::filesystem::path &path) {
        std::error_code failed = {};
        return core::canonical_path(path, failed);
    }

    /// <summary>
    /// True when 'path' is 'folder' or lies below it. Both paths must use the same normal form.
    /// </summary>
    [[nodiscard]] bool assets_module_consumer_is_within(
      const std::filesystem::path &path,
      const std::filesystem::path &folder
    ) {
        const std::filesystem::path relative = path.lexically_relative(folder);
        return !relative.empty() && *relative.begin() != "..";
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

assets_module_consumer::assets_module_consumer(
  assets::asset_type_registry &types,
  assets::importer_registry &importers,
  std::shared_ptr<module_content_file_system> content,
  module_content_indexing indexing
) :
    mTypes(&types),
    mImporters(&importers),
    mContent(std::move(content)),
    mIndexing(std::move(indexing)),
    mName(core::string_id::intern("assets")) {
    if (mContent == nullptr) {
        mContent = std::make_shared<module_content_file_system>();
    }
}

assets_module_consumer::~assets_module_consumer() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::string_id assets_module_consumer::name() const noexcept {
    return mName;
}

core::result<void> assets_module_consumer::validate(
  modules::module_id id,
  const modules::module_registration_set &set,
  const modules::module_registry &registry
) {
    const std::string_view module = assets_module_consumer_module_name(registry, id);
    for (const assets::importer_extension_desc *record : modules::extensions_of<assets::importer_extension_desc>(set)) {
        if (record->id == nullptr || std::string_view(record->id).empty() || record->create == nullptr) {
            return assets_module_consumer_conflict(module, "an importer record lacks its id or factory");
        }
        if (mImporters->find(record->id) != nullptr) {
            return assets_module_consumer_conflict(
              module,
              std::format("importer '{}' is already registered", record->id)
            );
        }
    }
    using type_desc = assets::asset_type_extension_desc;
    for (const type_desc *record : modules::extensions_of<type_desc>(set)) {
        if (record->name == nullptr || std::string_view(record->name).empty() || record->createLoader == nullptr) {
            return assets_module_consumer_conflict(module, "an asset type record lacks its name or loader factory");
        }
        if (mTypes->find(std::string_view(record->name)) != nullptr) {
            return assets_module_consumer_conflict(
              module,
              std::format("asset type '{}' is already registered", record->name)
            );
        }
    }
    return core::result<void>::success();
}

void assets_module_consumer::attach(
  modules::module_id id,
  modules::module_context &context,
  const modules::module_registration_set &set
) {
    module_record record = {};
    record.id = id;
    record.name = context.manifest().name;

    for (const assets::importer_extension_desc *desc : modules::extensions_of<assets::importer_extension_desc>(set)) {
        const core::result<void> registered = assets::register_importer_extension(*mImporters, *desc);
        if (!registered.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "assets module consumer: importer '{}' could not be registered: {}",
              desc->id,
              registered.get_error().to_string()
            );
            continue;
        }
        record.importerIds.emplace_back(desc->id);
    }

    using type_desc = assets::asset_type_extension_desc;
    for (const type_desc *desc : modules::extensions_of<type_desc>(set)) {
        const core::result<void> registered = assets::register_asset_type_extension(*mTypes, *desc);
        if (!registered.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "assets module consumer: asset type '{}' could not be registered: {}",
              desc->name,
              registered.get_error().to_string()
            );
            continue;
        }
        record.types.push_back(assets::make_asset_type_id(std::string_view(desc->name)));
    }

    const modules::module_manifest &manifest = context.manifest();
    if (!manifest.contentDirectories.empty() && !context.root_directory().empty()) {
        if (manifest.contentDirectories.size() > 1) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "module '{}' lists {} content directories; only the first is mounted as modules://{}/",
              record.name,
              manifest.contentDirectories.size(),
              record.name
            );
        }
        const std::string &folder = manifest.contentDirectories.front();   // UTF-8, as the manifest is
        const std::filesystem::path root = context.root_directory() / std::u8string(folder.begin(), folder.end());
        const core::result<void> mounted =
          mContent->add_root(record.name, std::make_shared<core::vfs::native_file_system>(root, true));
        if (mounted.has_value()) {
            record.contentMounted = true;
        } else {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "assets module consumer: content of module '{}' could not be mounted: {}",
              record.name,
              mounted.get_error().to_string()
            );
        }
        record.contentIndexed = index_content(record.name, context.root_directory(), root);
    }
    mRecords.push_back(std::move(record));
}

core::result<void> assets_module_consumer::can_detach(modules::module_id id, modules::unload_policy policy) {
    // REMOVE_INSTANCES cannot help here: unloading the assets is the manager's and their holders' call, and a
    // detach that cannot unregister a type would fault the module for good.
    CONJURE_UNUSED(policy);
    const module_record *record = find_record(id);
    if (record == nullptr) {
        return core::result<void>::success();
    }
    const u32 uses = live_use_count(id);
    if (uses == 0) {
        return core::result<void>::success();
    }
    return core::make_error(
      modules::module_error::IN_USE,
      "assets: {} asset type(s) of module '{}' still have loaded or in-flight assets",
      uses,
      record->name
    );
}

void assets_module_consumer::detach(modules::module_id id, modules::reload_context *reload) {
    CONJURE_UNUSED(reload);
    module_record *record = find_record(id);
    if (record == nullptr) {
        return;
    }
    // An importer is the module's code too: one the registry refuses to drop (an import batch in flight) stays in
    // the record like a stuck type.
    std::vector<std::string> stuckImporters = {};
    for (std::string &importerId : record->importerIds) {
        const core::result<void> removed = mImporters->unregister_importer(importerId);
        if (!removed.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "assets module consumer: importer '{}' could not be unregistered: {}",
              importerId,
              removed.get_error().to_string()
            );
            if (mImporters->find(importerId) != nullptr) {
                stuckImporters.push_back(std::move(importerId));
            }
        }
    }
    std::vector<assets::asset_type_id> stuck = {};
    for (const assets::asset_type_id type : record->types) {
        const core::result<void> removed = mTypes->unregister_type(type);
        if (!removed.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "assets module consumer: an asset type of module '{}' could not be unregistered: {}",
              record->name,
              removed.get_error().to_string()
            );
            stuck.push_back(type);
        }
    }
    if (record->contentMounted) {
        const core::result<void> unmounted = mContent->remove_root(record->name);
        CONJURE_UNUSED(unmounted);
    }
    if (record->contentIndexed) {
        const core::result<void> removed = mIndexing.sources->remove_root(record->name);
        CONJURE_UNUSED(removed);
    }
    if (!stuck.empty() || !stuckImporters.empty()) {
        // The registries still hold a loader or an importer the module built, so the record stays and
        // live_use_count() reports it: the module manager then keeps the binary resident.
        record->importerIds = std::move(stuckImporters);
        record->types = std::move(stuck);
        record->contentMounted = false;
        record->contentIndexed = false;
        record->detached = true;
        return;
    }
    const usize index = static_cast<usize>(record - mRecords.data());
    mRecords.erase(mRecords.begin() + static_cast<isize>(index));
}

void assets_module_consumer::restore(modules::module_id id, const modules::reload_context &reload) {
    CONJURE_UNUSED(id);
    CONJURE_UNUSED(reload);
}

u32 assets_module_consumer::live_use_count(modules::module_id id) const {
    const module_record *record = find_record(id);
    if (record == nullptr) {
        return 0;
    }
    u32 uses = 0;
    for (const assets::asset_type_id type : record->types) {
        const bool live = record->detached ? mTypes->find(type) != nullptr : mTypes->is_in_use(type);
        if (live) {
            ++uses;
        }
    }
    if (record->detached) {
        for (const std::string &importerId : record->importerIds) {
            if (mImporters->find(importerId) != nullptr) {
                ++uses;
            }
        }
    }
    return uses;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

assets_module_consumer::module_record *assets_module_consumer::find_record(modules::module_id id) noexcept {
    for (module_record &record : mRecords) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}

const assets_module_consumer::module_record *assets_module_consumer::find_record(modules::module_id id) const noexcept {
    for (const module_record &record : mRecords) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}

bool assets_module_consumer::index_content(
  const std::string &moduleName,
  const std::filesystem::path &moduleRoot,
  const std::filesystem::path &directory
) {
    if (mIndexing.sources == nullptr) {
        return false;
    }
    const std::filesystem::path root = assets_module_consumer_canonical(directory);
    std::error_code ignored = {};
    if (!std::filesystem::is_directory(core::native_path(root), ignored)) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "module '{}': content folder '{}' does not exist",
          moduleName,
          directory.generic_string()
        );
        return false;
    }
    // One file under two mounts would be two records with one uuid.
    const std::filesystem::path assetsRoot = assets_module_consumer_canonical(mIndexing.assetsRoot);
    if (assets_module_consumer_is_within(root, assetsRoot)) {
        CONJURE_LOG_INFO(
          LOG_ENGINE,
          "module '{}': content '{}' is in the project's assets folder; its files are assets:// assets and are not "
          "indexed as modules://{}/",
          moduleName,
          directory.generic_string(),
          moduleName
        );
        return false;
    }
    const std::filesystem::path projectRoot = assets_module_consumer_canonical(mIndexing.projectRoot);
    if (assets_module_consumer_is_within(projectRoot, root)) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "module '{}': content '{}' holds the whole project; name a folder of its own",
          moduleName,
          directory.generic_string()
        );
        return false;
    }
    if (assets_module_consumer_is_within(assetsRoot, root)) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "module '{}': content '{}' holds the project's assets folder; its files are not indexed as modules://{}/; "
          "name a folder of its own",
          moduleName,
          directory.generic_string(),
          moduleName
        );
        return false;
    }
    // The module's place in the project determines whether its missing sidecars can be created. A link can
    // lead out to a plugin of its own, but cannot grant access back into the project or to a sibling plugin.
    const std::filesystem::path placed = moduleRoot.lexically_normal();
    const std::filesystem::path project = mIndexing.projectRoot.lexically_normal();
    const bool writable = assets_module_consumer_is_within(placed, project);
    const std::filesystem::path module = assets_module_consumer_canonical(moduleRoot);
    const bool unresolved = module.empty() || (!mIndexing.projectRoot.empty() && projectRoot.empty()) ||
      (!mIndexing.assetsRoot.empty() && assetsRoot.empty());
    const bool linked = writable && !assets_module_consumer_is_within(module, projectRoot);
    const bool redirected = writable && !linked && module.lexically_relative(projectRoot) !=
      placed.lexically_relative(project);
    if (unresolved || redirected || !assets_module_consumer_is_within(root, module) ||
        (linked && assets_module_consumer_is_within(root, projectRoot))) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "module '{}': cannot verify that content '{}' stays in the plugin. Give it a folder of its own",
          moduleName,
          directory.generic_string()
        );
        return false;
    }
    const core::result<void> added = mIndexing.sources->add_root(
      moduleName, std::make_shared<core::vfs::native_file_system>(root, !writable), linked
    );
    if (!added.has_value()) {
        CONJURE_LOG_ERROR(
          LOG_ENGINE,
          "assets module consumer: content of module '{}' could not be indexed: {}",
          moduleName,
          added.get_error().to_string()
        );
    }
    return added.has_value();
}
